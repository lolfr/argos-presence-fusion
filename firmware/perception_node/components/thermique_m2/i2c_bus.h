/* i2c_bus.h — bus I2C du nœud (I2C logiciel, voir soft_i2c.h) + scan. */
#pragma once
#include <stdbool.h>
#include "esp_err.h"

#define MLX90640_I2C_ADDR 0x33

esp_err_t i2c_bus_init(void);                    /* broches de menuconfig */
esp_err_t i2c_bus_init_pins(int sda, int scl);
void      i2c_bus_deinit(void);
int       i2c_bus_sda(void);
int       i2c_bus_scl(void);
/* Balaye 0x08..0x77 ; *found_mlx = 0x33 a répondu ; *bus_stuck = SDA/SCL bas (retour 0). */
int       i2c_bus_scan(bool *found_mlx, bool *bus_stuck);
