idf_component_register(SRCS main.c rc522.c hcsr04.c
                       INCLUDE_DIRS .
                       REQUIRES porteiro_lora nvs_flash esp_driver_gpio esp_driver_ledc esp_driver_spi esp_timer)
