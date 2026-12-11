idf_component_register(SRCS "main.c" "modeles.cpp" "publication.c" "suivi.c" "thermique_visage.c"
                       INCLUDE_DIRS "."
                       REQUIRES mqtt nvs_flash esp_netif esp_timer mbedtls thermique_m2
                       EMBED_TXTFILES "certs/ca_chain.pem" "certs/client.crt" "certs/client.key")
