#include "dl_image_jpeg.hpp"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"
#include "spiflash_fatfs.hpp"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include <filesystem>
#if CONFIG_DB_FATFS_SDCARD || CONFIG_HUMAN_FACE_DETECT_MODEL_IN_SDCARD || CONFIG_HUMAN_FACE_FEAT_MODEL_IN_SDCARD
#include "bsp/esp-bsp.h"
#endif

extern const uint8_t bill1_jpg_start[] asm("_binary_bill1_jpg_start");
extern const uint8_t bill1_jpg_end[] asm("_binary_bill1_jpg_end");
extern const uint8_t bill2_jpg_start[] asm("_binary_bill2_jpg_start");
extern const uint8_t bill2_jpg_end[] asm("_binary_bill2_jpg_end");
extern const uint8_t musk1_jpg_start[] asm("_binary_musk1_jpg_start");
extern const uint8_t musk1_jpg_end[] asm("_binary_musk1_jpg_end");
extern const uint8_t musk2_jpg_start[] asm("_binary_musk2_jpg_start");
extern const uint8_t musk2_jpg_end[] asm("_binary_musk2_jpg_end");
const char *TAG = "s3_porteiro";

// Mede o tempo (ms) de uma expressão e loga com um rótulo — base para as métricas de latência por etapa.
#define TIMED(label, expr)                                                                         \
    ({                                                                                             \
        int64_t _t0 = esp_timer_get_time();                                                        \
        auto _r = (expr);                                                                          \
        ESP_LOGI(TAG, "[tempo] %-24s %8.1f ms", label, (esp_timer_get_time() - _t0) / 1000.0);    \
        _r;                                                                                        \
    })

static void log_memory(const char *when)
{
    ESP_LOGI(TAG,
             "[memoria] %-18s interna livre=%6u KB (min %6u KB) | PSRAM livre=%6u KB (min %6u KB)",
             when,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

extern "C" void app_main(void)
{
    // Gate 05/out: a PSRAM octal de 8 MB precisa aparecer aqui (e no log de boot: "Found 8MB PSRAM device").
    ESP_LOGI(TAG, "PSRAM inicializada: %s, tamanho: %u KB",
             esp_psram_is_initialized() ? "sim" : "NAO",
             (unsigned)(esp_psram_get_size() / 1024));
    log_memory("boot");

#if CONFIG_DB_FATFS_FLASH
    ESP_ERROR_CHECK(fatfs_flash_mount());
#endif
#if CONFIG_DB_SPIFFS
    ESP_ERROR_CHECK(bsp_spiffs_mount());
#endif
#if CONFIG_DB_FATFS_SDCARD || CONFIG_HUMAN_FACE_DETECT_MODEL_IN_SDCARD || CONFIG_HUMAN_FACE_FEAT_MODEL_IN_SDCARD
    ESP_ERROR_CHECK(bsp_sdcard_mount());
#endif

    dl::image::jpeg_img_t bill1_jpeg = {.data = (void *)bill1_jpg_start,
                                        .data_len = (size_t)(bill1_jpg_end - bill1_jpg_start)};
    auto bill1 = TIMED("decode bill1.jpg", dl::image::sw_decode_jpeg(bill1_jpeg, dl::image::DL_IMAGE_PIX_TYPE_RGB888));

    dl::image::jpeg_img_t bill2_jpeg = {.data = (void *)bill2_jpg_start,
                                        .data_len = (size_t)(bill2_jpg_end - bill2_jpg_start)};
    auto bill2 = TIMED("decode bill2.jpg", dl::image::sw_decode_jpeg(bill2_jpeg, dl::image::DL_IMAGE_PIX_TYPE_RGB888));

    dl::image::jpeg_img_t musk1_jpeg = {.data = (void *)musk1_jpg_start,
                                        .data_len = (size_t)(musk1_jpg_end - musk1_jpg_start)};
    auto musk1 = TIMED("decode musk1.jpg", dl::image::sw_decode_jpeg(musk1_jpeg, dl::image::DL_IMAGE_PIX_TYPE_RGB888));

    dl::image::jpeg_img_t musk2_jpeg = {.data = (void *)musk2_jpg_start,
                                        .data_len = (size_t)(musk2_jpg_end - musk2_jpg_start)};
    auto musk2 = TIMED("decode musk2.jpg", dl::image::sw_decode_jpeg(musk2_jpeg, dl::image::DL_IMAGE_PIX_TYPE_RGB888));

    HumanFaceDetect *human_face_detect = TIMED("carregar detector", new HumanFaceDetect());

#if CONFIG_DB_FATFS_FLASH
    auto db_path = std::filesystem::path(CONFIG_SPIFLASH_MOUNT_POINT) / "face.db";
#elif CONFIG_DB_SPIFFS
    auto db_path = std::filesystem::path(CONFIG_BSP_SPIFFS_MOUNT_POINT) / "face.db";
#else
    auto db_path = std::filesystem::path(CONFIG_BSP_SD_MOUNT_POINT) / "face.db";
#endif
    auto human_face_recognizer = TIMED("carregar reconhecedor", new HumanFaceRecognizer(db_path.string()));
    log_memory("modelos carregados");

    TIMED("cadastrar bill1", human_face_recognizer->enroll(bill1, TIMED("detectar bill1", human_face_detect->run(bill1))));
    TIMED("cadastrar bill2", human_face_recognizer->enroll(bill2, TIMED("detectar bill2", human_face_detect->run(bill2))));
    TIMED("cadastrar musk1", human_face_recognizer->enroll(musk1, TIMED("detectar musk1", human_face_detect->run(musk1))));

    auto det_musk2 = TIMED("detectar musk2", human_face_detect->run(musk2));
    auto res = TIMED("reconhecer musk2", human_face_recognizer->recognize(musk2, det_musk2));
    log_memory("apos inferencia");
    for (const auto &k : res) {
        ESP_LOGI(TAG, "id: %d, sim: %f", k.id, k.similarity);
    }

    human_face_recognizer->clear_all_feats();

    delete human_face_detect;
    delete human_face_recognizer;

    heap_caps_free(bill1.data);
    heap_caps_free(bill2.data);
    heap_caps_free(musk1.data);
    heap_caps_free(musk2.data);

#if CONFIG_DB_FATFS_FLASH
    ESP_ERROR_CHECK(fatfs_flash_unmount());
#endif
#if CONFIG_DB_SPIFFS
    ESP_ERROR_CHECK(bsp_spiffs_unmount());
#endif
#if CONFIG_DB_FATFS_SDCARD || CONFIG_HUMAN_FACE_DETECT_MODEL_IN_SDCARD || CONFIG_HUMAN_FACE_FEAT_MODEL_IN_SDCARD
    ESP_ERROR_CHECK(bsp_sdcard_unmount());
#endif
}
