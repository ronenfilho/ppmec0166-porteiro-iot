# Extrator de embeddings para o QEMU (experimento X1/A2 do docs/protocolo-experimentos.md).
# Mesmo sdkconfig e mesmas versões de componentes (dependencies.lock) do firmware do porteiro.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(qemu_extrator)
