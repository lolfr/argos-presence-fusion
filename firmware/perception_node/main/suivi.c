/* suivi.c — association gloutonne par IoU décroissant. Suffisant pour ≤ 4 visages. */
#include "suivi.h"

#define MAX_PISTES      8
#define IOU_MIN         0.30f
#define EXPIRATION_MS   1000      /* même valeur que Config.piste_expiration_ms du juge */

typedef struct { bool vive; int id; boite_t b; int64_t vu_ms; } piste_t;

static piste_t s_pistes[MAX_PISTES];
static int     s_prochain_id = 1;

float suivi_iou(const boite_t *a, const boite_t *b)
{
    float x1 = a->x > b->x ? a->x : b->x;
    float y1 = a->y > b->y ? a->y : b->y;
    float x2 = (a->x + a->l) < (b->x + b->l) ? (a->x + a->l) : (b->x + b->l);
    float y2 = (a->y + a->h) < (b->y + b->h) ? (a->y + a->h) : (b->y + b->h);
    float inter = (x2 > x1 && y2 > y1) ? (x2 - x1) * (y2 - y1) : 0.f;
    float uni = a->l * a->h + b->l * b->h - inter;
    return uni > 0.f ? inter / uni : 0.f;
}

void suivi_mettre_a_jour(visage_t *v, int n, int64_t t_ms, bool *nouvelle)
{
    bool piste_prise[MAX_PISTES] = {0};
    bool visage_pris[ARGOS_MAX_VISAGES] = {0};

    for (int p = 0; p < MAX_PISTES; p++)
        if (s_pistes[p].vive && t_ms - s_pistes[p].vu_ms > EXPIRATION_MS)
            s_pistes[p].vive = false;

    /* associer tant qu'il reste un couple au-dessus du seuil, meilleur IoU d'abord */
    for (;;) {
        float meilleur = IOU_MIN; int bp = -1, bv = -1;
        for (int p = 0; p < MAX_PISTES; p++) {
            if (!s_pistes[p].vive || piste_prise[p]) continue;
            for (int i = 0; i < n; i++) {
                if (visage_pris[i]) continue;
                float iou = suivi_iou(&s_pistes[p].b, &v[i].b);
                if (iou > meilleur) { meilleur = iou; bp = p; bv = i; }
            }
        }
        if (bp < 0) break;
        piste_prise[bp] = visage_pris[bv] = true;
        v[bv].id = s_pistes[bp].id;
        s_pistes[bp].b = v[bv].b;
        s_pistes[bp].vu_ms = t_ms;
        nouvelle[bv] = false;
    }

    /* visages restants : nouvelles pistes */
    for (int i = 0; i < n; i++) {
        if (visage_pris[i]) continue;
        int libre = 0;
        for (int p = 0; p < MAX_PISTES; p++) if (!s_pistes[p].vive) { libre = p; break; }
        s_pistes[libre] = (piste_t){ .vive = true, .id = s_prochain_id++, .b = v[i].b, .vu_ms = t_ms };
        v[i].id = s_pistes[libre].id;
        nouvelle[i] = true;
    }
}
