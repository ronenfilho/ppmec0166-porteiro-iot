// Porteiro IoT — nó ESP32-S3 N16R8.
// Sobe Wi-Fi + servidor HTTP; o celular envia a foto pela página servida aqui, e o S3 conta pessoas e
// reconhece rostos localmente (ESP-DL). Ver docs/arquitetura.md.

#include "benchmark.hpp"
#include "connect.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_psram.h"
#include "nvs_flash.h"
#include "porteiro.hpp"
#include "secrets.h"
#include "web_server.hpp"

static const char *TAG = "s3_porteiro";

static void init_nvs()
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "PSRAM: %u KB", (unsigned)(esp_psram_get_size() / 1024));
    init_nvs();
    ESP_ERROR_CHECK(porteiro::init());

#if CONFIG_PORTEIRO_RUN_BENCHMARK
    run_benchmark();
#endif

    wifi_init();
    const char *ifkey = "WIFI_STA_DEF";
    if (wifi_connect_sta(WIFI_SSID, WIFI_PASSWORD, 20000) != ESP_OK) {
        // Sem a rede configurada (ex: fora do laboratório): sobe um ponto de acesso próprio em vez de reiniciar.
        ESP_LOGW(TAG, "rede '%s' indisponivel: subindo AP '%s'", WIFI_SSID, AP_SSID);
        wifi_disconnect();
        wifi_connect_ap(AP_SSID, AP_PASSWORD);
        ifkey = "WIFI_AP_DEF";
    }
    ESP_ERROR_CHECK(web_server_start());

    esp_netif_ip_info_t ip;
    esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey(ifkey), &ip);
    ESP_LOGI(TAG, "pronto: abra http://" IPSTR "/ no celular", IP2STR(&ip.ip));
}
