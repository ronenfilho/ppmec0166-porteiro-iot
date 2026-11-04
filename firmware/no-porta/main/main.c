/* Nó da porta do porteiro IoT (etapa 4 do backlog da entrega).

   Recebe do porteiro (ESP32-S3) o comando ABRIR pelo rádio LoRa, aciona o atuador por PORTA_TEMPO_ABERTA_MS e confirma
   com um ACK. Manda STATUS periódico, que o porteiro repassa ao servidor (porteiro/porta/status). Os quadros são
   autenticados com AES-128-GCM e só um contador novo aciona a porta (componentes/porteiro_lora/enlace.h): um ABRIR
   gravado e retransmitido depois é recusado, inclusive após reiniciar esta placa. */

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "enlace.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "rc522.h"
#include "secrets.h"
#include "sx1276.h"

static const char *TAG = "PORTA";

static bool s_aberta;
static int64_t s_fecha_us;
static int64_t s_buzzer_ate_us;
static uint16_t s_aberturas;
static int8_t s_rssi_porteiro;
static bool s_rfid_ok;
static int64_t s_azul_ate_us;
static int64_t s_vermelho_ate_us;
static int s_bipes_negar;      /* bipes que faltam do sinal de tag recusada */
static int64_t s_proximo_bipe_us;

static void saida(int pino, int nivel)
{
    if (pino >= 0) {
        gpio_set_level(pino, nivel);
    }
}

/* Servo SG90: PWM de 50 Hz pelo LEDC, pulso de 0,5 ms (0°) a 2,4 ms (180°). Depois de chegar ao ângulo, o pulso é
   cortado: o servo fica parado (a trava não tem carga) e não puxa corrente da USB à toa, o que poderia reiniciar a placa. */
#define SERVO_RES LEDC_TIMER_14_BIT
#define SERVO_PERIODO_US 20000
static int64_t s_servo_solta_us;

static void servo(int graus)
{
    if (CONFIG_PORTA_PIN_SERVO < 0) {
        return;
    }
    uint32_t us = 500 + (uint32_t)graus * 1900 / 180;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, us * (1 << 14) / SERVO_PERIODO_US);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    s_servo_solta_us = esp_timer_get_time() + 600 * 1000LL;
}

static void configurar_servo(void)
{
    if (CONFIG_PORTA_PIN_SERVO < 0) {
        return;
    }
    ledc_timer_config_t t = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = SERVO_RES,
                             .timer_num = LEDC_TIMER_0, .freq_hz = 50, .clk_cfg = LEDC_AUTO_CLK};
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {.gpio_num = CONFIG_PORTA_PIN_SERVO, .speed_mode = LEDC_LOW_SPEED_MODE,
                               .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = 0};
    ESP_ERROR_CHECK(ledc_channel_config(&c));
    servo(CONFIG_PORTA_SERVO_FECHADO_GRAUS); /* começa trancada */
}

static void configurar_saidas(void)
{
    const int pinos[] = {CONFIG_PORTA_PIN_LED_PLACA, CONFIG_PORTA_PIN_RELE, CONFIG_PORTA_PIN_LED_VERDE,
                         CONFIG_PORTA_PIN_LED_VERMELHO, CONFIG_PORTA_PIN_LED_AZUL, CONFIG_PORTA_PIN_BUZZER};
    for (size_t i = 0; i < sizeof(pinos) / sizeof(pinos[0]); i++) {
        if (pinos[i] >= 0) {
            gpio_reset_pin(pinos[i]);
            gpio_set_direction(pinos[i], GPIO_MODE_OUTPUT);
            gpio_set_level(pinos[i], 0);
        }
    }
    saida(CONFIG_PORTA_PIN_RELE, CONFIG_PORTA_RELE_ATIVO_ALTO ? 0 : 1);
}

