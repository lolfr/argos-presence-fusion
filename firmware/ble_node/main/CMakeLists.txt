idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       REQUIRES mqtt bt nvs_flash esp_netif esp_event esp_wifi esp_timer lwip protocol_examples_common
                       EMBED_TXTFILES certs/ca_chain.pem certs/client.crt certs/client.key)
