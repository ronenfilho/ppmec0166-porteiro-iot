#pragma once

#include "esp_err.h"

// Sobe o servidor HTTP: página de captura (/) e API (/api/consulta, /api/cadastro, /api/cadastros, /api/status).
esp_err_t web_server_start();
