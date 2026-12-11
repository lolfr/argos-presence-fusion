/* mln ble_node — nœud BLE passif pour Cœos (§15 v2, 16/09/2026).
 *
 * Il ne sait RIEN de personne : il écoute les annonces BLE, ne garde que les adresses
 * aléatoires RÉSOLVABLES (deux bits de poids fort = 01, celles que les iPhone/Watch tournent
 * toutes les ~15 min), agrège le RSSI max par adresse pendant BLE_FLUSH_MS, et publie le lot :
 *     lifeos/ble/<nœud>/adv   {"n":"entree","adv":[{"a":"70:81:94:0D:FB:AA","r":-61},…]}   (QoS 0, non retenu)
 * La résolution par IRK est dans Cœos (app/ble.py) — jamais ici : un ESP32 sur une étagère se
 * dumpe par USB en 30 s, une IRK est une clé de pistage.
 *
 * Vivacité (contrat du juge, lifeos/sys/<entité>/status, RETENU) :
 *     lifeos/sys/ble-<nœud>/status  {"status":"online","ts":"…","interval":300,…}  toutes les BLE_STATUS_S
 *     testament (LWT) : {"status":"offline"}
 *
 * Transport : MQTT sur mTLS (broker MQTT :8884, `use_identity_as_username` : le CN du
 * certificat client est le username → aucun mot de passe dans ce firmware). Certificats
 * embarqués depuis main/certs/ (gitignorés) : ca_chain.pem, client.crt, client.key.
 *
 * Scan PASSIF (pas de scan request → pas de trafic sortant, moins de contention avec le Wi-Fi
 * qui partage la radio) ; fenêtre < intervalle pour la même raison.
 *
 * v0.2 (29/10/2026) — GARDE-FOUS. Le 27/10 à 22:06Z, le nœud `chambre` a perdu sa session MQTT
 * et ne l'a JAMAIS retrouvée : 37 h Wi-Fi associé (UniFi le voyait, −47 dBm), plus un SYN vers le
 * broker, et rien dans la v0.1 pour le relancer — personne sur place pour le débrancher.
 * Désormais le nœud se redémarre seul (esp_restart) si :
 *   · MQTT est coupé depuis BLE_REBOOT_MQTT_DOWN_S (doublé à chaque garde consécutive, plafond 1 h :
 *     un broker en panne ne doit pas faire boucler le nœud toutes les 5 min) ;
 *   · le broker n'a accusé aucun statut QoS 1 depuis BLE_REBOOT_NO_ACK_S (session à demi ouverte) ;
 *   · aucune annonce BLE reçue depuis BLE_REBOOT_SCAN_STALL_S (hôte NimBLE figé) ;
 *   · la tâche de publication ne passe plus (TWDT, 30 s → panique → redémarrage).
 * La raison survit au redémarrage (RTC) et part dans le statut suivant : `garde`, `reset`, `fw`.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_attr.h"
#include "esp_task_wdt.h"
#include "nvs_flash.h"
#include "protocol_examples_common.h"
#include "mqtt_client.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/util/util.h"

static const char *TAG = "ble_node";

#define NODE          CONFIG_BLE_NODE_NAME
#define ADV_TOPIC     "lifeos/ble/" NODE "/adv"
#define STATUS_TOPIC  "lifeos/sys/ble-" NODE "/status"
#define LWT_MSG       "{\"status\":\"offline\"}"
#define FW_VERSION    "0.2"
#define GARDE_PLAFOND_S 3600

extern const uint8_t ca_chain_pem_start[]  asm("_binary_ca_chain_pem_start");
extern const uint8_t client_crt_start[]    asm("_binary_client_crt_start");
extern const uint8_t client_key_start[]    asm("_binary_client_key_start");

/* ---- agrégation des adresses vues pendant une fenêtre ------------------------------ */
#define SEEN_MAX 48
typedef struct { uint8_t val[6]; int8_t rssi; } seen_t;   /* val : ordre NimBLE, val[5] = octet de poids fort */
static seen_t   s_seen[SEEN_MAX];
static int      s_seen_n;
static uint32_t s_adv_total, s_adv_rpa, s_adv_dropped, s_batches;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static esp_mqtt_client_handle_t s_mqtt;
static volatile bool s_mqtt_up;

/* ---- garde-fous (v0.2) ---------------------------------------------------------------- */
static volatile int64_t s_mqtt_down_since_us;   /* 0 = connecté */
static volatile int64_t s_last_ack_us;          /* dernier statut QoS 1 accusé par le broker */
static volatile int64_t s_last_adv_us;          /* dernière annonce BLE reçue, quelle qu'elle soit */
static volatile int     s_status_msg_id = -1;

