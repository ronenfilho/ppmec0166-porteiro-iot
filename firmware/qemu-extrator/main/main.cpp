// Extrator de embeddings para o QEMU: lê um lote de JPEGs da partição "fotos" e, para cada foto, roda o mesmo
// caminho do canal EMB? do porteiro (porteiro::extrair): sw_decode_jpeg RGB888 -> HumanFaceDetect (MSR+MNP)
// -> HumanFaceFeat (MobileFaceNet int8). Imprime uma linha "@EMB <json>" por foto na UART0, com caixa, os 5
// pontos e o embedding em base64 (float32 little-endian, igual ao do porteiro), e "@FIM" ao terminar.

#include "dl_image_jpeg.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"
#include "mbedtls/base64.h"
#include <cstdio>
#include <cstring>
#include <string>

static std::string base64(const void *p, size_t n)
{
    size_t olen = 0;
    std::string out(4 * ((n + 2) / 3) + 1, '\0');
    mbedtls_base64_encode((unsigned char *)out.data(), out.size(), &olen, (const unsigned char *)p, n);
    out.resize(olen);
    return out;
}

extern "C" void app_main(void)
{
    const esp_partition_t *part =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "fotos");
    // leitura direta (sem mmap): no QEMU a PSRAM emulada ocupa o espaço virtual que o mmap de 8 MB precisaria
    uint8_t cab[8];
    esp_err_t rc = part ? esp_partition_read(part, 0, cab, 8) : ESP_ERR_NOT_FOUND;
    if (rc != ESP_OK || memcmp(cab, "FOTO", 4) != 0) {
        printf("@ERR particao fotos ausente ou invalida (rc=%d, endereco=0x%lx, bytes=%02x%02x%02x%02x)\n", rc,
               part ? (unsigned long)part->address : 0ul, cab[0], cab[1], cab[2], cab[3]);
        return;
    }
    uint32_t n;
    memcpy(&n, cab + 4, 4);
    auto *detect = new HumanFaceDetect();
    auto *feat = new HumanFaceFeat();
    esp_log_level_set("*", ESP_LOG_WARN);
    size_t pos = 8;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len;
        esp_partition_read(part, pos, &len, 4);
        // o JPEG fica na PSRAM, como no porteiro (lá ele chega pelo HTTP ou pela USB)
        auto *buf = (uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
        esp_partition_read(part, pos + 4, buf, len);
        pos += 4 + ((len + 3) & ~3u);
        int64_t t0 = esp_timer_get_time();
        dl::image::jpeg_img_t src = {.data = (void *)buf, .data_len = len};
        auto img = dl::image::sw_decode_jpeg(src, dl::image::DL_IMAGE_PIX_TYPE_RGB888);
        heap_caps_free(buf);
        if (!img.data) {
            printf("@EMB {\"i\":%lu,\"erro\":\"jpeg\"}\n", (unsigned long)i);
            continue;
        }
        std::string js = "{\"i\":" + std::to_string(i) + ",\"largura\":" + std::to_string(img.width) +
            ",\"altura\":" + std::to_string(img.height) + ",\"rostos\":[";
        auto &rostos = detect->run(img);
        bool primeiro = true;
        for (const auto &r : rostos) {
            auto *f = feat->run(img, r.keypoint);
            auto *saida = feat->get_raw_model()->get_output();
            char cab[160];
            snprintf(cab, sizeof(cab), "%s{\"box\":[%d,%d,%d,%d],\"score\":%.6f,\"kp\":[", primeiro ? "" : ",",
                     r.box[0], r.box[1], r.box[2], r.box[3], r.score);
            js += cab;
            for (int k = 0; k < (int)r.keypoint.size(); k++) {
                js += std::to_string(r.keypoint[k]) + (k + 1 < (int)r.keypoint.size() ? "," : "");
            }
            js += "],\"emb\":\"" + base64(f->data, f->get_size() * sizeof(float)) + "\",\"int8\":\"" +
                base64(saida->data, saida->get_size()) + "\"}";
            primeiro = false;
        }
        heap_caps_free(img.data);
        js += "],\"tempo_ms\":" + std::to_string((esp_timer_get_time() - t0) / 1000) + "}";
        printf("@EMB %s\n", js.c_str());
    }
    printf("@FIM %lu\n", (unsigned long)n);
    fflush(stdout);
}
