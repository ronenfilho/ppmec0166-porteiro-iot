/* Nó da barreira do porteiro IoT (ESP32-C3 SuperMini): laser KY-008 apontado para o LDR KY-018 no batente.

   A cada 100 ms mede a tensão no LDR com o laser ligado e, 20 ms depois, desligado. O contraste (desligado − ligado)
   não depende da luz ambiente, e desligar o laser a cada leitura confirma que o LDR responde. Contraste abaixo do
   BARREIRA_LIMIAR_CORTE_MV em 2 leituras seguidas = feixe cortado; acima de BARREIRA_LIMIAR_MV em 2 leituras = livre
   (histerese: entre os dois o estado não muda); cada leitura é a média de um período da rede (17 ms); cortado por mais
   de BARREIRA_FALHA_S = falha (laser desalinhado, apagado ou obstruído). Cada mudança vai na hora por LoRa (ENLACE_BARREIRA, cifrado, sem
   ACK, repetido uma vez contra colisão), e o estado também vai a cada BARREIRA_INTERVALO_S. A porta e o porteiro
   recebem o mesmo quadro: a porta decide localmente (tranca depois da passagem), o porteiro publica no MQTT. */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "enlace.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "secrets.h"
#include "sx1276.h"

static const char *TAG = "barreira";

#define PERIODO_MS 100
#define ESTABILIZAR_MS 20 /* o LDR leva alguns ms para responder à troca do laser */
#define SEGUIDAS 2        /* leituras iguais para mudar de estado */

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;

static uint8_t s_estado = ENLACE_FEIXE_LIVRE;
static uint16_t s_luz_mv, s_contraste_mv, s_cortes, s_ultimo_ms;
static int64_t s_corte_desde_us;
static bool s_reenviar;
static int64_t s_reenviar_us;

/* Média de AMOSTRAS leituras espaçadas de 1 ms: ~17 ms, um período inteiro da rede de 60 Hz (duas oscilações das
   lâmpadas a 120 Hz). Com leituras coladas (menos de 1 ms no total) cada estado pegava uma fase da luz e o ruído da
   iluminação entrava no contraste. */
#define AMOSTRAS 17
#define ESPACO_US 1000

static int ler_mv(void)
{
    int soma = 0;
    for (int i = 0; i < AMOSTRAS; i++) {
        int bruto = 0, mv = 0;
        adc_oneshot_read(s_adc, CONFIG_BARREIRA_LDR_CANAL, &bruto);
        adc_cali_raw_to_voltage(s_cali, bruto, &mv);
        soma += mv;
        esp_rom_delay_us(ESPACO_US);
    }
    return soma / AMOSTRAS;
}

static uint16_t u16(int v)
{
    return v < 0 ? 0 : (v > 65535 ? 65535 : (uint16_t)v);
}

static void enviar(void)
{
    enlace_barreira_t b = {
        .estado = s_estado,
        .luz_mv = s_luz_mv,
        .contraste_mv = s_contraste_mv,
        .cortes = s_cortes,
        .ultimo_ms = s_ultimo_ms,
        .uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
    };
    uint8_t q[ENLACE_MAX_QUADRO];
    uint32_t contador = 0;
    size_t n = enlace_montar(ENLACE_BARREIRA, &b, sizeof(b), q, &contador);
    float airtime = 0;
    if (!n || sx1276_enviar(q, n, 1000, &airtime) != ESP_OK) {
        ESP_LOGE(TAG, "falha ao enviar BARREIRA");
        return;
    }
    ESP_LOGI(TAG, "BARREIRA #%lu: %s, luz %u mV, contraste %u mV, cortes %u, ultimo corte %u ms (%.0f ms no ar)",
             (unsigned long)contador,
             s_estado == ENLACE_FEIXE_LIVRE ? "livre" : s_estado == ENLACE_FEIXE_CORTADO ? "cortado" : "falha",
             b.luz_mv, b.contraste_mv, b.cortes, b.ultimo_ms, airtime);
}

/* Mudança de estado: envia já e agenda uma repetição (sem ACK, um quadro perdido numa colisão faria a porta não ver
   a passagem). A repetição leva o estado atual, então é inofensiva para quem já recebeu o primeiro. */
static void mudou(int64_t agora)
{
    enviar();
    s_reenviar = true;
    s_reenviar_us = agora + (150 + (int)(esp_random() % 250)) * 1000LL;
}

