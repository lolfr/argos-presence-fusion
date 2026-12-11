/* suivi.h — suivi des visages d'une image à l'autre par recouvrement (IoU).
 * Donne un id de piste stable : le juge y accroche identité et clignement. */
#pragma once
#include "argos.h"

/* Attribue v[i].id ; renvoie pour chaque visage true si la piste est NOUVELLE
 * (le module envoie alors une empreinte sans attendre le délai de 500 ms). */
void suivi_mettre_a_jour(visage_t *v, int n, int64_t t_ms, bool *nouvelle);
float suivi_iou(const boite_t *a, const boite_t *b);
