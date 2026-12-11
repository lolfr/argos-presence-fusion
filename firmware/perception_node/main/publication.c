/* publication.c — lifeos/vision/<nœud>/perception (QoS 0) et lifeos/sys/vision-<nœud>/status.
 *
 * Transport : MQTT sur mTLS, CN du certificat = username (`use_identity_as_username`),
 * certificats embarqués depuis main/certs/ (gitignorés) — repris de mln_ble_node.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "publication.h"

#ifndef ARGOS_HOTE_TEST
#include "esp_log.h"
#include "mqtt_client.h"
#include "mbedtls/base64.h"
#include "sdkconfig.h"
#define NOEUD CONFIG_ARGOS_NOEUD
#else
#include "base64_hote.h"
#define NOEUD "salon"
#endif

#define TOPIC_PERCEPTION "lifeos/vision/" NOEUD "/perception"
#define TOPIC_STATUT     "lifeos/sys/vision-" NOEUD "/status"

/* ───────────── float32 → float16 (IEEE 754, arrondi au plus proche) ───────────── */
uint16_t f32_vers_f16(float f)
{
    uint32_t x; memcpy(&x, &f, 4);
    uint32_t signe = (x >> 16) & 0x8000, mant = x & 0x7FFFFF;
    int32_t  e = (int32_t)((x >> 23) & 0xFF) - 127 + 15;
    if (e >= 31) return signe | 0x7C00;                       /* débordement → ∞ */
    if (e <= 0) {                                             /* sous-normal ou zéro */
        if (e < -10) return signe;
        mant |= 0x800000;
        return signe | (uint16_t)((mant >> (14 - e)) + ((mant >> (13 - e)) & 1));
    }
    uint16_t h = signe | (uint16_t)(e << 10) | (uint16_t)(mant >> 13);
    return h + ((mant >> 12) & 1);                            /* arrondi */
}

/* ───────────── JSON : écrit à la main, bornes vérifiées, pas d'allocation ───────────── */
#define AJOUT(...) do { int _n = snprintf(out + n, taille - n, __VA_ARGS__); \
                        if (_n < 0 || _n >= taille - n) { return -1; } \
                        n += _n; } while (0)

static int ajout_float_ou_null(char *out, int taille, int n, float v, const char *fmt)
{
    int k = isnan(v) ? snprintf(out + n, taille - n, "null") : snprintf(out + n, taille - n, fmt, v);
    return (k < 0 || k >= taille - n) ? -1 : n + k;
}

int perception_vers_json(const perception_t *p, const char *noeud, char *out, int taille)
{
    int n = 0;
    AJOUT("{\"n\":\"%s\",\"t\":%lld,\"amb\":", noeud, (long long)p->t_ms);
    if ((n = ajout_float_ou_null(out, taille, n, p->amb, "%.1f")) < 0) return -1;
    AJOUT(",\"corps\":[");
    for (int i = 0; i < p->n_corps; i++) {
        const corps_t *c = &p->corps[i];
        AJOUT("%s{\"b\":[%.3f,%.3f,%.3f,%.3f],\"s\":%.2f}", i ? "," : "", c->b.x, c->b.y, c->b.l, c->b.h, c->s);
    }
    AJOUT("],\"visages\":[");
    for (int i = 0; i < p->n_visages; i++) {
        const visage_t *v = &p->visages[i];
        AJOUT("%s{\"id\":%d,\"b\":[%.3f,%.3f,%.3f,%.3f],\"s\":%.2f,\"kp\":[", i ? "," : "",
              v->id, v->b.x, v->b.y, v->b.l, v->b.h, v->s);
        for (int k = 0; k < 5; k++) AJOUT("%s[%.4f,%.4f]", k ? "," : "", v->kp[k][0], v->kp[k][1]);
        AJOUT("]");
        if (v->yeux[0] >= 0) AJOUT(",\"yeux\":[%.2f,%.2f]", v->yeux[0], v->yeux[1]);
        AJOUT(",\"tmax\":");
        if ((n = ajout_float_ou_null(out, taille, n, v->tmax, "%.1f")) < 0) return -1;
        if (v->emb_dim > 0) {
            uint16_t h[ARGOS_EMB_MAX];
            for (int k = 0; k < v->emb_dim; k++) h[k] = f32_vers_f16(v->emb[k]);   /* little-endian natif */
            size_t ecrit = 0;
            AJOUT(",\"emb\":\"");
            if (mbedtls_base64_encode((unsigned char *)out + n, taille - n, &ecrit,
                                      (const unsigned char *)h, v->emb_dim * 2) != 0) return -1;
            n += (int)ecrit;
            AJOUT("\"");
        }
        AJOUT("}");
    }
    AJOUT("]}");
    return n;
}

#ifndef ARGOS_HOTE_TEST
/* ───────────────────────────── MQTT ───────────────────────────── */
static const char *TAG = "publication";
extern const char ca_pem[]  asm("_binary_ca_chain_pem_start");
extern const char crt_pem[] asm("_binary_client_crt_start");
extern const char key_pem[] asm("_binary_client_key_start");

static esp_mqtt_client_handle_t s_mqtt;
static volatile bool s_up;
static char s_tampon[4 + ARGOS_MAX_VISAGES * (ARGOS_EMB_MAX * 3 + 400) + 1024];

bool publication_connectee(void) { return s_up; }

static void evenement(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == MQTT_EVENT_CONNECTED)    { s_up = true;  ESP_LOGI(TAG, "broker connecté"); publication_statut(0, false); }
    if (id == MQTT_EVENT_DISCONNECTED) { s_up = false; ESP_LOGW(TAG, "broker perdu"); }
}

void publication_demarrer(void)
{
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = CONFIG_ARGOS_MQTT_URI,
        .broker.verification.certificate = ca_pem,
        .credentials.authentication = { .certificate = crt_pem, .key = key_pem },
        .session.last_will = { .topic = TOPIC_STATUT, .msg = "{\"status\":\"offline\"}", .qos = 1, .retain = 1 },
        .buffer.out_size = sizeof(s_tampon),
    };
    s_mqtt = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, evenement, NULL);
    esp_mqtt_client_start(s_mqtt);
}

void publication_perception(const perception_t *p)
{
    if (!s_up) return;
    int n = perception_vers_json(p, NOEUD, s_tampon, sizeof(s_tampon));
    if (n < 0) { ESP_LOGW(TAG, "perception trop grosse, ignorée"); return; }
    esp_mqtt_client_publish(s_mqtt, TOPIC_PERCEPTION, s_tampon, n, 0, 0);
}

void publication_statut(float fps, bool thermique_ok)
{
    if (!s_up) return;
    char b[160];
    int n = snprintf(b, sizeof b, "{\"status\":\"online\",\"interval\":%d,\"fps\":%.1f,\"thermique\":\"%s\"}",
                     CONFIG_ARGOS_STATUT_S, fps, thermique_ok ? "ok" : "ko");
    esp_mqtt_client_publish(s_mqtt, TOPIC_STATUT, b, n, 1, 1);
}
#endif