/* Survit à esp_restart() (pas à une coupure d'alimentation) : pourquoi on a redémarré, et combien
 * de fois d'affilée — pour l'écrire dans le statut suivant et espacer les redémarrages. */
#define GARDE_MAGIC 0x6D6C6E32u
static RTC_NOINIT_ATTR uint32_t s_garde_magic;
static RTC_NOINIT_ATTR char     s_garde_raison[24];
static RTC_NOINIT_ATTR uint32_t s_gardes_consecutives;
static char s_garde_precedente[24];             /* la raison du redémarrage qui a mené ICI */

static const char *nom_reset(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:  return "alimentation";
    case ESP_RST_SW:       return "logiciel";
    case ESP_RST_PANIC:    return "panique";
    case ESP_RST_INT_WDT:  return "wdt_interruption";
    case ESP_RST_TASK_WDT: return "wdt_tache";
    case ESP_RST_WDT:      return "wdt";
    case ESP_RST_BROWNOUT: return "sous_tension";
    case ESP_RST_DEEPSLEEP:return "veille";
    default:               return "autre";
    }
}

static void redemarrer(const char *raison)
{
    ESP_LOGE(TAG, "GARDE-FOU : %s — redémarrage", raison);
    s_garde_magic = GARDE_MAGIC;
    strlcpy(s_garde_raison, raison, sizeof s_garde_raison);
    s_gardes_consecutives++;
    vTaskDelay(pdMS_TO_TICKS(200));    /* laisse partir le journal série */
    esp_restart();
}

static void garde_fous(int64_t now)
{
    int64_t seuil_down = (int64_t) CONFIG_BLE_REBOOT_MQTT_DOWN_S << (s_gardes_consecutives < 4 ? s_gardes_consecutives : 4);
    if (seuil_down > GARDE_PLAFOND_S) {
        seuil_down = GARDE_PLAFOND_S;
    }
    if (s_mqtt_down_since_us && now - s_mqtt_down_since_us > seuil_down * 1000000LL) {
        redemarrer("mqtt_coupe");
    }
    if (s_mqtt_up && now - s_last_ack_us > (int64_t) CONFIG_BLE_REBOOT_NO_ACK_S * 1000000LL) {
        redemarrer("broker_muet");
    }
    if (now - s_last_adv_us > (int64_t) CONFIG_BLE_REBOOT_SCAN_STALL_S * 1000000LL) {
        redemarrer("scan_fige");
    }
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    if (ev->type != BLE_GAP_EVENT_DISC) {
        return 0;
    }
    const ble_addr_t *a = &ev->disc.addr;
    int8_t rssi = ev->disc.rssi;
    s_adv_total++;
    s_last_adv_us = esp_timer_get_time();
    /* Seulement les adresses aléatoires RÉSOLVABLES : type random ET bits 7:6 du MSB = 01. */
    if (a->type != BLE_ADDR_RANDOM || (a->val[5] & 0xC0) != 0x40) {
        return 0;
    }
    s_adv_rpa++;
    if (rssi < CONFIG_BLE_RSSI_MIN) {
        return 0;
    }
    portENTER_CRITICAL(&s_mux);
    int i;
    for (i = 0; i < s_seen_n; i++) {
        if (memcmp(s_seen[i].val, a->val, 6) == 0) {
            if (rssi > s_seen[i].rssi) {
                s_seen[i].rssi = rssi;
            }
            break;
        }
    }
    if (i == s_seen_n) {
        if (s_seen_n < SEEN_MAX) {
            memcpy(s_seen[s_seen_n].val, a->val, 6);
            s_seen[s_seen_n].rssi = rssi;
            s_seen_n++;
        } else {
            s_adv_dropped++;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    return 0;
}

static void start_scan(void)
{
    struct ble_gap_disc_params p = {0};
    p.passive = 1;
    p.filter_duplicates = 0;          /* on veut CHAQUE annonce : le RSSI max de la fenêtre en dépend */
    p.itvl = BLE_GAP_SCAN_ITVL_MS(CONFIG_BLE_SCAN_ITVL_MS);
    p.window = BLE_GAP_SCAN_WIN_MS(CONFIG_BLE_SCAN_WINDOW_MS);
    p.filter_policy = BLE_HCI_SCAN_FILT_NO_WL;
    int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_disc rc=%d", rc);
    } else {
        ESP_LOGI(TAG, "scan passif démarré (itvl %d ms, window %d ms)", CONFIG_BLE_SCAN_ITVL_MS, CONFIG_BLE_SCAN_WINDOW_MS);
    }
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_util_ensure_addr rc=%d", rc);
    }
    start_scan();
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "hôte NimBLE réinitialisé (raison %d) — le scan repart au prochain sync", reason);
}

