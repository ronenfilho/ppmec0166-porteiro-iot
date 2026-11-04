set(src_dirs        ./)

set(include_dirs    ./)

set(requires    human_face_recognition
                pedestrian_detect
                spiflash_fatfs
                esp_psram
                esp_timer
                esp_wifi
                esp_netif
                nvs_flash
                esp_http_server
                json
                mdns
                esp_driver_usb_serial_jtag
                mbedtls
                esp_https_server
                mqtt
                esp_app_format
                esp_driver_spi
                porteiro_lora
                esp_http_client
                lwip)

file(GLOB embed_files "${PROJECT_DIR}/faces/*.jpg")

idf_component_register(SRC_DIRS ${src_dirs} INCLUDE_DIRS ${include_dirs} REQUIRES ${requires}
                       EMBED_FILES ${embed_files}
                       EMBED_TXTFILES web/index.html certs/servercert.pem certs/prvtkey.pem certs/mqtt_ca.pem)
