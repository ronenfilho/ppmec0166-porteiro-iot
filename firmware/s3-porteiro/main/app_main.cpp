// Marco 2 — benchmark na placa: reconhecimento facial + contagem de pessoas com os dois modelos carregados.
// Mede latência por etapa (N repetições: mín/mediana/p95/máx) e memória livre (interna e PSRAM).
// Ainda sem rede: as imagens são JPEGs embutidos no firmware (pasta faces/).

#include "dl_image_jpeg.hpp"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"
#include "pedestrian_detect.hpp"
#include "spiflash_fatfs.hpp"
#include <algorithm>
#include <filesystem>
#include <vector>
#if CONFIG_DB_FATFS_SDCARD || CONFIG_HUMAN_FACE_DETECT_MODEL_IN_SDCARD || CONFIG_HUMAN_FACE_FEAT_MODEL_IN_SDCARD
#include "bsp/esp-bsp.h"
#endif

#define EMBED_JPG(name)                                                                                                \
    extern const uint8_t name##_jpg_start[] asm("_binary_" #name "_jpg_start");                                        \
    extern const uint8_t name##_jpg_end[] asm("_binary_" #name "_jpg_end");
EMBED_JPG(bill1)
EMBED_JPG(bill2)
EMBED_JPG(musk1)
EMBED_JPG(musk2)
EMBED_JPG(pedestrian)

static const char *TAG = "s3_porteiro";
static constexpr int N_REP = 10;

static dl::image::jpeg_img_t jpeg(const uint8_t *start, const uint8_t *end)
{
    return {.data = (void *)start, .data_len = (size_t)(end - start)};
}

static void log_memory(const char *when)
{
    ESP_LOGI(TAG,
             "[memoria] %-26s interna livre=%4u KB (min %4u KB) | PSRAM livre=%5u KB (min %5u KB, maior bloco %5u KB)",
             when,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024));
}

// Executa fn() N_REP vezes e loga mín/mediana/p95/máx em ms. A 1ª execução (carga preguiçosa do modelo)
// é medida e logada à parte para não contaminar as estatísticas.
template <typename F> static void bench(const char *label, F fn)
{
    int64_t t0 = esp_timer_get_time();
    fn();
    float first = (esp_timer_get_time() - t0) / 1000.0f;

    std::vector<float> t(N_REP);
    for (int i = 0; i < N_REP; i++) {
        vTaskDelay(1); // cede a CPU fora da janela medida (evita o task watchdog do IDLE)
        t0 = esp_timer_get_time();
        fn();
        t[i] = (esp_timer_get_time() - t0) / 1000.0f;
    }
    std::sort(t.begin(), t.end());
    int p95 = std::min(N_REP - 1, (int)(0.95f * N_REP + 0.5f) - 1);
    ESP_LOGI(TAG,
             "[tempo] %-30s 1a=%7.1f | min=%7.1f med=%7.1f p95=%7.1f max=%7.1f ms (n=%d)",
             label, first, t[0], t[N_REP / 2], t[p95], t[N_REP - 1], N_REP);
}

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "PSRAM inicializada: %s, tamanho: %u KB | XIP_FROM_PSRAM: %s",
             esp_psram_is_initialized() ? "sim" : "NAO", (unsigned)(esp_psram_get_size() / 1024),
#if CONFIG_SPIRAM_XIP_FROM_PSRAM
             "ligado"
#else
             "desligado"
#endif
    );
    log_memory("boot");

#if CONFIG_DB_FATFS_FLASH
    ESP_ERROR_CHECK(fatfs_flash_mount());
    auto db_path = std::filesystem::path(CONFIG_SPIFLASH_MOUNT_POINT) / "face.db";
#elif CONFIG_DB_SPIFFS
    ESP_ERROR_CHECK(bsp_spiffs_mount());
    auto db_path = std::filesystem::path(CONFIG_BSP_SPIFFS_MOUNT_POINT) / "face.db";
#else
    ESP_ERROR_CHECK(bsp_sdcard_mount());
    auto db_path = std::filesystem::path(CONFIG_BSP_SD_MOUNT_POINT) / "face.db";
