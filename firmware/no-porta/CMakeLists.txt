# Nó da porta do porteiro IoT (etapa 4): ESP32 DevKit V1 + shield LilyGO T-Higrow LoRa, com o atuador.
cmake_minimum_required(VERSION 3.5)

# driver do SX1276 e enlace LoRa, compartilhados com o porteiro (firmware/s3-porteiro)
set(EXTRA_COMPONENT_DIRS ../componentes)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(no_porta)
