/* soft_i2c.h — maître I2C logiciel (bit-bang GPIO, open-drain). Tolère le clock
 * stretching avec délai de garde, ne bloque jamais, libère un esclave coincé. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void soft_i2c_init(int sda, int scl, int freq_khz);
void soft_i2c_deinit(void);
void soft_i2c_set_freq(int freq_khz);
int  soft_i2c_freq(void);
/* Impulsions SCL jusqu'à libération de SDA puis STOP. Retourne le nb d'impulsions. */
int  soft_i2c_recover(void);
bool soft_i2c_probe(uint8_t addr7);
/* Écrit wn octets puis (si rn>0) relit rn octets après un START répété. false = NACK ou timeout. */
bool soft_i2c_write_read(uint8_t addr7, const uint8_t *w, int wn, uint8_t *r, int rn);