static void host_task(void *param)
{
    nimble_port_run();                 /* ne rend la main qu'à nimble_port_stop() */
    nimble_port_freertos_deinit();
}

/* ---- publication ------------------------------------------------------------------- */
static int iso_now(char *out, size_t n)
{
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    if (tm.tm_year + 1900 < 2020) {
        return 0;                      /* pas encore d'heure SNTP : on n'invente pas de `ts` */
    }
    return (int) strftime(out, n, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

static void publish_status(void)
{
    if (!s_mqtt_up) {
        return;
    }
    char ts[32];
    char buf[480];
    int have_ts = iso_now(ts, sizeof ts);
    int len = snprintf(buf, sizeof buf,
                       "{\"status\":\"online\",%s%s%s\"interval\":%d,\"uptime_s\":%lld,"
                       "\"adv_total\":%lu,\"adv_rpa\":%lu,\"adv_dropped\":%lu,\"batches\":%lu,\"heap_free\":%lu,"
                       "\"fw\":\"" FW_VERSION "\",\"reset\":\"%s\",\"garde\":\"%s\",\"gardes_consecutives\":%lu%s}",
                       have_ts ? "\"ts\":\"" : "", have_ts ? ts : "", have_ts ? "\"," : "",
                       CONFIG_BLE_STATUS_S, (long long) (esp_timer_get_time() / 1000000),
                       (unsigned long) s_adv_total, (unsigned long) s_adv_rpa, (unsigned long) s_adv_dropped,
                       (unsigned long) s_batches, (unsigned long) esp_get_free_heap_size(),
                       nom_reset(esp_reset_reason()), s_garde_precedente, (unsigned long) s_gardes_consecutives,
                       /* sans heure, le juge ne peut pas dater le battement : le DIRE plutôt que se taire */
                       have_ts ? "" : ",\"detail\":\"non daté : aucun serveur NTP n'a répondu\"");
    int id = esp_mqtt_client_publish(s_mqtt, STATUS_TOPIC, buf, len, 1, 1);   /* QoS 1, RETENU (contrat du juge) */
    if (id > 0) {
        s_status_msg_id = id;          /* son accusé (MQTT_EVENT_PUBLISHED) prouve que le broker nous entend */
    }
}

static void flush_task(void *param)
{
    static seen_t local[SEEN_MAX];
    static char buf[SEEN_MAX * 36 + 64];
    int64_t last_status = 0;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));     /* v0.2 : cette tâche figée = redémarrage (TWDT 30 s) */
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CONFIG_BLE_FLUSH_MS));
        esp_task_wdt_reset();
        portENTER_CRITICAL(&s_mux);
        int n = s_seen_n;
        memcpy(local, s_seen, n * sizeof(seen_t));
        s_seen_n = 0;
        portEXIT_CRITICAL(&s_mux);
        if (s_mqtt_up && n > 0) {
            int len = snprintf(buf, sizeof buf, "{\"n\":\"%s\",\"adv\":[", NODE);
            for (int i = 0; i < n && len < (int) sizeof buf - 40; i++) {
                const uint8_t *v = local[i].val;   /* affichage MSB en premier, comme btmon / Cœos */
                len += snprintf(buf + len, sizeof buf - len,
                                "%s{\"a\":\"%02X:%02X:%02X:%02X:%02X:%02X\",\"r\":%d}",
                                i ? "," : "", v[5], v[4], v[3], v[2], v[1], v[0], local[i].rssi);
            }
            len += snprintf(buf + len, sizeof buf - len, "]}");
            esp_mqtt_client_publish(s_mqtt, ADV_TOPIC, buf, len, 0, 0);   /* flux : QoS 0, non retenu */
            s_batches++;
        }
        int64_t now = esp_timer_get_time();
        if (now - last_status >= (int64_t) CONFIG_BLE_STATUS_S * 1000000LL) {
            publish_status();
            last_status = now;
        }
        garde_fous(now);
    }
}

