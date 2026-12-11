/* modeles.h — façade C sur la caméra (esp_video) et les modèles ESP-DL (C++).
 *
 * ⚠ C'est LA partie à vérifier contre les versions installées : les API d'esp_video et
 * d'ESP-DL évoluent d'une version à l'autre. Le reste du firmware ne voit que ces
 * fonctions, il ne bougera pas quand on les ajustera. */
#pragma once
#include <stdint.h>
#include "argos.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t *rgb;     /* RGB888, après ISP */
    int largeur, hauteur;   /* ex. 1920×1080 */
    void *jeton;            /* tampon V4L2 à rendre */
} image_t;

bool camera_init(int largeur, int hauteur, int fps);
bool camera_prendre(image_t *img, int delai_ms);
void camera_rendre(image_t *img);

bool modeles_init(void);
/* N1 : détection de personnes sur l'image entière réduite à 224×224 (pedestrian_detect). */
int  detecter_corps(const image_t *img, corps_t *out, int max);
/* Visages (human_face_detect, 2 étages MSR+MNP) avec 5 points, dans la zone `zone`
 * (boîte d'un corps, recadrée en HD) ; coordonnées rendues sur l'image pleine. */
int  detecter_visages(const image_t *img, const boite_t *zone, visage_t *out, int max);
/* Empreinte (human_face_recognition) : aligne le visage sur ses 5 points, renvoie la dimension. */
int  calculer_empreinte(const image_t *img, const visage_t *v, float *emb, int max);
/* Yeux : classifieur maison (phase P4). Tant qu'il n'existe pas : renvoie false, yeux = -1. */
bool etat_yeux(const image_t *img, const visage_t *v, float yeux[2]);

#ifdef __cplusplus
}
#endif
