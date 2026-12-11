/* thermal_check.c — cf. thermal_check.h */
#include "thermal_check.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "MLX90640_API.h"
#include "MLX90640_I2C_Driver.h"
#include "i2c_bus.h"
#include "mlx90640_hal.h"

static const char *TAG = "thermique";

#define REFRESH_2HZ    0x02   /* 2 sous-pages/s => 1 image/s, tenable à 100 kHz */
#define EMISSIVITY     0.95f
#define READY_TIMEOUT_MS 2500

static SemaphoreHandle_t s_mtx;
static thermal_status_t  s_st;
static float             s_img[768];
static bool              s_have_img = false;

static uint16_t       s_ee[832];
static uint16_t       s_frame[834];
static paramsMLX90640 s_params;

static const char *ee_err_name(int e)
{
    if (e < 0 && e != -1) e = -e;   /* la lib renvoie des codes négatifs */
    switch (e) {
    case MLX90640_I2C_NACK_ERROR:           return "NACK I2C";
    case MLX90640_I2C_WRITE_ERROR:          return "écriture I2C";
    case MLX90640_BROKEN_PIXELS_NUM_ERROR:  return "trop de pixels cassés (>4)";
    case MLX90640_OUTLIER_PIXELS_NUM_ERROR: return "trop de pixels aberrants (>4)";
    case MLX90640_BAD_PIXELS_NUM_ERROR:     return "trop de mauvais pixels (>4)";
    case MLX90640_ADJACENT_BAD_PIXELS_ERROR:return "mauvais pixels adjacents";
    case MLX90640_EEPROM_DATA_ERROR:        return "EEPROM incohérente";
    case -1:                                return "le capteur a cessé de répondre en cours de lecture (NACK)";
    default:                                return "inconnu";
    }
}

