/* Nó da porta do porteiro IoT (etapa 4 do backlog da entrega).

   Recebe do porteiro (ESP32-S3) o comando ABRIR pelo rádio LoRa, aciona o atuador por PORTA_TEMPO_ABERTA_MS e confirma
   com um ACK. Manda STATUS periódico, que o porteiro repassa ao servidor (porteiro/porta/status). Os quadros são
   autenticados com AES-128-GCM e só um contador novo aciona a porta (componentes/porteiro_lora/enlace.h): um ABRIR
   gravado e retransmitido depois é recusado, inclusive após reiniciar esta placa.

   Borda (nov/2026): mede a distância de quem chega com um HC-SR04 e decide localmente (docs/sala-de-aula.md): indica
   pelo LED e pelo buzzer o modo da sala (ENLACE_MODO) a quem se aproxima, tranca 1 s depois da passagem sem esperar o
   tempo total, entra em modo seguro sem o porteiro e informa as medições ao porteiro (ENLACE_SENSOR). */

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "enlace.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "hcsr04.h"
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

/* Borda: medição e decisões locais */
#define SEM_PORTEIRO_US (CONFIG_PORTA_SEM_PORTEIRO_S * 1000000LL)
#define MODO_VALIDADE_US (3 * 60 * 1000000LL) /* o porteiro reenvia o modo a cada 60 s; 3 perdidos = sem modo */
static bool s_sensor_ok;              /* HC-SR04 respondendo (a maioria dos 5 últimos disparos teve eco) */
static bool s_sensor_avaliado;        /* já houve a primeira mediana (para registrar a ausência do sensor no boot) */
static uint16_t s_distancia_cm = ENLACE_SENSOR_SEM_LEITURA;
static bool s_presenca;
static int s_seguidas;                /* leituras seguidas do lado oposto ao estado atual da presença */
static int64_t s_presenca_desde_us;
static bool s_presenca_longa;         /* presença > 30 s sem ABRIR já informada */
static uint16_t s_aproximacoes, s_passagens;
static bool s_presenca_na_abertura;   /* alguém esteve em frente à porta enquanto ela estava aberta */
static bool s_passagem_contada;
static uint8_t s_modo_sala = ENLACE_MODO_SEGURO; /* até chegar o primeiro ENLACE_MODO: falha segura */
static int64_t s_modo_us;             /* quando chegou o último ENLACE_MODO */
static int64_t s_porteiro_us;         /* último quadro autenticado e novo do porteiro */
static bool s_seguro_local;           /* sem o porteiro há CONFIG_PORTA_SEM_PORTEIRO_S */
static bool s_sensor_pendente;
static int64_t s_sensor_apos_us;      /* envio do SENSOR adiado até aqui (sorteio contra colisões) */
static int64_t s_radio_livre_us;      /* antes disso o porteiro pode estar transmitindo: o SENSOR espera */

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
        s_presenca_na_abertura = s_presenca;
        s_passagem_contada = false;
        s_presenca_longa = false;
        s_presenca_desde_us = esp_timer_get_time(); /* a contagem dos 30 s "sem ABRIR" recomeça */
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

static uint8_t modo_aplicado(void)
{
    return s_seguro_local ? ENLACE_MODO_SEGURO : s_modo_sala;
}

/* Envia a medição ao porteiro (enlace_sensor_t). Fica pendente até o rádio estar livre: ver laço principal. */
static void enviar_sensor(void)
{
    enlace_sensor_t sn = {
        .distancia_cm = s_distancia_cm,
        .presenca = s_presenca,
        .aproximacoes = s_aproximacoes,
        .passagens = s_passagens,
        .modo = modo_aplicado(),
    };
    enviar(ENLACE_SENSOR, &sn, sizeof(sn));
    s_sensor_pendente = false;
    char dist[12];
    snprintf(dist, sizeof(dist), s_distancia_cm == ENLACE_SENSOR_SEM_LEITURA ? "sem leitura" : "%u cm", s_distancia_cm);
    ESP_LOGI(TAG, "SENSOR: %s, presenca %u, aproximacoes %u, passagens %u, modo %u", dist, sn.presenca,
             sn.aproximacoes, sn.passagens, sn.modo);
}

