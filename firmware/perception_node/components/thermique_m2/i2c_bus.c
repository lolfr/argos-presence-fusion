/* i2c_bus.c — cf. i2c_bus.h */
#include "i2c_bus.h"
#include "soft_i2c.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "i2c";
static bool s_up = false;
static int  s_sda = CONFIG_M2_I2C_SDA_GPIO, s_scl = CONFIG_M2_I2C_SCL_GPIO;

int i2c_bus_sda(void) { return s_sda; }
int i2c_bus_scl(void) { return s_scl; }

esp_err_t i2c_bus_init(void)
{
    return i2c_bus_init_pins(CONFIG_M2_I2C_SDA_GPIO, CONFIG_M2_I2C_SCL_GPIO);
}

esp_err_t i2c_bus_init_pins(int sda, int scl)
{
    if (s_up) {
        return ESP_OK;
    }
    s_sda = sda; s_scl = scl;
    soft_i2c_init(sda, scl, CONFIG_M2_I2C_FREQ_KHZ);
    s_up = true;
    return ESP_OK;
}

void i2c_bus_deinit(void)
{
    if (s_up) {
        soft_i2c_deinit();
        s_up = false;
    }
}

static const char *who_is(uint8_t a)
{
    switch (a) {
    case MLX90640_I2C_ADDR: return "MLX90640 caméra thermique";
    case 0x62:              return "SCD41 CO2";
    case 0x10:              return "VEML7700 lumière";
    case 0x76: case 0x77:   return "BME680/BMP280";
    case 0x3C: case 0x3D:   return "écran OLED SSD1306";
    case 0x68: case 0x69:   return "IMU MPU/ICM ou RTC DS3231";
    default:                return "";
    }
}

int i2c_bus_scan(bool *found_mlx, bool *bus_stuck)
{
    if (found_mlx) *found_mlx = false;
    if (bus_stuck) *bus_stuck = false;
    if (!s_up) {
        ESP_LOGE(TAG, "scan impossible : bus non initialisé");
        return 0;
    }
    ESP_LOGI(TAG, "balayage 0x08..0x77 ...");
    int found = 0, run_from_8 = 0;
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (soft_i2c_probe(a)) {
            found++;
            if (a == 0x08 + run_from_8) run_from_8++;
            const char *who = who_is(a);
            ESP_LOGI(TAG, "  0x%02X répond  %s%s", a, who[0] ? "<-- " : "", who);
            if (a == MLX90640_I2C_ADDR && found_mlx) *found_mlx = true;
        }
    }
    if (run_from_8 >= 3 && found == run_from_8) {
        ESP_LOGE(TAG, "%d adresses consécutives depuis 0x08 = FAUX positifs, bus bloqué (SDA bas)", found);
        if (bus_stuck) *bus_stuck = true;
        if (found_mlx) *found_mlx = false;
        return 0;
    }
    if (found == 0) ESP_LOGE(TAG, "AUCUN périphérique sur le bus");
    else            ESP_LOGI(TAG, "%d périphérique(s)", found);
    return found;
}
