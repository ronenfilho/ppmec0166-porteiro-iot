# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

add_compile_options(-fdiagnostics-color=always)
# driver do SX1276 e enlace LoRa, compartilhados com o nó da porta (firmware/no-porta)
set(EXTRA_COMPONENT_DIRS ../componentes)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(s3_porteiro)
