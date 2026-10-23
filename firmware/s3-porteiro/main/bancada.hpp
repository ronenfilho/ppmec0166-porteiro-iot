#pragma once

// Bancada de compressão da galeria (TurboQuant 4 bits, int8, KS2) para a avaliação offline.
// Comandos pela USB nativa, ver coleta_serial.cpp ("BEN?" + opcode + uint32 tamanho + payload).

#include <cstddef>
#include <cstdint>
#include <string>

// Executa um comando da bancada e devolve a resposta em JSON (uma linha).
std::string bancada_comando(char op, const uint8_t *payload, size_t len);
