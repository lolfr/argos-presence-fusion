/* soft_i2c.c — cf. soft_i2c.h */
#include "soft_i2c.h"
#include "driver/gpio.h"
#include "rom/ets_sys.h"
#include "esp_log.h"

static const char *TAG = "soft_i2c";
static int s_sda = -1, s_scl = -1, s_khz = 100;
static uint32_t s_half_us = 5;
#define STRETCH_TIMEOUT_US 3000

static inline void sda_hi(void) { gpio_set_level(s_sda, 1); }
static inline void sda_lo(void) { gpio_set_level(s_sda, 0); }
static inline void scl_lo(void) { gpio_set_level(s_scl, 0); }
static inline int  sda_rd(void) { return gpio_get_level(s_sda); }
static inline int  scl_rd(void) { return gpio_get_level(s_scl); }
static inline void dly(void)    { ets_delay_us(s_half_us); }

/* Relâche SCL et attend qu'il monte réellement (clock stretching). */
static bool scl_hi(void)
{
    gpio_set_level(s_scl, 1);
    uint32_t waited = 0;
    while (!scl_rd()) {
        if (waited >= STRETCH_TIMEOUT_US) {
            return false;
        }
        ets_delay_us(2);
        waited += 2;
    }
    return true;
}

void soft_i2c_set_freq(int khz)
{
    if (khz < 10) khz = 10;
    if (khz > 400) khz = 400;
    s_khz = khz;
    s_half_us = 500 / khz;   /* 100 kHz -> 5 µs ; 50 kHz -> 10 µs */
    if (s_half_us < 1) s_half_us = 1;
}

int soft_i2c_freq(void) { return s_khz; }

void soft_i2c_init(int sda, int scl, int khz)
{
    s_sda = sda; s_scl = scl;
    soft_i2c_set_freq(khz);
    gpio_reset_pin(sda);
    gpio_reset_pin(scl);
    gpio_set_direction(sda, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_direction(scl, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(sda, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(scl, GPIO_PULLUP_ONLY);
    sda_hi(); gpio_set_level(scl, 1);
    ets_delay_us(50);
    int p = soft_i2c_recover();
    ESP_LOGI(TAG, "I2C logiciel prêt : SDA=GPIO%d SCL=GPIO%d ~%d kHz%s", sda, scl, khz,
             p ? " (bus libéré au démarrage)" : "");
}

void soft_i2c_deinit(void)
{
    if (s_sda >= 0) { gpio_reset_pin(s_sda); gpio_reset_pin(s_scl); }
    s_sda = s_scl = -1;
}

static void i2c_start(void) { sda_hi(); scl_hi(); dly(); sda_lo(); dly(); scl_lo(); dly(); }
static void i2c_stop(void)  { sda_lo(); dly(); scl_hi(); dly(); sda_hi(); dly(); }

int soft_i2c_recover(void)
{
    int pulses = 0;
    sda_hi(); gpio_set_level(s_scl, 1); ets_delay_us(10);
    while (!sda_rd() && pulses < 16) {
        scl_lo(); ets_delay_us(10);
        gpio_set_level(s_scl, 1); ets_delay_us(10);
        pulses++;
    }
    i2c_stop();
    if (pulses) {
        ESP_LOGW(TAG, "bus libéré : %d impulsion(s) SCL, SDA=%s", pulses, sda_rd() ? "haut" : "TOUJOURS BAS");
    }
    return pulses;
}

/* true = ACK reçu ; false = NACK ou timeout de stretching */
static bool write_byte(uint8_t b)
{
    for (int i = 7; i >= 0; i--) {
        if (b & (1 << i)) sda_hi(); else sda_lo();
        dly();
        if (!scl_hi()) return false;
        dly();
        scl_lo();
    }
    sda_hi();              /* relâche SDA pour lire l'ACK */
    dly();
    if (!scl_hi()) return false;
    bool ack = (sda_rd() == 0);
    dly();
    scl_lo();
    return ack;
}

static bool read_byte(uint8_t *out, bool ack)
{
    uint8_t v = 0;
    sda_hi();
    for (int i = 7; i >= 0; i--) {
        dly();
        if (!scl_hi()) return false;
        if (sda_rd()) v |= (1 << i);
        dly();
        scl_lo();
    }
    if (ack) sda_lo(); else sda_hi();
    dly();
    if (!scl_hi()) return false;
    dly();
    scl_lo();
    sda_hi();
    *out = v;
    return true;
}

bool soft_i2c_probe(uint8_t addr7)
{
    i2c_start();
    bool ack = write_byte((uint8_t)(addr7 << 1));
    i2c_stop();
    return ack;
}

bool soft_i2c_write_read(uint8_t addr7, const uint8_t *w, int wn, uint8_t *r, int rn)
{
    bool ok = true;
    i2c_start();
    if (!write_byte((uint8_t)(addr7 << 1))) ok = false;
    for (int i = 0; ok && i < wn; i++) {
        if (!write_byte(w[i])) ok = false;
    }
    if (ok && rn > 0) {
        i2c_start();   /* START répété */
        if (!write_byte((uint8_t)((addr7 << 1) | 1))) ok = false;
        for (int i = 0; ok && i < rn; i++) {
            if (!read_byte(&r[i], i < rn - 1)) ok = false;
        }
    }
    i2c_stop();
    if (!ok) {
        soft_i2c_recover();   /* ne jamais laisser un esclave au milieu d'un octet */
    }
    return ok;
}
