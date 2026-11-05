# Nó da barreira do porteiro IoT: ESP32-C3 SuperMini com laser KY-008, LDR KY-018 e o shield LoRa T-Higrow por fios.
cmake_minimum_required(VERSION 3.5)

# driver do SX1276 e enlace LoRa, compartilhados com o porteiro e o nó da porta
set(EXTRA_COMPONENT_DIRS ../componentes)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(no_barreira)