static void agendar_sensor(int64_t agora, int atraso_ms)
{
    if (!s_sensor_pendente) {
        s_sensor_pendente = true;
        s_sensor_apos_us = agora + (atraso_ms + (int)(esp_random() % 200)) * 1000LL;
    }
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
    int64_t agora = esp_timer_get_time();
    s_radio_livre_us = agora + 300 * 1000LL; /* o porteiro pode mandar outro quadro logo em seguida */
    if (m.contador >= enlace_ultimo(m.origem)) {
        s_porteiro_us = agora; /* quadro novo (ou a retransmissão do último ABRIR): o porteiro está no ar */
    }
    if (m.tipo == ENLACE_MODO) {
        if (m.contador > enlace_ultimo(m.origem) && m.len >= 1) {
            enlace_aceitar(&m, false); /* sem ACK e sem persistir: o porteiro reenvia a cada 60 s */
            uint8_t modo = m.dados[0] <= ENLACE_MODO_SEGURO ? m.dados[0] : ENLACE_MODO_SEGURO;
            if (modo != s_modo_sala || !s_modo_us) {
                ESP_LOGI(TAG, "modo da sala: %s", modo == ENLACE_MODO_AULA      ? "aula em andamento"
                                                  : modo == ENLACE_MODO_FECHADA ? "sala fechada"
                                                                                : "sem politica (falha segura)");
            }
            s_modo_sala = modo;
            s_modo_us = agora;
        }
        return;
    }
    if (m.tipo == ENLACE_NEGAR) {
        if (m.contador > enlace_ultimo(m.origem)) {
            enlace_aceitar(&m, false); /* não aciona nada: não precisa sobreviver a um reinício */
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
        s_radio_livre_us = esp_timer_get_time() + 1000 * 1000LL; /* o porteiro remonta o ABRIR em seguida */
        ESP_LOGW(TAG, "ABRIR #%lu recusado: eco antigo (sem prova de recencia), possivel comando retido",
                 (unsigned long)m.contador);
    } else if (m.contador > ultimo) {
        enlace_aceitar(&m, true); /* grava antes de acionar: mesmo se reiniciar agora, não aciona de novo */
        porta(true);
        ack(m.contador, ENLACE_ACK_ACIONOU);
        s_radio_livre_us = esp_timer_get_time() + 1000 * 1000LL; /* se o ACK se perder, o porteiro retransmite */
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
    s_azul_ate_us = agora + 300 * 1000LL;
    saida(CONFIG_PORTA_PIN_BUZZER, 1);
    s_buzzer_ate_us = agora + 60 * 1000LL;
    enviar(ENLACE_RFID, uid, n);
    s_radio_livre_us = esp_timer_get_time() + 3000 * 1000LL; /* a decisão (ABRIR ou NEGAR) chega em até ~2,7 s */
}

/* Nova distância (mediana de 5 disparos, a cada 200 ms): presença, aproximação e passagem. */
static void nova_distancia(int cm, int64_t agora)
{
    bool ok = cm >= 0;
    if (ok != s_sensor_ok || !s_sensor_avaliado) {
        s_sensor_ok = ok;
        s_sensor_avaliado = true;
        if (ok) {
            ESP_LOGI(TAG, "HC-SR04 respondendo (%d cm): decisoes por presenca ligadas", cm);
        } else {
            ESP_LOGW(TAG, "HC-SR04 sem eco (disparos %lu, sem eco %lu): decisoes por presenca desligadas",
                     (unsigned long)hcsr04_estat.disparos, (unsigned long)hcsr04_estat.sem_eco);
        }
        agendar_sensor(agora, 0);
    }
    s_distancia_cm = ok ? (uint16_t)cm : ENLACE_SENSOR_SEM_LEITURA;

    bool perto = ok && cm < CONFIG_PORTA_PRESENCA_CM; /* sem leitura conta como ausência */
    s_seguidas = (perto != s_presenca) ? s_seguidas + 1 : 0;
    if (s_seguidas < 2 && ok) {
        return; /* duas leituras seguidas para mudar; sem leitura, a presença cai na hora */
    }
    if (perto == s_presenca) {
        return;
    }
    s_seguidas = 0;
    s_presenca = perto;
    agendar_sensor(agora, 0);
    if (perto) {
        s_aproximacoes++;
        s_presenca_desde_us = agora;
        s_presenca_longa = false;
        ESP_LOGI(TAG, "aproximacao #%u a %d cm (modo %u)", s_aproximacoes, cm, modo_aplicado());
        if (s_aberta) {
            s_presenca_na_abertura = true;
        } else if (modo_aplicado() == ENLACE_MODO_FECHADA && !s_buzzer_ate_us) {
            saida(CONFIG_PORTA_PIN_BUZZER, 1); /* bip curto: "sala fechada" */
            s_buzzer_ate_us = agora + 80 * 1000LL;
        }
        return;
    }
    ESP_LOGI(TAG, "presenca encerrada (%s)", ok ? "saiu do alcance" : "sensor sem leitura");
    if (ok && s_aberta && s_presenca_na_abertura && !s_passagem_contada) {
        s_passagem_contada = true;
        s_passagens++;
        int64_t tranca = agora + CONFIG_PORTA_PASSAGEM_TRANCA_MS * 1000LL;
        if (tranca < s_fecha_us) {
            s_fecha_us = tranca;
        }
        ESP_LOGI(TAG, "passagem #%u: porta tranca em %d ms", s_passagens, CONFIG_PORTA_PASSAGEM_TRANCA_MS);
    }
}

/* LEDs vermelho e azul: os sinais curtos (tag lida, tag recusada) têm prioridade; depois, com a porta trancada, a
   indicação do modo a quem se aproxima. Com a porta aberta fica só o verde. */
static void atualizar_leds(int64_t agora)
{
    bool vermelho = agora < s_vermelho_ate_us, azul = agora < s_azul_ate_us;
    if (!s_aberta) {
        bool lento = (agora / 1000000) % 2 == 0;         /* 1 s aceso, 1 s apagado */
        bool rapido = (agora / 200000) % 2 == 0;         /* 200 ms aceso, 200 ms apagado */
        if (s_seguro_local) {
            vermelho |= lento;
        } else if (s_presenca) {
            uint8_t modo = modo_aplicado();
            if (modo == ENLACE_MODO_AULA) {
                azul |= rapido;                            /* "aproxime o rosto ou a tag" */
            } else if (modo == ENLACE_MODO_FECHADA) {
                vermelho = true;                           /* "sala fechada" */
            } else {
                vermelho |= lento;                         /* sem política: falha segura */
            }
        }
    }
    saida(CONFIG_PORTA_PIN_LED_VERMELHO, vermelho);
    saida(CONFIG_PORTA_PIN_LED_AZUL, azul);
}

/* Modo seguro local: sem quadro do porteiro por CONFIG_PORTA_SEM_PORTEIRO_S, a porta fica trancada e o LED vermelho
   pisca lento. Um ABRIR válido continua sendo aceito (e, por ser um quadro do porteiro, encerra o modo seguro). */
static void conferir_porteiro(int64_t agora)
{
    bool seguro = agora - s_porteiro_us > SEM_PORTEIRO_US;
    if (seguro == s_seguro_local) {
        return;
    }
    s_seguro_local = seguro;
    if (seguro) {
        ESP_LOGW(TAG, "nenhum quadro do porteiro ha %d s: modo seguro (porta trancada)", CONFIG_PORTA_SEM_PORTEIRO_S);
        if (!s_aberta) {
            servo(CONFIG_PORTA_SERVO_FECHADO_GRAUS); /* reforça a trava */
        }
    } else {
        ESP_LOGI(TAG, "porteiro de volta: fim do modo seguro");
    }
    agendar_sensor(agora, 0);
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

    if (CONFIG_PORTA_PIN_HCSR04_TRIG >= 0 && CONFIG_PORTA_PIN_HCSR04_ECHO >= 0) {
        esp_err_t e = hcsr04_iniciar(CONFIG_PORTA_PIN_HCSR04_TRIG, CONFIG_PORTA_PIN_HCSR04_ECHO);
        if (e == ESP_OK) {
            ESP_LOGI(TAG, "HC-SR04: TRIG %d, ECHO %d, presenca abaixo de %d cm", CONFIG_PORTA_PIN_HCSR04_TRIG,
                     CONFIG_PORTA_PIN_HCSR04_ECHO, CONFIG_PORTA_PRESENCA_CM);
        } else {
            ESP_LOGE(TAG, "HC-SR04: falha ao configurar os pinos (%s)", esp_err_to_name(e));
        }
    }

    sx1276_receber();
    enviar_status();
    agendar_sensor(esp_timer_get_time(), 500);
    int64_t proximo_sensor = 0; /* SENSOR periódico enquanto houver presença */
    int64_t proximo_status = esp_timer_get_time() + CONFIG_PORTA_INTERVALO_STATUS_MS * 1000LL;
    int64_t proxima_tag = 0;
    while (true) {
        uint8_t buf[256];
        sx1276_rx_info_t info;
        if (sx1276_ler_pacote(buf, sizeof(buf), &info)) {
            tratar(buf, &info);
        }
        int64_t agora = esp_timer_get_time();
        int cm;
        if (hcsr04_amostrar(agora, &cm)) {
            nova_distancia(cm, agora);
        }
        conferir_porteiro(agora);
        if (s_presenca && !s_presenca_longa && !s_aberta && agora - s_presenca_desde_us > 30 * 1000000LL) {
            s_presenca_longa = true; /* só informa: o porteiro publica, nada é acionado */
            ESP_LOGW(TAG, "presenca ha mais de 30 s sem ABRIR (%u cm)", s_distancia_cm);
            agendar_sensor(agora, 0);
        }
        if (s_presenca && agora >= proximo_sensor) {
            agendar_sensor(agora, 0);
        }
        if (s_sensor_pendente && agora >= s_sensor_apos_us && agora >= s_radio_livre_us) {
            enviar_sensor();
            proximo_sensor = agora + CONFIG_PORTA_INTERVALO_SENSOR_MS * 1000LL;
        }
        atualizar_leds(agora);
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
        if (s_bipes_negar && agora >= s_proximo_bipe_us && !s_buzzer_ate_us) {
            s_bipes_negar--;
            saida(CONFIG_PORTA_PIN_BUZZER, 1);
            s_buzzer_ate_us = agora + 120 * 1000LL;
            s_proximo_bipe_us = agora + 280 * 1000LL; /* dois bipes curtos: "negado" */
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
            agendar_sensor(agora, 400); /* passagens e contadores atualizados; depois do STATUS, sem colar nele */
        }
        if (agora >= proximo_status) {
            enviar_status();
            if (!s_presenca) {
                agendar_sensor(agora, 400); /* sem presença, o SENSOR vai no ritmo do STATUS */
            }
            /* sorteio de até 2 s: evita coincidir sempre com transmissões do porteiro */
            proximo_status = agora + (CONFIG_PORTA_INTERVALO_STATUS_MS + esp_random() % 2000) * 1000LL;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