#endif

    // --- Decodificação JPEG (300x300 dos rostos e 640x480 da cena de rua) ---
    auto pix = dl::image::DL_IMAGE_PIX_TYPE_RGB888;
    dl::image::img_t tmp;
    bench("decode 300x300 (musk2)", [&] {
        tmp = dl::image::sw_decode_jpeg(jpeg(musk2_jpg_start, musk2_jpg_end), pix);
        heap_caps_free(tmp.data);
    });
    bench("decode 640x480 (pedestrian)", [&] {
        tmp = dl::image::sw_decode_jpeg(jpeg(pedestrian_jpg_start, pedestrian_jpg_end), pix);
        heap_caps_free(tmp.data);
    });
    auto bill1 = dl::image::sw_decode_jpeg(jpeg(bill1_jpg_start, bill1_jpg_end), pix);
    auto bill2 = dl::image::sw_decode_jpeg(jpeg(bill2_jpg_start, bill2_jpg_end), pix);
    auto musk1 = dl::image::sw_decode_jpeg(jpeg(musk1_jpg_start, musk1_jpg_end), pix);
    auto musk2 = dl::image::sw_decode_jpeg(jpeg(musk2_jpg_start, musk2_jpg_end), pix);
    auto street = dl::image::sw_decode_jpeg(jpeg(pedestrian_jpg_start, pedestrian_jpg_end), pix);
    log_memory("imagens decodificadas");

    // --- Modelos: os dois instanciados ao mesmo tempo (cenário real do porteiro) ---
    auto *face_detect = new HumanFaceDetect();
    auto *recognizer = new HumanFaceRecognizer(db_path.string());
    auto *ped_detect = new PedestrianDetect();

    // --- Reconhecimento facial ---
    recognizer->clear_all_feats();
    recognizer->enroll(bill1, face_detect->run(bill1));
    recognizer->enroll(bill2, face_detect->run(bill2));
    recognizer->enroll(musk1, face_detect->run(musk1));
    // No porteiro real só existe uma imagem por vez: libera as de cadastro assim que viram embeddings.
    for (auto *im : {&bill1, &bill2, &musk1}) {
        heap_caps_free(im->data);
    }
    log_memory("rosto: 3 cadastrados");

    bench("rosto: detectar (musk2)", [&] { face_detect->run(musk2); });
    auto det_musk2 = face_detect->run(musk2);
    bench("rosto: reconhecer (musk2)", [&] { recognizer->recognize(musk2, det_musk2); });
    for (const auto &r : recognizer->recognize(musk2, det_musk2)) {
        ESP_LOGI(TAG, "[resultado] rosto musk2 -> id: %d, sim: %f (esperado id 3 = musk1)", r.id, r.similarity);
    }

    // --- Contagem de pessoas ---
    bench("pessoas: detectar (640x480)", [&] { ped_detect->run(street); });
    log_memory("dois modelos carregados");
    auto &peds = ped_detect->run(street);
    ESP_LOGI(TAG, "[resultado] pessoas detectadas na cena: %d", (int)peds.size());
    for (const auto &p : peds) {
        ESP_LOGI(TAG, "[resultado]   pessoa score=%.3f box=[%d,%d,%d,%d]", p.score, p.box[0], p.box[1], p.box[2],
                 p.box[3]);
    }

    ESP_LOGI(TAG, "[resultado] rostos detectados na cena de rua: %d", (int)face_detect->run(street).size());

    // --- Consulta combinada sobre uma foto 640x480 (o que o porteiro fará por requisição) ---
    // Estado real do porteiro: só os modelos e a base residentes; a imagem existe apenas durante a requisição.
    for (auto *im : {&musk2, &street}) {
        heap_caps_free(im->data);
    }
    log_memory("ocioso (modelos + base)");
    bench("combinado 640x480 (dec+pes+rosto)", [&] {
        auto img = dl::image::sw_decode_jpeg(jpeg(pedestrian_jpg_start, pedestrian_jpg_end), pix);
        ped_detect->run(img);
        auto &faces = face_detect->run(img);
        if (!faces.empty()) {
            recognizer->recognize(img, faces);
        }
        heap_caps_free(img.data);
    });
    log_memory("fim");

    recognizer->clear_all_feats();
    delete ped_detect;
    delete recognizer;
    delete face_detect;
#if CONFIG_DB_FATFS_FLASH
    ESP_ERROR_CHECK(fatfs_flash_unmount());
#elif CONFIG_DB_SPIFFS
    ESP_ERROR_CHECK(bsp_spiffs_unmount());
#else
    ESP_ERROR_CHECK(bsp_sdcard_unmount());
#endif
    ESP_LOGI(TAG, "benchmark concluido");
}
