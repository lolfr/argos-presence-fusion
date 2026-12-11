/* thermique_visage.h — température d'un visage vue par le MLX90640.
 *
 * La thermique (32×24) et la caméra n'ont ni le même champ ni le même centre :
 * on passe d'une coordonnée caméra (0..1) à une coordonnée thermique (0..1) par
 *     u_th = (u_cam - cx) * echelle + 0.5 + dx      (idem en v)
 * Les 4 paramètres se mesurent en phase P2 (tasse chaude à 3 distances) et vont dans
 * menuconfig. Approximation valable si les deux objectifs sont collés. */
#pragma once
#include "argos.h"

typedef struct {
    float echelle_x, echelle_y;   /* champ caméra / champ thermique (ex. 0,75 caméra 41° sur MLX 55°) */
    float dx, dy;                 /* décalage des centres, en fraction du champ thermique */
    bool  miroir;                 /* le MLX90640 voit souvent l'image en miroir horizontal */
} calib_thermique_t;

void  thermique_visage_init(const calib_thermique_t *c);
/* Max des pixels thermiques recouvrant la boîte (rétrécie de 20 % pour éviter cheveux/fond).
 * img768 : 24 lignes × 32 colonnes, °C. Renvoie NAN si la boîte sort du champ thermique. */
float thermique_visage_tmax(const float *img768, const boite_t *b);
