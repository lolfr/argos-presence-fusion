#include <math.h>
#include "thermique_visage.h"

#define TH_L 32
#define TH_H 24

static calib_thermique_t s_c = { .echelle_x = 0.75f, .echelle_y = 0.75f, .dx = 0, .dy = 0, .miroir = true };

void thermique_visage_init(const calib_thermique_t *c) { s_c = *c; }

static float vers_th_u(float u) { float r = (u - 0.5f) * s_c.echelle_x + 0.5f + s_c.dx; return s_c.miroir ? 1.f - r : r; }
static float vers_th_v(float v) { return (v - 0.5f) * s_c.echelle_y + 0.5f + s_c.dy; }

float thermique_visage_tmax(const float *img768, const boite_t *b)
{
    /* boîte rétrécie : on vise la peau (front, joues), pas les bords */
    float x0 = b->x + 0.2f * b->l, x1 = b->x + 0.8f * b->l;
    float y0 = b->y + 0.2f * b->h, y1 = b->y + 0.8f * b->h;

    float u0 = vers_th_u(x0), u1 = vers_th_u(x1);
    if (u0 > u1) { float t = u0; u0 = u1; u1 = t; }
    float v0 = vers_th_v(y0), v1 = vers_th_v(y1);

    int c0 = (int)floorf(u0 * TH_L), c1 = (int)ceilf(u1 * TH_L) - 1;
    int l0 = (int)floorf(v0 * TH_H), l1 = (int)ceilf(v1 * TH_H) - 1;
    if (c1 < 0 || l1 < 0 || c0 >= TH_L || l0 >= TH_H) return NAN;
    if (c0 < 0) c0 = 0;
    if (l0 < 0) l0 = 0;
    if (c1 >= TH_L) c1 = TH_L - 1;
    if (l1 >= TH_H) l1 = TH_H - 1;
    if (c1 < c0) c1 = c0;      /* visage lointain : au moins un pixel */
    if (l1 < l0) l1 = l0;

    float m = -INFINITY;
    for (int l = l0; l <= l1; l++)
        for (int c = c0; c <= c1; c++)
            if (img768[l * TH_L + c] > m) m = img768[l * TH_L + c];
    return m;
}
