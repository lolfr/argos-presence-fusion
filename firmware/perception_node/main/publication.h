/* publication.h — MQTT mTLS (même schéma que mln_ble_node) + sérialisation du contrat §1. */
#pragma once
#include "argos.h"

void publication_demarrer(void);                 /* client MQTT, LWT, battement de statut */
bool publication_connectee(void);
void publication_perception(const perception_t *p);
void publication_statut(float fps, bool thermique_ok);

/* exposées pour les tests sur hôte */
uint16_t f32_vers_f16(float f);
int      perception_vers_json(const perception_t *p, const char *noeud, char *out, int taille);
