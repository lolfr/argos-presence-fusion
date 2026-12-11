/* mlx90640_hal.h — extras de la glue I2C Melexis (stats + vitesse). */
#pragma once
#include <stdint.h>
uint32_t mlx_hal_retries(void);   /* transactions rejouées avec succès ou non */
uint32_t mlx_hal_failures(void);  /* transactions abandonnées après 4 essais */
int      mlx_hal_freq_khz(void);
int      mlx_hal_set_freq_khz(int khz);
