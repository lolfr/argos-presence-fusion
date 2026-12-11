/* argos.h — types partagés du module de perception.
 *
 * Coordonnées normalisées 0..1 sur l'image HD pleine (contrat MQTT §1). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define ARGOS_MAX_CORPS    6
#define ARGOS_MAX_VISAGES  4
#define ARGOS_EMB_MAX      512      /* dimension max de l'empreinte (dépend du modèle) */

typedef struct { float x, y, l, h; } boite_t;

typedef struct {
    boite_t b;
    float   s;
} corps_t;

typedef struct {
    int     id;                     /* piste (suivi IoU) */
    boite_t b;
    float   s;
    float   kp[5][2];               /* œil g, œil d, nez, bouche g, bouche d */
    float   yeux[2];                /* proba « ouvert » ; < 0 = non mesuré */
    float   tmax;                   /* °C ; NAN si thermique indisponible */
    int     emb_dim;                /* 0 = pas d'empreinte dans ce message */
    float   emb[ARGOS_EMB_MAX];
} visage_t;

typedef struct {
    int64_t  t_ms;                  /* epoch ms (SNTP) */
    float    amb;                   /* NAN si thermique indisponible */
    int      n_corps, n_visages;
    corps_t  corps[ARGOS_MAX_CORPS];
    visage_t visages[ARGOS_MAX_VISAGES];
} perception_t;