static void avaliar(int64_t agora, int com, int sem)
{
    static int seguidas;
    int contraste = sem - com;
    s_luz_mv = u16(com);
    s_contraste_mv = u16(contraste);
    bool livre_antes = s_estado == ENLACE_FEIXE_LIVRE;
    /* Histerese: livre só corta abaixo de LIMIAR_CORTE_MV; cortado (ou em falha) só volta a livre acima de
       LIMIAR_MV. Entre os dois o estado não muda, então o ruído perto de um limiar único não gera cortes falsos. */
    bool livre_agora = contraste >= (livre_antes ? CONFIG_BARREIRA_LIMIAR_CORTE_MV : CONFIG_BARREIRA_LIMIAR_MV);

    if (!livre_antes && s_estado == ENLACE_FEIXE_CORTADO && !livre_agora &&
        agora - s_corte_desde_us > CONFIG_BARREIRA_FALHA_S * 1000000LL) {
        s_estado = ENLACE_FEIXE_FALHA;
        ESP_LOGW(TAG, "feixe cortado ha mais de %d s: falha (laser desalinhado, apagado ou obstruido)",
                 CONFIG_BARREIRA_FALHA_S);
        mudou(agora);
        return;
    }
    seguidas = (livre_agora != livre_antes) ? seguidas + 1 : 0;
    if (seguidas < SEGUIDAS) {
        return;
    }
    seguidas = 0;
    if (livre_agora) {
        int64_t dur_ms = (agora - s_corte_desde_us) / 1000;
        s_ultimo_ms = u16((int)(dur_ms > 65535 ? 65535 : dur_ms));
        ESP_LOGI(TAG, "feixe livre de novo (%s %u ms)", s_estado == ENLACE_FEIXE_FALHA ? "falha por" : "corte de",
                 s_ultimo_ms);
        s_estado = ENLACE_FEIXE_LIVRE;
    } else {
        s_estado = ENLACE_FEIXE_CORTADO;
        s_cortes++;
        s_corte_desde_us = agora;
        ESP_LOGI(TAG, "feixe cortado #%u (contraste %d mV)", s_cortes, contraste);
    }
    mudou(agora);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    gpio_reset_pin(CONFIG_BARREIRA_PIN_LASER);
    gpio_set_direction(CONFIG_BARREIRA_PIN_LASER, GPIO_MODE_OUTPUT);
    gpio_set_level(CONFIG_BARREIRA_PIN_LASER, 1);
    adc_oneshot_unit_init_cfg_t u = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&u, &s_adc));
    adc_oneshot_chan_cfg_t c = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, CONFIG_BARREIRA_LDR_CANAL, &c));
    adc_cali_curve_fitting_config_t k = {.unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12,
                                         .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_cali_create_scheme_curve_fitting(&k, &s_cali));

    sx1276_reset(CONFIG_LORA_PIN_RST);
    uint8_t versao = 0;
    if (sx1276_spi_init(CONFIG_LORA_PIN_SCK, CONFIG_LORA_PIN_MISO, CONFIG_LORA_PIN_MOSI, CONFIG_LORA_PIN_CS,
                        &versao) != ESP_OK) {
        ESP_LOGE(TAG, "radio nao respondeu (versao=0x%02x, esperado 0x12)", versao);
        return;
    }
    sx1276_config_t cfg = {.freq_khz = CONFIG_LORA_FREQ_KHZ, .sf = 7, .tx_power = 14};
    ESP_ERROR_CHECK(sx1276_configurar(&cfg));
    uint8_t chave[16];
    if (!enlace_chave_hex(LORA_CHAVE, chave) || enlace_iniciar(chave, ENLACE_ORIGEM_BARREIRA) != ESP_OK) {
        ESP_LOGE(TAG, "LORA_CHAVE invalida no secrets.h (32 digitos hexadecimais)");
        return;
    }
    ESP_LOGI(TAG, "no da barreira pronto: SX1276 0x%02x, laser GPIO%d, LDR no ADC1 canal %d, cortado < %d mV, livre >= %d mV", versao,
             CONFIG_BARREIRA_PIN_LASER, CONFIG_BARREIRA_LDR_CANAL, CONFIG_BARREIRA_LIMIAR_CORTE_MV, CONFIG_BARREIRA_LIMIAR_MV);

    int64_t proximo_envio = esp_timer_get_time() + 2000000; /* primeiro estado depois de algumas leituras */
    int64_t proximo_log = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(ESTABILIZAR_MS)); /* laser ligado há pelo menos 20 ms */
        int com = ler_mv();
        gpio_set_level(CONFIG_BARREIRA_PIN_LASER, 0);
        vTaskDelay(pdMS_TO_TICKS(ESTABILIZAR_MS));
        int sem = ler_mv();
        gpio_set_level(CONFIG_BARREIRA_PIN_LASER, 1);
        int64_t agora = esp_timer_get_time();
        avaliar(agora, com, sem);

        if (s_reenviar && agora >= s_reenviar_us) {
            s_reenviar = false;
            enviar();
        }
        if (agora >= proximo_envio) {
            enviar();
            proximo_envio = agora + CONFIG_BARREIRA_INTERVALO_S * 1000000LL;
        }
        if (agora >= proximo_log) {
            ESP_LOGI(TAG, "luz %d mV com laser, %d mV sem, contraste %d mV", com, sem, sem - com);
            proximo_log = agora + 5000000;
        }
        vTaskDelay(pdMS_TO_TICKS(PERIODO_MS - 2 * ESTABILIZAR_MS - 2 * AMOSTRAS * ESPACO_US / 1000));
    }
}