static void porta(bool aberta)
{
    s_aberta = aberta;
    saida(CONFIG_PORTA_PIN_LED_PLACA, aberta);
    saida(CONFIG_PORTA_PIN_RELE, aberta == CONFIG_PORTA_RELE_ATIVO_ALTO);
    saida(CONFIG_PORTA_PIN_LED_VERDE, aberta);
    servo(aberta ? CONFIG_PORTA_SERVO_ABERTO_GRAUS : CONFIG_PORTA_SERVO_FECHADO_GRAUS);
    if (aberta) {
        s_aberturas++;
        s_fecha_us = esp_timer_get_time() + CONFIG_PORTA_TEMPO_ABERTA_MS * 1000LL;
        s_buzzer_ate_us = esp_timer_get_time() + 150 * 1000LL;
        saida(CONFIG_PORTA_PIN_BUZZER, 1);
    }
}

static void enviar(uint8_t tipo, const void *dados, size_t len)
{
    uint8_t q[ENLACE_MAX_QUADRO];
    size_t n = enlace_montar(tipo, dados, len, q, NULL);
    float airtime = 0;
    if (n && sx1276_enviar(q, n, 1000, &airtime) != ESP_OK) {
        ESP_LOGW(TAG, "falha ao transmitir (tipo %u)", tipo);
    }
    sx1276_receber();
}

static void enviar_status(void)
{
    enlace_status_t st = {
        .aberta = s_aberta,
        .rssi_dbm = s_rssi_porteiro,
        .aberturas = s_aberturas,
        .uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
    };
    enviar(ENLACE_STATUS, &st, sizeof(st));
}

static void ack(uint32_t contador, enlace_ack_t resultado)
{
    uint8_t d[5];
    memcpy(d, &contador, 4);
    d[4] = (uint8_t)resultado;
    enviar(ENLACE_ACK, d, sizeof(d));
}

/* Recência do ABRIR: o eco é o último contador desta porta que o porteiro recebeu. Só vale se estiver entre os
   ENLACE_JANELA_ECO quadros mais recentes que esta porta enviou (ver enlace.h). */
static bool eco_recente(const enlace_msg_t *m)
{
    if (m->len < 5) {
        return false;
    }
    uint32_t eco, proximo = enlace_proximo();
    memcpy(&eco, m->dados + 1, 4);
    return eco != 0 && eco < proximo && proximo - eco <= ENLACE_JANELA_ECO;
}

static void tratar(const uint8_t *buf, const sx1276_rx_info_t *info)
{
    enlace_msg_t m;
    if (!enlace_ler(buf, info->len, &m)) {
        ESP_LOGW(TAG, "quadro de %u B recusado (autenticacao, RSSI %d dBm)", (unsigned)info->len, info->rssi_dbm);
        return;
    }
    s_rssi_porteiro = info->rssi_dbm;
    if (m.tipo == ENLACE_NEGAR) {
        if (m.contador > enlace_ultimo(m.origem)) {
            enlace_aceitar(&m, false); /* não aciona nada: não precisa sobreviver a um reinício */
            saida(CONFIG_PORTA_PIN_LED_VERMELHO, 1);
            s_vermelho_ate_us = esp_timer_get_time() + 1500 * 1000LL;
            s_bipes_negar = 2;
            s_proximo_bipe_us = esp_timer_get_time();
            ESP_LOGI(TAG, "tag recusada pelo porteiro (#%lu)", (unsigned long)m.contador);
        }
        return;
    }
    if (m.tipo != ENLACE_ABRIR) {
        ESP_LOGW(TAG, "tipo %u ignorado", m.tipo);
        return;
    }
    uint32_t ultimo = enlace_ultimo(m.origem);
    if (m.contador > ultimo && !eco_recente(&m)) {
        /* não aceita o contador: o porteiro remonta com o eco novo (o próprio ACK leva o contador atual da porta) */
        ack(m.contador, ENLACE_ACK_ECO_ANTIGO);
        ESP_LOGW(TAG, "ABRIR #%lu recusado: eco antigo (sem prova de recencia), possivel comando retido",
                 (unsigned long)m.contador);
    } else if (m.contador > ultimo) {
        enlace_aceitar(&m, true); /* grava antes de acionar: mesmo se reiniciar agora, não aciona de novo */
        porta(true);
        ack(m.contador, ENLACE_ACK_ACIONOU);
        ESP_LOGI(TAG, "ABRIR #%lu (motivo %u): porta aberta por %d ms (RSSI %d dBm, SNR %.1f dB)",
                 (unsigned long)m.contador, m.len ? m.dados[0] : 0, CONFIG_PORTA_TEMPO_ABERTA_MS, info->rssi_dbm,
                 info->snr_db);
    } else if (m.contador == ultimo) {
        ack(m.contador, ENLACE_ACK_REPETIDO); /* retransmissão do porteiro: o ACK anterior se perdeu */
        ESP_LOGI(TAG, "ABRIR #%lu repetido: reconfirmado sem acionar", (unsigned long)m.contador);
    } else {
        ESP_LOGW(TAG, "ABRIR #%lu recusado: contador antigo (ultimo %lu), possivel repeticao",
                 (unsigned long)m.contador, (unsigned long)ultimo);
    }
}