/* ---- MQTT -------------------------------------------------------------------------- */
static void mqtt_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t) id) {
    case MQTT_EVENT_CONNECTED:
        s_mqtt_up = true;
        s_mqtt_down_since_us = 0;
        s_last_ack_us = esp_timer_get_time();     /* la connexion elle-même vaut accusé */
        s_gardes_consecutives = 0;                /* il a retrouvé le broker : les gardes repartent de zéro */
        ESP_LOGI(TAG, "MQTT connecté");
        publish_status();
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_mqtt_up = false;
        if (!s_mqtt_down_since_us) {
            s_mqtt_down_since_us = esp_timer_get_time();
        }
        ESP_LOGW(TAG, "MQTT déconnecté");
        break;
    case MQTT_EVENT_PUBLISHED:
        if (ev->msg_id == s_status_msg_id) {
            s_last_ack_us = esp_timer_get_time();
        }
        break;
    case MQTT_EVENT_ERROR:
        if (ev->error_handle && ev->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
            ESP_LOGE(TAG, "MQTT transport : esp-tls 0x%x, tls stack 0x%x, errno %d",
                     ev->error_handle->esp_tls_last_esp_err, ev->error_handle->esp_tls_stack_err,
                     ev->error_handle->esp_transport_sock_errno);
        }
        break;
    default:
        break;
    }
}

static void mqtt_start(void)
{
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = CONFIG_BLE_MQTT_URI,
        .broker.verification.certificate = (const char *) ca_chain_pem_start,
        /* Le certificat du broker porte une adresse IP en SAN ; mbedTLS ne vérifie pas
         * un SAN IP → on saute la vérification du nom, la CA privée authentifie seule le broker. */
        .broker.verification.skip_cert_common_name_check = true,
        .credentials.authentication.certificate = (const char *) client_crt_start,
        .credentials.authentication.key = (const char *) client_key_start,
        .session.last_will.topic = STATUS_TOPIC,
        .session.last_will.msg = LWT_MSG,
        .session.last_will.msg_len = sizeof(LWT_MSG) - 1,
        .session.last_will.qos = 1,
        .session.last_will.retain = 1,
        .session.keepalive = 30,
        .network.reconnect_timeout_ms = 5000,
        .buffer.size = 2048,
    };
    s_mqtt = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, mqtt_event, NULL);
    esp_mqtt_client_start(s_mqtt);
}

/* ---- démarrage --------------------------------------------------------------------- */
void app_main(void)
{
    /* v0.2 : relire la raison du redémarrage précédent (RTC), puis l'effacer pour le suivant. */
    if (s_garde_magic == GARDE_MAGIC && esp_reset_reason() == ESP_RST_SW) {
        strlcpy(s_garde_precedente, s_garde_raison, sizeof s_garde_precedente);
    } else {
        s_gardes_consecutives = 0;     /* mise sous tension ou autre cause : la mémoire RTC n'a pas de sens */
    }
    s_garde_magic = 0;
    s_garde_raison[0] = 0;
    int64_t boot = esp_timer_get_time();
    s_mqtt_down_since_us = boot ? boot : 1;      /* pas encore connecté : le garde-fou court dès le démarrage */
    s_last_adv_us = boot;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    /* v0.2 : SNTP AVANT le Wi-Fi, pour que la requête DHCP demande le serveur NTP (option 42).
     * Ordre : celui du DHCP (index 0), puis la passerelle du VLAN, puis pool.ntp.org. La v0.1 ne
     * visait que pool.ntp.org, injoignable depuis lifeOS : statut jamais daté depuis le 16/09. */
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(2,
                                 ESP_SNTP_SERVER_LIST(CONFIG_BLE_NTP_FALLBACK, "pool.ntp.org"));
    sntp.start = false;
    sntp.server_from_dhcp = true;
    sntp.renew_servers_after_new_IP = true;
    sntp.index_of_first_server = 1;              /* 0 = celui du DHCP, la liste vient après */
    sntp.ip_event_to_renew = IP_EVENT_STA_GOT_IP;
    esp_netif_sntp_init(&sntp);

    ESP_ERROR_CHECK(example_connect());          /* Wi-Fi station, bloque jusqu'à l'IP */
    esp_netif_sntp_start();                      /* non bloquant : `ts` apparaît quand l'heure est là */

    mqtt_start();

    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);

    xTaskCreate(flush_task, "ble_flush", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "nœud %s prêt — %s toutes les %d ms, statut toutes les %d s", NODE, ADV_TOPIC,
             CONFIG_BLE_FLUSH_MS, CONFIG_BLE_STATUS_S);
}
