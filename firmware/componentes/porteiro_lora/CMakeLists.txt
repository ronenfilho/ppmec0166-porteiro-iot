# Rádio LoRa do porteiro, compartilhado pelo S3 (gateway) e pelo nó da porta (ESP32 DevKit + shield T-Higrow):
# driver mínimo do SX1276 e o enlace autenticado (AES-128-GCM com contador contra repetição).
idf_component_register(SRCS sx1276.c enlace.c
                       INCLUDE_DIRS .
                       REQUIRES esp_driver_spi esp_driver_gpio esp_timer mbedtls nvs_flash)
