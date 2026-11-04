// Porteiro IoT — nó ESP32-S3 N16R8.
// Sobe Wi-Fi + servidor HTTP; o celular envia a foto pela página servida aqui, e o S3 conta pessoas e
// reconhece rostos localmente (ESP-DL). Ver docs/arquitetura.md.

#include "benchmark.hpp"
#include "coleta_serial.hpp"
#include "connect.h"
#include "contexto.hpp"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_psram.h"
#include "mdns.h"
#include "nvs_flash.h"
#include "porteiro.hpp"
#include "secrets.h"
#include "sinc_mqtt.hpp"
#include "lora_porta.hpp"
#include "web_server.hpp"

static const char *TAG = "s3_porteiro";
#define MDNS_NOME "porteiro"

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
    coleta_serial_start(); // antes do Wi-Fi: a coleta pela USB não depende de rede
    lora_start();          // enlace com o nó da porta; não depende de rede nem do servidor
    contexto_start();      // política e feriados guardados, modo da sala; funciona offline (falha segura)

#if CONFIG_PORTEIRO_RUN_BENCHMARK
    run_benchmark();
#endif

    wifi_init();
    bool sta_ok = wifi_connect_sta(WIFI_SSID, WIFI_PASSWORD, 20000) == ESP_OK;
    if (sta_ok) {
        // Rede configurada disponível: mantém também o AP próprio, para acesso direto sem roteador (demo).
        wifi_add_ap(AP_SSID, AP_PASSWORD);
    } else {
        // Sem a rede configurada (ex: fora do laboratório): só o AP próprio, em vez de reiniciar.
        ESP_LOGW(TAG, "rede '%s' indisponivel: somente AP '%s'", WIFI_SSID, AP_SSID);
        wifi_disconnect();
        wifi_connect_ap(AP_SSID, AP_PASSWORD);
    }
    ESP_ERROR_CHECK(web_server_start());
    if (sta_ok) {
        contexto_rede_ok(); // SNTP e consulta de feriados (API web)
        sinc_start(); // servidor central (cadastros e eventos por MQTT); só faz sentido com a rede que alcança o broker
    }

    // Nome fixo na rede local (mDNS): http://porteiro.local, nas duas redes.
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(MDNS_NOME);
        mdns_instance_name_set("Porteiro IoT");
        mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
    }

    esp_netif_ip_info_t ip;
    if (sta_ok) {
        esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip);
        ESP_LOGI(TAG, "pronto: http://" MDNS_NOME ".local ou http://" IPSTR " (rede '%s')", IP2STR(&ip.ip), WIFI_SSID);
    }
    esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ip);
    ESP_LOGI(TAG, "pronto: http://" IPSTR " na rede propria '%s'", IP2STR(&ip.ip), AP_SSID);
}
