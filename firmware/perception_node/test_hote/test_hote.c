/* Tests hôte des parties du firmware qui ne dépendent pas du matériel.
 *   ./test_hote/lancer.sh   (compile avec cc, puis vérifie le JSON avec le juge Python) */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "argos.h"
#include "publication.h"
#include "suivi.h"
#include "thermique_visage.h"

static void test_f16(void)
{
    assert(f32_vers_f16(0.f) == 0x0000);
    assert(f32_vers_f16(1.f) == 0x3C00);
    assert(f32_vers_f16(-2.f) == 0xC000);
    assert(f32_vers_f16(0.5f) == 0x3800);
    assert(f32_vers_f16(65504.f) == 0x7BFF);
    assert(f32_vers_f16(1e6f) == 0x7C00);
}

static void test_suivi(void)
{
    visage_t v[2] = {0}; bool nv[2];
    v[0].b = (boite_t){.40f, .15f, .09f, .14f};
    suivi_mettre_a_jour(v, 1, 0, nv);
    int id = v[0].id; assert(nv[0]);
    v[0].b.x += .01f;                                   /* léger mouvement : même piste */
    v[1].b = (boite_t){.70f, .15f, .09f, .14f};          /* nouvel arrivant */
    suivi_mettre_a_jour(v, 2, 100, nv);
    assert(v[0].id == id && !nv[0] && nv[1] && v[1].id != id);
    suivi_mettre_a_jour(v, 1, 2000, nv);                 /* après expiration : nouvelle piste */
    assert(nv[0] && v[0].id != id);
}

static void test_thermique(void)
{
    float img[768];
    for (int i = 0; i < 768; i++) img[i] = 22.f;
    calib_thermique_t c = {1.f, 1.f, 0, 0, false};
    thermique_visage_init(&c);
    img[12 * 32 + 16] = 34.5f;                          /* point chaud au centre */
    boite_t centre = {.45f, .45f, .10f, .10f}, coin = {.0f, .0f, .1f, .1f}, dehors = {1.2f, .4f, .1f, .1f};
    assert(fabsf(thermique_visage_tmax(img, &centre) - 34.5f) < 1e-3);
    assert(fabsf(thermique_visage_tmax(img, &coin) - 22.f) < 1e-3);
    assert(isnan(thermique_visage_tmax(img, &dehors)));
    c.miroir = true; thermique_visage_init(&c);         /* miroir : le centre reste le centre */
    assert(fabsf(thermique_visage_tmax(img, &centre) - 34.5f) < 1e-3);
}

int main(void)
{
    test_f16(); test_suivi(); test_thermique();
    /* perception complète → JSON sur stdout, vérifié ensuite par le juge Python */
    static perception_t p; static char out[16384];
    p.t_ms = 1794614400123LL; p.amb = 22.4f; p.n_corps = 1; p.n_visages = 1;
    p.corps[0] = (corps_t){{.31f, .12f, .22f, .80f}, .84f};
    visage_t *v = &p.visages[0];
    v->id = 7; v->b = (boite_t){.38f, .15f, .09f, .14f}; v->s = .93f;
    float kp[5][2] = {{.405f,.20f},{.445f,.20f},{.425f,.23f},{.41f,.26f},{.44f,.26f}};
    memcpy(v->kp, kp, sizeof kp);
    v->yeux[0] = .97f; v->yeux[1] = .95f; v->tmax = 34.8f;
    v->emb_dim = 128;
    for (int k = 0; k < 128; k++) v->emb[k] = sinf(k * 0.37f);
    int n = perception_vers_json(&p, "salon", out, sizeof out);
    assert(n > 0);
    char petit[64]; assert(perception_vers_json(&p, "salon", petit, sizeof petit) == -1);   /* borne */
    puts(out);
    fprintf(stderr, "tests C ok (%d octets de JSON)\n", n);
    return 0;
}
