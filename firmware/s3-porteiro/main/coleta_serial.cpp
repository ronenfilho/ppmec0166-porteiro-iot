#include "coleta_serial.hpp"

// Canal de coleta de embeddings pela USB nativa (USB-Serial/JTAG), sem depender de Wi-Fi.
// O console primário é a UART0; a USB-Serial/JTAG é só saída secundária de log, então a recepção fica livre.
//
// Protocolo (uma foto por vez):
//   PC -> S3:  "EMB?" + uint32 little-endian (tamanho) + JPEG
//   S3 -> PC:  uma linha "@EMB <json>\n", com o JSON igual ao de POST /api/embedding, mas cada embedding em
//              base64 (float32 little-endian) e um campo "crc" (CRC32 de todos os base64 concatenados), para o
//              PC descartar respostas corrompidas por log intercalado. Erro: "@ERR <mensagem>\n".
// No primeiro comando válido, os logs são silenciados até o próximo boot (evita intercalar com as respostas).
//
// Bancada de compressão (bancada.cpp):
//   PC -> S3:  "BEN?" + opcode (1 B) + uint32 LE (tamanho) + payload
//   S3 -> PC:  "@BEN <json>\n"

#include "cJSON.h"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "bancada.hpp"
#include "porteiro.hpp"
#include <cstring>
#include <string>

static const char *TAG = "coleta";

namespace {

constexpr size_t MAX_JPEG = CONFIG_PORTEIRO_MAX_UPLOAD_KB * 1024;

bool ler(uint8_t *buf, size_t n, TickType_t timeout)
{
    size_t lido = 0;
    while (lido < n) {
        int r = usb_serial_jtag_read_bytes(buf + lido, n - lido, timeout);
        if (r <= 0) {
            return false;
        }
        lido += r;
    }
    return true;
}

void escrever(const std::string &s)
{
    size_t enviado = 0;
    while (enviado < s.size()) {
        int r = usb_serial_jtag_write_bytes(s.data() + enviado, s.size() - enviado, pdMS_TO_TICKS(1000));
        if (r <= 0) {
            return; // host desconectado
        }
        enviado += r;
    }
}

std::string base64(const float *v, size_t n)
{
    size_t olen = 0;
    std::string out(4 * ((n * sizeof(float) + 2) / 3) + 1, '\0');
    mbedtls_base64_encode((unsigned char *)out.data(), out.size(), &olen, (const unsigned char *)v, n * sizeof(float));
    out.resize(olen);
    return out;
}

void responder(const uint8_t *jpeg, size_t len)
{
    ExtracaoResultado r;
    if (porteiro::extrair(jpeg, len, r) != ESP_OK) {
        escrever("@ERR nao foi possivel decodificar o JPEG\n");
        return;
    }
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "largura", r.largura);
    cJSON_AddNumberToObject(j, "altura", r.altura);
    cJSON_AddNumberToObject(j, "saida_dtype", r.saida_dtype);
    cJSON_AddNumberToObject(j, "saida_expoente", r.saida_expoente);
    cJSON_AddNumberToObject(j, "tempo_ms", r.tempo_ms);
    cJSON *rostos = cJSON_AddArrayToObject(j, "rostos");
    uint32_t crc = 0;
    for (const auto &f : r.rostos) {
        cJSON *rj = cJSON_CreateObject();
        int box[4] = {f.caixa.x1, f.caixa.y1, f.caixa.x2, f.caixa.y2};
        cJSON_AddItemToObject(rj, "box", cJSON_CreateIntArray(box, 4));
        cJSON_AddNumberToObject(rj, "score", f.caixa.score);
        std::string b64 = base64(f.emb.data(), f.emb.size());
        crc = esp_rom_crc32_le(crc, (const uint8_t *)b64.data(), b64.size());
        cJSON_AddStringToObject(rj, "emb", b64.c_str());
        cJSON_AddItemToArray(rostos, rj);
    }
    cJSON_AddNumberToObject(j, "crc", crc);
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    escrever(std::string("@EMB ") + txt + "\n");
    free(txt);
}

void tarefa(void *)
{
    auto *jpeg = (uint8_t *)heap_caps_malloc(MAX_JPEG, MALLOC_CAP_SPIRAM);
    uint32_t janela = 0;
    bool silenciado = false;
    while (true) {
        uint8_t c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) {
            continue;
        }
        // Sincroniza no "EMB?" ou "BEN?" com uma janela dos últimos 4 bytes: lixo antes do comando é descartado.
        janela = (janela << 8) | c;
        bool bancada = janela == ('B' << 24 | 'E' << 16 | 'N' << 8 | '?');
        if (janela != ('E' << 24 | 'M' << 16 | 'B' << 8 | '?') && !bancada) {
            continue;
        }
        janela = 0;
        if (bancada) {
            uint8_t op = 0;
            uint32_t n = 0;
            if (!ler(&op, 1, pdMS_TO_TICKS(2000)) || !ler((uint8_t *)&n, 4, pdMS_TO_TICKS(2000))) {
                continue;
            }
            if (!silenciado) {
                esp_log_level_set("*", ESP_LOG_NONE);
                silenciado = true;
            }
            auto *p = (uint8_t *)heap_caps_malloc(n ? n : 1, MALLOC_CAP_SPIRAM);
            if (!p || !ler(p, n, pdMS_TO_TICKS(20000))) {
                heap_caps_free(p);
                escrever("@ERR bancada: falha ao receber o payload\n");
                continue;
            }
            std::string r = bancada_comando((char)op, p, n);
            heap_caps_free(p);
            escrever("@BEN " + r + "\n");
            continue;
        }
        uint32_t len = 0;
        if (!ler((uint8_t *)&len, sizeof(len), pdMS_TO_TICKS(2000))) {
            continue;
        }
        if (!silenciado) {
            esp_log_level_set("*", ESP_LOG_NONE);
            silenciado = true;
        }
        if (len == 0 || len > MAX_JPEG || !jpeg) {
            escrever("@ERR tamanho invalido\n");
            continue;
        }
        if (!ler(jpeg, len, pdMS_TO_TICKS(5000))) {
            escrever("@ERR timeout recebendo o JPEG\n");
            continue;
        }
        responder(jpeg, len);
    }
}

} // namespace

esp_err_t coleta_serial_start()
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.rx_buffer_size = 8192;
    cfg.tx_buffer_size = 8192;
    esp_err_t ret = usb_serial_jtag_driver_install(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "falha ao instalar o driver USB-Serial/JTAG: %s", esp_err_to_name(ret));
        return ret;
    }
    // pilha na PSRAM: a tarefa só lê a USB e roda inferência (nunca grava na flash), e a RAM interna fica para a rede
    xTaskCreatePinnedToCoreWithCaps(tarefa, "coleta_serial", 8192, nullptr, 4, nullptr, tskNO_AFFINITY, MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "coleta de embeddings pela USB nativa pronta");
    return ESP_OK;
}
