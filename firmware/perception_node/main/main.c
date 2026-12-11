/* mln-argos — module de perception (ESP32-P4 + C6). SQUELETTE NON COMPILÉ.
 *
 * Il publie des FAITS (corps, visages, 5 points, yeux, T° du visage, empreinte),
 * jamais une décision : le niveau 0..3 est calculé par le juge (juge/argos_juge.py).
 * Il ne stocke AUCUNE identité : ni empreinte de référence, ni IRK.
 *
 * Cascade, chaque étage ne tourne que si le précédent a trouvé quelque chose :
 *   1. corps sur l'image entière réduite (224²)           ~50 ms
 *   2. visages dans chaque boîte de corps, recadrée en HD  ~15 ms + 3 ms/candidat
 *   3. par visage : yeux (chaque image), T° (chaque image),
 *      empreinte (nouvelle piste, puis ≤ 1 / 500 ms, visage ≥ 64 px)
 * Scène vide : 1 publication/s. Visage présent : chaque image (~10 Hz).
 */
#include <math.h>
#include <string.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"
#include "protocol_examples_common.h"   /* Wi-Fi via le C6 (esp_wifi_remote) ou Ethernet */

#include "argos.h"
#include "modeles.h"
#include "publication.h"
#include "suivi.h"
#include "thermique_visage.h"
#include "thermal_check.h"               /* composant thermique_m2, repris de m2_node_check */
#include "i2c_bus.h"

static const char *TAG = "argos";

#define EMB_PERIODE_MS    500
#define EMB_VISAGE_MIN_PX 64
#define VIDE_PERIODE_MS   1000

static int64_t maintenant_ms(void)
{
    struct timeval tv; gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/* dernier envoi d'empreinte par id de piste (petite table circulaire suffisante) */
static struct { int id; int64_t t; } s_emb[16];
static bool empreinte_due(int id, int64_t t, bool nouvelle)
{
    int libre = 0;
    for (int i = 0; i < 16; i++) {
        if (s_emb[i].id == id) {
            if (nouvelle || t - s_emb[i].t >= EMB_PERIODE_MS) { s_emb[i].t = t; return true; }
            return false;
        }
        if (s_emb[i].t < s_emb[libre].t) libre = i;
    }
    s_emb[libre].id = id; s_emb[libre].t = t;
    return true;
}

static void boucle_perception(void *arg)
{
    static perception_t p;          /* ~10 Ko : hors pile */
    static float thermique[768];
    image_t img;
    int64_t dernier_vide = 0, t_fps = esp_timer_get_time(), dernier_statut = 0;
    int images = 0;

    for (;;) {
        if (!camera_prendre(&img, 200)) continue;
        memset(&p, 0, sizeof p);
        p.t_ms = maintenant_ms();

        bool th_ok = thermal_get_image(thermique);
        thermal_status_t st; thermal_get_status(&st);
        p.amb = th_ok ? st.ta : NAN;

        /* 1. corps */
        p.n_corps = detecter_corps(&img, p.corps, ARGOS_MAX_CORPS);

        /* 2. visages, cherchés dans les corps (un visage sans corps détecté est rare à 0,5–2 m :
         *    si ça arrive en pratique, ajouter une passe visage sur l'image entière réduite) */
        for (int c = 0; c < p.n_corps && p.n_visages < ARGOS_MAX_VISAGES; c++)
            p.n_visages += detecter_visages(&img, &p.corps[c].b, &p.visages[p.n_visages],
                                            ARGOS_MAX_VISAGES - p.n_visages);

        /* 3. par visage */
        bool nouvelle[ARGOS_MAX_VISAGES] = {0};
        suivi_mettre_a_jour(p.visages, p.n_visages, p.t_ms, nouvelle);
        for (int i = 0; i < p.n_visages; i++) {
            visage_t *v = &p.visages[i];
            etat_yeux(&img, v, v->yeux);
            v->tmax = th_ok ? thermique_visage_tmax(thermique, &v->b) : NAN;
            bool assez_grand = v->b.h * img.hauteur >= EMB_VISAGE_MIN_PX;
            if (assez_grand && empreinte_due(v->id, p.t_ms, nouvelle[i]))
                v->emb_dim = calculer_empreinte(&img, v, v->emb, ARGOS_EMB_MAX);
        }
        camera_rendre(&img);

        /* publication : chaque image si quelqu'un, 1/s sinon */
        bool vide = p.n_corps == 0 && p.n_visages == 0;
        if (!vide || p.t_ms - dernier_vide >= VIDE_PERIODE_MS) {
            publication_perception(&p);
            if (vide) dernier_vide = p.t_ms;
        }

        images++;
        if (p.t_ms - dernier_statut >= CONFIG_ARGOS_STATUT_S * 1000LL) {
            int64_t us = esp_timer_get_time();
            publication_statut(images * 1e6f / (float)(us - t_fps), th_ok);
            images = 0; t_fps = us; dernier_statut = p.t_ms;
        }
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(example_connect());

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sntp);
    esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000));

    /* thermique : bus I²C + tâche de lecture de m2_node_check (4–8 Hz suffisent) */
    bool mlx = false, bloque = false;
    i2c_bus_init();
    i2c_bus_scan(&mlx, &bloque);
    thermal_start(mlx);
    if (!mlx) ESP_LOGW(TAG, "MLX90640 absent : tmax = null, le juge ne montera jamais au niveau 3");

    calib_thermique_t calib = {
        .echelle_x = CONFIG_ARGOS_TH_ECHELLE_X_PCT / 100.f, .echelle_y = CONFIG_ARGOS_TH_ECHELLE_Y_PCT / 100.f,
        .dx = CONFIG_ARGOS_TH_DX_PCT / 100.f, .dy = CONFIG_ARGOS_TH_DY_PCT / 100.f,
        .miroir = CONFIG_ARGOS_TH_MIROIR,
    };
    thermique_visage_init(&calib);

    if (!camera_init(1920, 1080, 30) || !modeles_init()) {
        ESP_LOGE(TAG, "caméra ou modèles : échec d'initialisation");
        return;
    }
    publication_demarrer();
    /* cœur 1 : la perception ; le cœur 0 garde Wi-Fi/MQTT */
    xTaskCreatePinnedToCore(boucle_perception, "perception", 16384, NULL, 5, NULL, 1);
    ESP_LOGI(TAG, "nœud %s prêt", CONFIG_ARGOS_NOEUD);
}