/* Tag aproximada: envia o UID ao porteiro (que publica em porteiro/rfid/leitura para o servidor decidir), com um bip
   curto e o LED azul aceso por 300 ms como sinal de "lida". A mesma tag só é reenviada depois de 2 s. */
static void consultar_rfid(void)
{
    static uint8_t ultimo[10];
    static size_t nultimo;
    static int64_t ultimo_us;
    uint8_t uid[10];
    size_t n = rc522_ler_uid(uid);
    if (!n) {
        return;
    }
    int64_t agora = esp_timer_get_time();
    if (n == nultimo && memcmp(uid, ultimo, n) == 0 && agora - ultimo_us < 2000 * 1000LL) {
        ultimo_us = agora; /* tag parada em frente ao leitor */
        return;
    }
    memcpy(ultimo, uid, n);
    nultimo = n;
    ultimo_us = agora;
    char hex[21] = "";
    for (size_t i = 0; i < n; i++) {
        snprintf(hex + 2 * i, 3, "%02X", uid[i]);
    }
    ESP_LOGI(TAG, "tag RFID %s", hex);
    saida(CONFIG_PORTA_PIN_LED_AZUL, 1);
    s_azul_ate_us = agora + 300 * 1000LL;
    saida(CONFIG_PORTA_PIN_BUZZER, 1);
    s_buzzer_ate_us = agora + 60 * 1000LL;
    enviar(ENLACE_RFID, uid, n);
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    configurar_saidas();
    configurar_servo();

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
    if (!enlace_chave_hex(LORA_CHAVE, chave) || enlace_iniciar(chave, ENLACE_ORIGEM_PORTA) != ESP_OK) {
        ESP_LOGE(TAG, "LORA_CHAVE invalida no secrets.h (32 digitos hexadecimais)");
        return;
    }
    ESP_LOGI(TAG, "no da porta pronto: SX1276 0x%02x, porta aberta por %d ms a cada ABRIR", versao,
             CONFIG_PORTA_TEMPO_ABERTA_MS);

    if (CONFIG_RFID_PIN_CS >= 0) {
        uint8_t v = 0;
        s_rfid_ok = rc522_iniciar(CONFIG_RFID_PIN_SCK, CONFIG_RFID_PIN_MISO, CONFIG_RFID_PIN_MOSI, CONFIG_RFID_PIN_CS,
                                  CONFIG_RFID_PIN_RST, &v) == ESP_OK;
        if (s_rfid_ok) {
            ESP_LOGI(TAG, "leitor RC522 pronto (versao 0x%02x)", v);
            rc522_testar_clock();
        } else {
            ESP_LOGE(TAG, "leitor RC522 nao respondeu (versao 0x%02x): conferir 3,3 V, GND e os pinos SPI", v);
            const int pinos[] = {CONFIG_RFID_PIN_SCK, CONFIG_RFID_PIN_MISO, CONFIG_RFID_PIN_MOSI, CONFIG_RFID_PIN_CS,
                                 CONFIG_RFID_PIN_RST};
            static char rel[600];
            rc522_diagnosticar(pinos, 5, -1, rel, sizeof(rel));
            ESP_LOGW(TAG, "diagnostico RC522 (pinos SCK %d MISO %d MOSI %d CS %d RST %d): %s", CONFIG_RFID_PIN_SCK,
                     CONFIG_RFID_PIN_MISO, CONFIG_RFID_PIN_MOSI, CONFIG_RFID_PIN_CS, CONFIG_RFID_PIN_RST, rel);
        }
    }

    sx1276_receber();
    enviar_status();
    int64_t proximo_status = esp_timer_get_time() + CONFIG_PORTA_INTERVALO_STATUS_MS * 1000LL;
    int64_t proxima_tag = 0;
    while (true) {
        uint8_t buf[256];
        sx1276_rx_info_t info;
        if (sx1276_ler_pacote(buf, sizeof(buf), &info)) {
            tratar(buf, &info);
        }
        int64_t agora = esp_timer_get_time();
        if (s_servo_solta_us && agora >= s_servo_solta_us) {
            s_servo_solta_us = 0;
            ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
            ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        }
        if (s_rfid_ok && agora >= proxima_tag) {
            consultar_rfid();
            proxima_tag = esp_timer_get_time() + 100 * 1000LL;
        }
        static int64_t proximo_log_rfid;
        if (s_rfid_ok && agora >= proximo_log_rfid) {
            proximo_log_rfid = agora + 60 * 1000 * 1000LL; /* resumo do leitor (diagnóstico) */
            ESP_LOGI(TAG, "rfid: consultas %lu, respostas da tag %lu (invalidas %lu), anticolisao falhou %lu, UIDs %lu, "
                          "erros %lu (ultimo ErrorReg 0x%02x, ComIrq 0x%02x), versao agora 0x%02x",
                     (unsigned long)rc522_estat.consultas, (unsigned long)rc522_estat.atqa,
                     (unsigned long)rc522_estat.atqa_invalido, (unsigned long)rc522_estat.anticolisao_falhou,
                     (unsigned long)rc522_estat.uids, (unsigned long)rc522_estat.erros, rc522_estat.ultimo_erro,
                     rc522_estat.ultimo_irq, rc522_versao());
        }
        if (s_vermelho_ate_us && agora >= s_vermelho_ate_us) {
            s_vermelho_ate_us = 0;
            saida(CONFIG_PORTA_PIN_LED_VERMELHO, 0);
        }
        if (s_bipes_negar && agora >= s_proximo_bipe_us && !s_buzzer_ate_us) {
            s_bipes_negar--;
            saida(CONFIG_PORTA_PIN_BUZZER, 1);
            s_buzzer_ate_us = agora + 120 * 1000LL;
            s_proximo_bipe_us = agora + 280 * 1000LL; /* dois bipes curtos: "negado" */
        }
        if (s_azul_ate_us && agora >= s_azul_ate_us) {
            s_azul_ate_us = 0;
            saida(CONFIG_PORTA_PIN_LED_AZUL, 0);
        }
        if (s_buzzer_ate_us && agora >= s_buzzer_ate_us) {
            s_buzzer_ate_us = 0;
            saida(CONFIG_PORTA_PIN_BUZZER, 0);
        }
        if (s_aberta && agora >= s_fecha_us) {
            porta(false);
            ESP_LOGI(TAG, "porta fechada");
            enviar_status(); /* o porteiro e o servidor veem a porta fechar sem esperar o próximo STATUS */
            proximo_status = agora + CONFIG_PORTA_INTERVALO_STATUS_MS * 1000LL;
        }
        if (agora >= proximo_status) {
            enviar_status();
            /* sorteio de até 2 s: evita coincidir sempre com transmissões do porteiro */
            proximo_status = agora + (CONFIG_PORTA_INTERVALO_STATUS_MS + esp_random() % 2000) * 1000LL;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
