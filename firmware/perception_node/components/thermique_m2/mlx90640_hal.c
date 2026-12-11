/*
 * mlx90640_hal.c — glue entre la lib Melexis (MLX90640_I2C_Driver.h) et l'I2C
 * logiciel. Mots 16 bits big-endian côté capteur. Lectures longues découpées en
 * tranches (le capteur auto-incrémente), chaque tranche rejouée jusqu'à 4 fois.
 */
#include <string.h>
#include "MLX90640_I2C_Driver.h"
#include "mlx90640_hal.h"
#include "i2c_bus.h"
#include "soft_i2c.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "mlx_hal";
#define CHUNK_WORDS 32
static uint32_t s_retries = 0, s_failures = 0;

uint32_t mlx_hal_retries(void)  { return s_retries; }
uint32_t mlx_hal_failures(void) { return s_failures; }
int      mlx_hal_freq_khz(void) { return soft_i2c_freq(); }
int      mlx_hal_set_freq_khz(int khz) { soft_i2c_set_freq(khz); return 0; }

void MLX90640_I2CInit(void) { /* le bus est déjà initialisé par i2c_bus_init */ }
void MLX90640_I2CFreqSet(int freq) { (void)freq; }

int MLX90640_I2CGeneralReset(void)
{
    uint8_t cmd = 0x06;
    return soft_i2c_write_read(0x00, &cmd, 1, NULL, 0) ? 0 : -1;
}

int MLX90640_I2CRead(uint8_t slaveAddr, uint16_t startAddress, uint16_t nMemAddressRead, uint16_t *data)
{
    static uint8_t rx[CHUNK_WORDS * 2];
    uint16_t done = 0;
    while (done < nMemAddressRead) {
        uint16_t n = nMemAddressRead - done;
        if (n > CHUNK_WORDS) n = CHUNK_WORDS;
        uint16_t addr = startAddress + done;
        uint8_t cmd[2] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xFF) };
        bool ok = false;
        for (int attempt = 0; attempt < 4 && !ok; attempt++) {
            ok = soft_i2c_write_read(slaveAddr, cmd, 2, rx, n * 2);
            if (!ok) {
                s_retries++;
                vTaskDelay(pdMS_TO_TICKS(5));
            }
        }
        if (!ok) {
            s_failures++;
            ESP_LOGW(TAG, "lecture 0x%04X x%u : NACK/timeout après 4 essais", addr, n);
            return -1;
        }
        for (uint16_t i = 0; i < n; i++) {
            data[done + i] = ((uint16_t)rx[2 * i] << 8) | rx[2 * i + 1];
        }
        done += n;
    }
    return 0;
}

int MLX90640_I2CWrite(uint8_t slaveAddr, uint16_t writeAddress, uint16_t data)
{
    uint8_t cmd[4] = { (uint8_t)(writeAddress >> 8), (uint8_t)(writeAddress & 0xFF),
                       (uint8_t)(data >> 8), (uint8_t)(data & 0xFF) };
    bool ok = false;
    for (int attempt = 0; attempt < 4 && !ok; attempt++) {
        ok = soft_i2c_write_read(slaveAddr, cmd, 4, NULL, 0);
        if (!ok) { s_retries++; vTaskDelay(pdMS_TO_TICKS(5)); }
    }
    if (!ok) {
        s_failures++;
        ESP_LOGW(TAG, "écriture 0x%04X=0x%04X : NACK", writeAddress, data);
        return -1;
    }
    uint16_t back = 0;
    if (MLX90640_I2CRead(slaveAddr, writeAddress, 1, &back) != 0) return -1;
    return (back == data) ? 0 : -2;
}
