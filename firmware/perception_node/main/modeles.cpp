/* modeles.cpp — implémentation de la façade. NON COMPILÉ.
 *
 * Repères pris dans les exemples officiels (à confronter aux versions installées) :
 *   - esp_video : examples/capture_stream (V4L2 : open, VIDIOC_S_FMT, REQBUFS, mmap, QBUF/DQBUF)
 *   - esp-dl   : models/pedestrian_detect, models/human_face_detect, models/human_face_recognition
 * Les endroits incertains sont marqués « VÉRIFIER ».
 */
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstring>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_video_init.h"           // VÉRIFIER : nom d'en-tête selon la version d'esp_video
#include "esp_video_device.h"
#include "linux/videodev2.h"

#include "pedestrian_detect.hpp"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"  // VÉRIFIER : classe d'extraction d'empreinte (HumanFaceFeat ?)
#include "dl_image.hpp"

#include "modeles.h"

static const char *TAG = "modeles";

/* ───────────────────────────── caméra ───────────────────────────── */
#define NB_TAMPONS 3
static int    s_fd = -1;
static void  *s_tampons[NB_TAMPONS];
static int    s_l, s_h;

extern "C" bool camera_init(int largeur, int hauteur, int fps)
{
    // VÉRIFIER : la config dépend de la carte (bus SCCB du capteur, broches reset/pwdn)
    esp_video_init_csi_config_t csi = {};
    esp_video_init_config_t cfg = { .csi = &csi };
    if (esp_video_init(&cfg) != ESP_OK) return false;

    s_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    if (s_fd < 0) return false;

    v4l2_format f = {};
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = largeur; f.fmt.pix.height = hauteur;
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB24;       // l'ISP sort du RGB : pas de conversion CPU
    if (ioctl(s_fd, VIDIOC_S_FMT, &f) != 0) return false;
    s_l = largeur; s_h = hauteur;
    (void)fps;   // VÉRIFIER : VIDIOC_S_PARM ou réglage du capteur

    v4l2_requestbuffers rb = {};
    rb.count = NB_TAMPONS; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; rb.memory = V4L2_MEMORY_MMAP;
    if (ioctl(s_fd, VIDIOC_REQBUFS, &rb) != 0) return false;
    for (int i = 0; i < NB_TAMPONS; i++) {
        v4l2_buffer b = {};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
        if (ioctl(s_fd, VIDIOC_QUERYBUF, &b) != 0) return false;
        s_tampons[i] = mmap(NULL, b.length, PROT_READ, MAP_SHARED, s_fd, b.m.offset);
        if (ioctl(s_fd, VIDIOC_QBUF, &b) != 0) return false;
    }
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    return ioctl(s_fd, VIDIOC_STREAMON, &type) == 0;
}

extern "C" bool camera_prendre(image_t *img, int delai_ms)
{
    (void)delai_ms;   // DQBUF est bloquant ; un select() avec délai serait plus propre
    static v4l2_buffer b;
    memset(&b, 0, sizeof b);
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP;
    if (ioctl(s_fd, VIDIOC_DQBUF, &b) != 0) return false;
    img->rgb = (const uint8_t *)s_tampons[b.index];
    img->largeur = s_l; img->hauteur = s_h;
    img->jeton = &b;
    return true;
}

extern "C" void camera_rendre(image_t *img)
{
    ioctl(s_fd, VIDIOC_QBUF, (v4l2_buffer *)img->jeton);
}

/* ───────────────────────────── modèles ───────────────────────────── */
static PedestrianDetect *s_corps;
static HumanFaceDetect  *s_visages;
static HumanFaceFeat    *s_empreinte;     // VÉRIFIER le nom de classe

extern "C" bool modeles_init(void)
{
    s_corps = new PedestrianDetect();
    s_visages = new HumanFaceDetect();
    s_empreinte = new HumanFaceFeat();
    return s_corps && s_visages && s_empreinte;
}

static dl::image::img_t vue(const image_t *img)
{
    return { .data = (void *)img->rgb, .width = (uint16_t)img->largeur, .height = (uint16_t)img->hauteur,
             .pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB888 };
}

extern "C" int detecter_corps(const image_t *img, corps_t *out, int max)
{
    // le modèle redimensionne lui-même en 224×224 (prétraitement inclus dans run())
    auto &res = s_corps->run(vue(img));
    int n = 0;
    for (auto &r : res) {
        if (n == max) break;
        out[n].b = { r.box[0] / (float)img->largeur, r.box[1] / (float)img->hauteur,
                     (r.box[2] - r.box[0]) / (float)img->largeur, (r.box[3] - r.box[1]) / (float)img->hauteur };
        out[n++].s = r.score;
    }
    return n;
}

extern "C" int detecter_visages(const image_t *img, const boite_t *zone, visage_t *out, int max)
{
    // Recadrage HD de la zone (corps) → le visage y occupe assez de pixels pour MNP (48×48).
    // VÉRIFIER : ESP-DL accepte-t-il une ROI sans copie ? Sinon copier dans un tampon PSRAM.
    int x0 = zone->x * img->largeur, y0 = zone->y * img->hauteur;
    int l = zone->l * img->largeur, h = zone->h * img->hauteur;
    static uint8_t *roi = (uint8_t *)heap_caps_malloc(1920 * 1080 * 3, MALLOC_CAP_SPIRAM);
    for (int y = 0; y < h; y++)
        memcpy(roi + y * l * 3, img->rgb + ((y0 + y) * img->largeur + x0) * 3, l * 3);   // PPA 2D-DMA possible ensuite
    dl::image::img_t r = { .data = roi, .width = (uint16_t)l, .height = (uint16_t)h,
                           .pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB888 };
    auto &res = s_visages->run(r);
    int n = 0;
    for (auto &f : res) {
        if (n == max) break;
        visage_t *v = &out[n++];
        memset(v, 0, sizeof *v);
        auto nx = [&](float px) { return (x0 + px) / (float)img->largeur; };
        auto ny = [&](float py) { return (y0 + py) / (float)img->hauteur; };
        v->b = { nx(f.box[0]), ny(f.box[1]), (f.box[2] - f.box[0]) / (float)img->largeur,
                 (f.box[3] - f.box[1]) / (float)img->hauteur };
        v->s = f.score;
        for (int k = 0; k < 5; k++) { v->kp[k][0] = nx(f.keypoint[2 * k]); v->kp[k][1] = ny(f.keypoint[2 * k + 1]); }
        // VÉRIFIER l'ordre des 5 points rendus par MNP : le contrat exige œil g, œil d, nez, bouche g, bouche d
    }
    return n;
}

extern "C" int calculer_empreinte(const image_t *img, const visage_t *v, float *emb, int max)
{
    // VÉRIFIER : l'extracteur attend l'image + les keypoints de détection (alignement interne)
    (void)img; (void)v; (void)emb; (void)max;
    ESP_LOGD(TAG, "empreinte : à brancher (phase P3)");
    return 0;
}

extern "C" bool etat_yeux(const image_t *img, const visage_t *v, float yeux[2])
{
    (void)img; (void)v;
    yeux[0] = yeux[1] = -1.f;    // phase P4 : vignettes 24×24 autour de kp[0] et kp[1], CNN int8
    return false;
}
