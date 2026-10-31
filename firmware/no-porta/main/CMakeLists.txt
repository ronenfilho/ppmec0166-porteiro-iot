idf_component_register(SRCS main.c
                       INCLUDE_DIRS .
                       REQUIRES porteiro_lora nvs_flash esp_driver_gpio esp_driver_ledc esp_timer)
