#pragma once

// Coleta de embeddings pela USB nativa (USB-Serial/JTAG), para avaliação offline sem depender de Wi-Fi.
// Protocolo descrito em coleta_serial.cpp.

#include "esp_err.h"

esp_err_t coleta_serial_start();