/* Attend le bit data-ready avec timeout — la lib Melexis, elle, attend sans fin. */
static bool wait_data_ready(void)
{
    int64_t t0 = esp_timer_get_time();
    while (esp_timer_get_time() - t0 < READY_TIMEOUT_MS * 1000LL) {
        uint16_t status = 0;
        if (MLX90640_I2CRead(MLX90640_I2C_ADDR, MLX90640_STATUS_REG, 1, &status) != 0) {
            return false;
        }
        if (MLX90640_GET_DATA_READY(status)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

static void analyse(const float *img, thermal_status_t *st)
{
    float mn = 1e9f, mx = -1e9f, sum = 0;
    int   absurd = 0, hot = 0;
    static uint8_t seen[1400]; /* niveaux de 0,5 °C entre -40 et 660 */
    memset(seen, 0, sizeof(seen));
    int distinct = 0;
    for (int i = 0; i < 768; i++) {
        float v = img[i];
        if (!(v > -40.0f && v < 300.0f) || isnan(v)) {
            absurd++;
            continue;
        }
        if (v < mn) mn = v;
        if (v > mx) { mx = v; hot = i; }
        sum += v;
        int lvl = (int)((v + 40.0f) * 2.0f);
        if (lvl >= 0 && lvl < (int)sizeof(seen) && !seen[lvl]) {
            seen[lvl] = 1;
            distinct++;
        }
    }
    int valid = 768 - absurd;
    st->tmin = valid ? mn : 0;
    st->tmax = valid ? mx : 0;
    st->tmean = valid ? sum / valid : 0;
    st->hot_x = hot % 32;
    st->hot_y = hot / 32;
    st->absurd_pixels = absurd;
    st->distinct_levels = distinct;
}

static void thermal_task(void *arg)
{
    (void)arg;
    MLX90640_I2CInit();

    /* 0. qualité du lien : 200 lectures d'un même mot (ID capteur, 0x2407) */
    {
        int bad = 0;
        uint16_t w = 0;
        uint32_t r0 = mlx_hal_retries();
        for (int i = 0; i < 200; i++) {
            if (MLX90640_I2CRead(MLX90640_I2C_ADDR, 0x2407, 1, &w) != 0) {
                bad++;
            }
        }
        uint32_t retried = mlx_hal_retries() - r0;
        ESP_LOGI(TAG, "qualité du lien @%d kHz : 200 lectures d'1 mot -> %lu rejouées, %d perdues (id=%04X)",
                 mlx_hal_freq_khz(), (unsigned long)retried, bad, w);
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        s_st.link_retried = (int)retried;
        s_st.link_lost = bad;
        xSemaphoreGive(s_mtx);
        if (retried > 0 || bad > 0) {
            ESP_LOGW(TAG, "lien I2C INSTABLE : contact ou alimentation 3V3 de la caméra à revoir");
        }
    }

    /* 1. EEPROM : un lien marginal rend des octets FAUX avec des ACK valides. On exige
     * deux dumps consécutifs identiques (max 5 tentatives) ; repli à 50 kHz à mi-chemin. */
    static uint16_t ee2[832];
    int err = -1, dumps = 0;
    for (int attempt = 0; attempt < 5 && err != 0; attempt++) {
        if (attempt == 3 && mlx_hal_freq_khz() > 50) {
            ESP_LOGW(TAG, "EEPROM instable à %d kHz : passage à 50 kHz", mlx_hal_freq_khz());
            mlx_hal_set_freq_khz(50);
        }
        if (MLX90640_DumpEE(MLX90640_I2C_ADDR, s_ee) != 0) { dumps++; continue; }
        if (MLX90640_DumpEE(MLX90640_I2C_ADDR, ee2) != 0)  { dumps++; continue; }
        dumps += 2;
        if (memcmp(s_ee, ee2, sizeof(s_ee)) == 0) {
            err = 0;
        } else {
            int diff = 0;
            for (int i = 0; i < 832; i++) diff += (s_ee[i] != ee2[i]);
            ESP_LOGW(TAG, "deux dumps EEPROM DIFFÈRENT sur %d mot(s) : octets corrompus sans NACK -> lien marginal", diff);
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            s_st.ee_mismatch++;
            xSemaphoreGive(s_mtx);
        }
    }
    if (err == 0) {
        ESP_LOGI(TAG, "EEPROM lue et VÉRIFIÉE @%d kHz en %d dump(s) (%lu transactions rejouées, %lu perdues)%s",
                 mlx_hal_freq_khz(), dumps, (unsigned long)mlx_hal_retries(), (unsigned long)mlx_hal_failures(),
                 dumps > 2 ? "  <- lien instable" : "");
        err = MLX90640_ExtractParameters(s_ee, &s_params);
    } else {
        ESP_LOGE(TAG, "impossible d'obtenir deux dumps EEPROM identiques en 5 essais : lien trop instable");
        err = -1;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_st.eeprom_ok = (err == 0);
    s_st.eeprom_err = err;
    if (err) {
        snprintf(s_st.last_error, sizeof(s_st.last_error), "EEPROM/calibration : %s (code %d)", ee_err_name(err), err);
    }
    xSemaphoreGive(s_mtx);

    if (err) {
        ESP_LOGE(TAG, "EEPROM/calibration KO : %s (code %d)", ee_err_name(err), err);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "EEPROM lue, calibration extraite (id %04X-%04X-%04X, kVdd=%d vdd25=%d)",
             s_ee[7], s_ee[8], s_ee[9], s_params.kVdd, s_params.vdd25);

    if (MLX90640_SetRefreshRate(MLX90640_I2C_ADDR, REFRESH_2HZ) != 0) {
        ESP_LOGW(TAG, "réglage cadence 2 Hz refusé (on continue)");
    }
    MLX90640_SetChessMode(MLX90640_I2C_ADDR);

    /* 2. images en continu */
    static float img[768];
    uint8_t subpages_seen = 0;
    while (1) {
        if (!wait_data_ready()) {
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            s_st.i2c_errors++;
            snprintf(s_st.last_error, sizeof(s_st.last_error), "trame : data-ready jamais levé (%d ms)", READY_TIMEOUT_MS);
            xSemaphoreGive(s_mtx);
            ESP_LOGW(TAG, "pas de trame en %d ms", READY_TIMEOUT_MS);
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        int r = MLX90640_GetFrameData(MLX90640_I2C_ADDR, s_frame);
        if (r < 0) {
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            s_st.i2c_errors++;
            snprintf(s_st.last_error, sizeof(s_st.last_error), "GetFrameData a échoué (%d)", r);
            xSemaphoreGive(s_mtx);
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        float vdd = MLX90640_GetVdd(s_frame, &s_params);
        float ta  = MLX90640_GetTa(s_frame, &s_params);
        float tr  = ta - 8.0f; /* température réfléchie, convention Melexis */
        MLX90640_CalculateTo(s_frame, &s_params, EMISSIVITY, tr, img);
        int sub = MLX90640_GetSubPageNumber(s_frame);
        subpages_seen |= (1u << (sub & 1));

        if (subpages_seen == 0x3) {
            thermal_status_t tmp = {0};
            analyse(img, &tmp);
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            s_st.images++;
            s_st.vdd = vdd;
            s_st.ta = ta;
            s_st.tmin = tmp.tmin; s_st.tmax = tmp.tmax; s_st.tmean = tmp.tmean;
            s_st.hot_x = tmp.hot_x; s_st.hot_y = tmp.hot_y;
            s_st.absurd_pixels = tmp.absurd_pixels;
            s_st.distinct_levels = tmp.distinct_levels;
            bool coherent = (ta > -10.0f && ta < 70.0f) && (vdd > 2.7f && vdd < 3.8f)
                            && tmp.absurd_pixels < 20 && tmp.distinct_levels >= 4;
            if (coherent) {
                s_st.frame_ok = true;
            } else if (!s_st.frame_ok) {
                snprintf(s_st.last_error, sizeof(s_st.last_error),
                         "image incohérente : Ta=%.1f Vdd=%.2f absurdes=%d niveaux=%d",
                         ta, vdd, tmp.absurd_pixels, tmp.distinct_levels);
            }
            memcpy(s_img, img, sizeof(s_img));
            s_have_img = true;
            xSemaphoreGive(s_mtx);
        }
    }
}

void thermal_start(bool present)
{
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateMutex();
    }
    memset(&s_st, 0, sizeof(s_st));
    s_st.present = present;
    if (!present) {
        snprintf(s_st.last_error, sizeof(s_st.last_error), "0x33 absent du bus");
        return;
    }
    xTaskCreate(thermal_task, "mlx90640", 8192, NULL, 1, NULL);
}

void thermal_get_status(thermal_status_t *out)
{
    if (!s_mtx) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_mtx);
}

bool thermal_get_image(float *out768)
{
    if (!s_mtx) {
        return false;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool ok = s_have_img;
    if (ok) {
        memcpy(out768, s_img, sizeof(s_img));
    }
    xSemaphoreGive(s_mtx);
    return ok;
}

void thermal_print_ascii(void)
{
    static float img[768];
    thermal_status_t st;
    thermal_get_status(&st);
    if (!thermal_get_image(img)) {
        return;
    }
    /* Échelle relative min..max, 10 niveaux. Le chaud est dense, le froid vide. */
    static const char ramp[] = " .:-=+*#%@";
    float lo = st.tmin, hi = st.tmax;
    if (hi - lo < 1.0f) {
        hi = lo + 1.0f;
    }
    printf("\n[THERMIQUE] image #%d  Ta=%.1f°C  Vdd=%.2fV  min=%.1f  moy=%.1f  MAX=%.1f°C (col %d, lig %d)\n",
           st.images, st.ta, st.vdd, st.tmin, st.tmean, st.tmax, st.hot_x, st.hot_y);
    printf("            échelle : ' '=%.1f°C ... '@'=%.1f°C   (pixels absurdes=%d, niveaux=%d)\n",
           lo, hi, st.absurd_pixels, st.distinct_levels);
    printf("      +%.*s+\n", 32, "--------------------------------");
    for (int y = 0; y < 24; y++) {
        char line[34];
        for (int x = 0; x < 32; x++) {
            float v = img[y * 32 + x];
            int k = (int)((v - lo) / (hi - lo) * 9.0f + 0.5f);
            if (k < 0) k = 0;
            if (k > 9) k = 9;
            if (!(v > -40.0f && v < 300.0f)) k = -1;
            line[x] = (k < 0) ? '?' : ramp[k];
        }
        line[32] = 0;
        printf("  %2d  |%s|\n", y, line);
    }
    printf("      +%.*s+\n\n", 32, "--------------------------------");
}
