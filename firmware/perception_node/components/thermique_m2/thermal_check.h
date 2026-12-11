/* thermal_check.h — tâche de lecture MLX90640 : EEPROM, calibration, images °C, verdict. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool  present;        /* 0x33 a répondu au scan                          */
    bool  eeprom_ok;      /* EEPROM lue + paramètres extraits sans erreur     */
    int   eeprom_err;     /* code d'erreur Melexis si eeprom_ok == false      */
    bool  frame_ok;       /* au moins une image complète et cohérente         */
    int   images;         /* images complètes (2 sous-pages) depuis le boot   */
    int   i2c_errors;     /* échecs de lecture de trame                       */
    float vdd, ta;        /* tension et température ambiante vues par la puce */
    float tmin, tmax, tmean;
    int   hot_x, hot_y;   /* pixel le plus chaud (colonne 0..31, ligne 0..23) */
    int   absurd_pixels;  /* pixels hors [-40 ; 300] °C                        */
    int   distinct_levels;/* niveaux distincts (0,5 °C) — <4 = image figée    */
    int   link_retried;   /* test de lien : lectures rejouées sur 200                  */
    int   link_lost;      /* test de lien : lectures perdues après 4 essais            */
    int   ee_mismatch;    /* paires de dumps EEPROM différentes (octets faux sans NACK) */
    char  last_error[80];
} thermal_status_t;

/* Démarre la tâche si present == true (sinon ne fait rien, le statut reste vide). */
void thermal_start(bool present);
void thermal_get_status(thermal_status_t *out);
/* Copie la dernière image (768 floats, ligne par ligne). false si aucune image. */
bool thermal_get_image(float *out768);
/* Imprime la dernière image en ASCII 32x24 (caractères, jamais la couleur). */
void thermal_print_ascii(void);
