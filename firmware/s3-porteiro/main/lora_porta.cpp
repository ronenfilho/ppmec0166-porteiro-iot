#include "lora_porta.hpp"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "enlace.h"
#include "freertos/queue.h"
#include "secrets.h"
#include "contexto.hpp"
#include "sinc_mqtt.hpp"
#include "sx1276.h"
#include <cstdio>
#include <cstring>
#include <ctime>

static const char *TAG = "lora";

namespace {

// Tudo na fileira de bornes 9-14 da placa base. (O GPIO 13 "preso em 0" de 30/out era um fio mal ligado, não a placa.)
constexpr int PIN_SCK = 12, PIN_MOSI = 11, PIN_MISO = 13, PIN_NSS = 10, PIN_RST = 9;

SemaphoreHandle_t s_mutex;
LoraEstado s_estado;
int64_t s_ultimo_rx_us = 0;

struct Trava {
    Trava() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Trava() { xSemaphoreGive(s_mutex); }
};

constexpr int LORA_TENTATIVAS = 3;
constexpr int LORA_ESPERA_ACK_MS = 700;      // ABRIR (~50 ms no ar) + gravação na NVS do nó + ACK (~50 ms) com folga
constexpr int LORA_INTERVALO_ABRIR_S = 5;    // o nó mantém a porta aberta por 5 s (PORTA_TEMPO_ABERTA_MS)
constexpr int LORA_PORTA_OFFLINE_S = 90;     // o nó manda STATUS a cada ~30 s

enum class Quadro : uint8_t { Abrir, Negar, Modo };

struct Pedido {
    LoraMotivo motivo;
    char quem[40];
    Quadro quadro;
    uint8_t modo; // Quadro::Modo
};
QueueHandle_t s_fila;
int64_t s_ultimo_abrir_us = 0;
int64_t s_ultimo_status_us = 0;

const char *nome_motivo(LoraMotivo m)
{
    switch (m) {
    case LoraMotivo::Face: return "face";
    case LoraMotivo::Servidor: return "servidor";
    case LoraMotivo::RfidLocal: return "rfid local";
    default: return "teste";
    }
}

void pedir_negar(const std::string &uid)
{
    Pedido p = {LoraMotivo::Servidor, {}, Quadro::Negar, 0};
    snprintf(p.quem, sizeof(p.quem), "%s", uid.c_str());
    xQueueSend(s_fila, &p, 0);
}

// A decisão da tag é toda do S3: tabela tags da política (UID -> pessoa) e a regra de acesso da sala. O servidor só
// registra o evento.
void decidir_tag(const std::string &uid)
{
    Acesso a = contexto_decidir_tag(uid);
    {
        Trava t;
        s_estado.rfid_locais++;
        s_estado.rfid_ultima_decisao = std::string(a.d.liberado ? "liberado: " : "negado: ") + a.d.motivo;
    }
    ESP_LOGI(TAG, "tag %s (pessoa %d): %s, %s", uid.c_str(), a.pessoa_id, a.d.liberado ? "liberada" : "negada",
             a.d.motivo);
    sinc_publicar_evento("rfid", a, uid, "");
    if (a.d.liberado) {
        lora_abrir(LoraMotivo::RfidLocal, uid);
    } else {
        pedir_negar(uid);
    }
}

void tag_lida(const enlace_msg_t &m)
{
    char hex[2 * ENLACE_MAX_DADOS + 1] = "";
    for (int i = 0; i < m.len && i < 10; i++) {
        snprintf(hex + 2 * i, 3, "%02X", m.dados[i]);
    }
    std::string uid = hex;
    ESP_LOGI(TAG, "tag RFID %s lida no no da porta", hex);
    {
        Trava t;
        s_estado.rfid_lidas++;
        s_estado.rfid_ultimo_uid = uid;
    }
    decidir_tag(uid);
}

// Estado do feixe da barreira de laser: vira porteiro/porta/sensor, com o horário do relógio do S3.
void barreira_lida(const enlace_msg_t &m, int rssi)
{
    enlace_barreira_t b;
    memcpy(&b, m.dados, sizeof(b));
    const char *estado = b.estado == ENLACE_FEIXE_LIVRE ? "livre" : b.estado == ENLACE_FEIXE_CORTADO ? "cortado" : "falha";
    {
        Trava t;
        s_estado.barreira_recebidos++;
        s_estado.barreira_estado = b.estado <= ENLACE_FEIXE_FALHA ? (int)b.estado : (int)ENLACE_FEIXE_FALHA;
        s_estado.barreira_luz_mv = b.luz_mv;
        s_estado.barreira_contraste_mv = b.contraste_mv;
        s_estado.barreira_cortes = b.cortes;
        s_estado.barreira_ultimo_ms = b.ultimo_ms;
        s_estado.barreira_rssi = rssi;
        s_estado.barreira_uptime_s = (int)b.uptime_s;
    }
    char ts[24] = "null";
    if (contexto_relogio_ok()) {
        snprintf(ts, sizeof(ts), "%lld", (long long)time(nullptr));
    }
    char txt[224];
    snprintf(txt, sizeof(txt),
             "{\"ts\":%s,\"estado\":\"%s\",\"luz_mv\":%u,\"contraste_mv\":%u,\"cortes\":%u,\"ultimo_ms\":%u,"
             "\"uptime_s\":%lu,\"rssi_dbm\":%d}",
             ts, estado, b.luz_mv, b.contraste_mv, b.cortes, b.ultimo_ms, (unsigned long)b.uptime_s, rssi);
    sinc_publicar_sensor(txt);
}

// Publica o estado do nó da porta no servidor (retido), na mudança e a cada STATUS.
void publicar_porta()
{
    LoraEstado e = lora_estado();
    char txt[512];
    snprintf(txt, sizeof(txt),
             "{\"online\":%s,\"aberta\":%s,\"rssi_no\":%d,\"rssi\":%d,\"snr\":%.1f,\"aberturas\":%d,\"uptime_s\":%d,"
             "\"comandos\":%d,\"confirmados\":%d,\"sem_resposta\":%d,\"ultimo_comando\":\"%s\","
             "\"ultimo_resultado\":\"%s\",\"latencia_ms\":%.0f,\"rfid_lidas\":%d,\"rfid_negadas\":%d,"
             "\"rfid_locais\":%d,\"rfid_ultima_decisao\":\"%s\",\"modo\":%d,\"modo_porta\":%d,\"passagens\":%d,"
             "\"via\":\"lora/porteiro-s3\"}",
             e.porta_online ? "true" : "false", e.porta_aberta ? "true" : "false", e.porta_rssi_no, e.rssi, e.snr,
             e.porta_aberturas, e.porta_uptime_s, e.comandos, e.confirmados, e.sem_resposta, e.ultimo_comando.c_str(),
             e.ultimo_resultado.c_str(), e.ultima_latencia_ms, e.rfid_lidas, e.rfid_negadas, e.rfid_locais,
             e.rfid_ultima_decisao.c_str(), contexto_modo(), e.porta_modo, e.porta_passagens);
    sinc_publicar_porta(txt);
}

// Trata um quadro recebido. Devolve o contador confirmado se for o ACK esperado (0 caso contrário). Se o ACK esperado
// vier com ENLACE_ACK_ECO_ANTIGO, devolve 0 e marca *eco_antigo, para o ABRIR ser remontado com o eco novo.
uint32_t tratar(const uint8_t *buf, const sx1276_rx_info_t &info, uint32_t esperando, bool *eco_antigo = nullptr)
{
    enlace_msg_t m;
    if (!enlace_ler(buf, info.len, &m)) {
        Trava t;
        s_estado.rejeitados++;
        return 0;
    }
    if (m.contador <= enlace_ultimo(m.origem)) {
        Trava t;
        s_estado.repetidos++;
        return 0;
    }
    // Os três nós têm a mesma chave: cada tipo só vale da sua origem. Sem isso, o nó da barreira poderia forjar uma
    // leitura de tag ou um ACK da porta.
    bool da_porta = m.origem == ENLACE_ORIGEM_PORTA, da_barreira = m.origem == ENLACE_ORIGEM_BARREIRA;
    if ((m.tipo == ENLACE_BARREIRA) != da_barreira || (!da_porta && !da_barreira)) {
        ESP_LOGW(TAG, "quadro tipo %u da origem %u recusado (tipo nao permitido para essa origem)", m.tipo, m.origem);
        Trava t;
        s_estado.rejeitados++;
        return 0;
    }
    // RFID na NVS: uma leitura de tag autorizada gravada pelo ar não volta a valer depois de um reinício do S3
    enlace_aceitar(&m, m.tipo == ENLACE_RFID);
    {
        Trava t;
        s_estado.recebidos++;
        if (da_porta) {
            s_estado.rssi = info.rssi_dbm;
            s_estado.snr = info.snr_db;
            s_ultimo_rx_us = esp_timer_get_time();
        }
    }
    if (da_barreira) {
        if (m.len >= sizeof(enlace_barreira_t)) {
            barreira_lida(m, info.rssi_dbm);
        }
        return 0;
    }
    if (m.tipo == ENLACE_STATUS && m.len >= sizeof(enlace_status_t)) {
        enlace_status_t st;
        memcpy(&st, m.dados, sizeof(st));
        {
            Trava t;
            s_estado.porta_online = true;
            s_estado.porta_aberta = st.aberta;
            s_estado.porta_rssi_no = st.rssi_dbm;
            s_estado.porta_aberturas = st.aberturas;
            s_estado.porta_uptime_s = st.uptime_s;
            s_estado.porta_passagens = st.passagens;
            s_estado.porta_modo = st.modo;
            s_ultimo_status_us = esp_timer_get_time();
        }
        publicar_porta();
    } else if (m.tipo == ENLACE_ACK && m.len >= 5) {
        uint32_t c;
        memcpy(&c, m.dados, 4);
        Trava t;
        s_estado.porta_online = true;
        s_ultimo_status_us = esp_timer_get_time();
        if (c == esperando) {
            if (m.dados[4] == ENLACE_ACK_ECO_ANTIGO) {
                s_estado.eco_antigo++;
                if (eco_antigo) {
                    *eco_antigo = true;
                }
                return 0;
            }
            s_estado.porta_aberta = true;
            return c;
        }
    } else if (m.tipo == ENLACE_RFID && m.len >= 4) {
        tag_lida(m);
    } else {
        ESP_LOGW(TAG, "quadro tipo %u da origem %u ignorado", m.tipo, m.origem);
    }
    return 0;
}

// Monta o ABRIR com o eco de recência: o último contador da porta recebido (ver enlace.h).
size_t montar_abrir(const Pedido &p, uint8_t *q, uint32_t *c)
{
    uint8_t d[5];
    d[0] = (uint8_t)p.motivo;
    uint32_t eco = enlace_ultimo(ENLACE_ORIGEM_PORTA);
    memcpy(d + 1, &eco, 4);
    return enlace_montar(ENLACE_ABRIR, d, sizeof(d), q, c);
}

// Envia o ABRIR e espera o ACK, retransmitindo o mesmo quadro (o nó aciona uma vez só e reconfirma as repetições).
// Se a porta recusar por eco antigo, o ACK dela já atualizou o eco: remonta uma vez com contador novo.
void abrir(const Pedido &p)
{
    uint8_t q[ENLACE_MAX_QUADRO];
    uint32_t c = 0;
    size_t n = montar_abrir(p, q, &c);
    if (!n) {
        return;
    }
    bool remontado = false;
    std::string desc = nome_motivo(p.motivo);
    if (p.quem[0]) {
        desc += std::string(": ") + p.quem;
    }
    int64_t t0 = esp_timer_get_time();
    uint32_t ok = 0;
    int tentativa = 0;
    while (!ok && tentativa < LORA_TENTATIVAS) {
        tentativa++;
        float airtime = 0;
        if (sx1276_enviar(q, n, 1000, &airtime) == ESP_OK) {
            Trava t;
            s_estado.enviados++;
        }
        sx1276_receber();
        int64_t limite = esp_timer_get_time() + LORA_ESPERA_ACK_MS * 1000LL + (esp_random() % 200) * 1000LL;
        while (!ok && esp_timer_get_time() < limite) {
            uint8_t buf[256];
            sx1276_rx_info_t info;
            if (sx1276_ler_pacote(buf, sizeof(buf), &info)) {
                bool eco_antigo = false;
                ok = tratar(buf, info, c, &eco_antigo);
                if (eco_antigo && !remontado) {
                    remontado = true;
                    ESP_LOGW(TAG, "ABRIR #%lu recusado pela porta (eco antigo): remontando com o eco novo",
                             (unsigned long)c);
                    n = montar_abrir(p, q, &c);
                    if (!n) {
                        break;
                    }
                    tentativa = 0;
                    limite = 0; // envia o quadro novo já
                }
            } else {
                vTaskDelay(pdMS_TO_TICKS(5));
            }
        }
    }
    float ms = (esp_timer_get_time() - t0) / 1000.0f;
    {
        Trava t;
        s_estado.comandos++;
        s_estado.ultimo_comando = desc;
        s_estado.ultimas_tentativas = tentativa;
        if (ok) {
            s_estado.confirmados++;
            s_estado.ultimo_resultado = "confirmado";
            s_estado.ultima_latencia_ms = ms;
        } else {
            s_estado.sem_resposta++;
            s_estado.ultimo_resultado = "sem_resposta";
        }
    }
    if (ok) {
        ESP_LOGI(TAG, "ABRIR #%lu (%s) confirmado em %.0f ms, %d envio(s)", (unsigned long)c, desc.c_str(), ms,
                 tentativa);
    } else {
        ESP_LOGW(TAG, "ABRIR #%lu (%s) sem resposta do no da porta apos %d envios", (unsigned long)c, desc.c_str(),
                 tentativa);
    }
    publicar_porta();
}

void tarefa(void *)
{
    sx1276_receber();
    int64_t ultima_publicacao = 0;
    while (true) {
        Pedido p;
        if (xQueueReceive(s_fila, &p, 0) == pdTRUE) {
            if (p.quadro != Quadro::Abrir) {
                // NEGAR e MODO vão sem ACK: perder um NEGAR só deixa de acender o LED vermelho (a porta continua
                // trancada), e o MODO é reenviado a cada 60 s.
                // NEGAR leva 1 byte reservado: o AES-GCM por hardware do ESP-IDF recusa entrada vazia (ponteiro nulo)
                bool negar = p.quadro == Quadro::Negar;
                uint8_t q[ENLACE_MAX_QUADRO], dado = negar ? 0 : p.modo;
                size_t n = enlace_montar(negar ? ENLACE_NEGAR : ENLACE_MODO, &dado, 1, q, nullptr);
                float airtime = 0;
                if (!n) {
                    ESP_LOGE(TAG, "falha ao montar o %s", negar ? "NEGAR" : "MODO");
                } else if (sx1276_enviar(q, n, 1000, &airtime) == ESP_OK) {
                    Trava t;
                    s_estado.enviados++;
                    if (negar) {
                        s_estado.rfid_negadas++;
                    } else {
                        s_estado.modos_enviados++;
                    }
                }
                sx1276_receber();
            } else {
                abrir(p);
            }
            continue;
        }
        uint8_t buf[256];
        sx1276_rx_info_t info;
        if (sx1276_ler_pacote(buf, sizeof(buf), &info)) {
            tratar(buf, info, 0);
        }
        int64_t agora = esp_timer_get_time();
        bool caiu = false;
        {
            Trava t;
            if (s_estado.porta_online && agora - s_ultimo_status_us > LORA_PORTA_OFFLINE_S * 1000000LL) {
                s_estado.porta_online = false;
                s_estado.porta_aberta = false;
                caiu = true;
            }
        }
        if (caiu) {
            ESP_LOGW(TAG, "no da porta sem STATUS ha %d s: offline", LORA_PORTA_OFFLINE_S);
            publicar_porta();
        } else if (agora - ultima_publicacao > 60 * 1000000LL) {
            // o servidor pode ter reiniciado ou o MQTT ter caído: republica o retido de tempos em tempos
            ultima_publicacao = agora;
            publicar_porta();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// Sonda de montagem (só quando o rádio não respondeu): todos os GPIOs livres do N16R8 como entrada com pull-up, lidos a
// cada 20 ms. Encostando um fio de GND em cada pino do shield, a sequência mostra em qual GPIO do S3 aquele pino chega.
// Fora da lista: 0/3/45/46 (strapping), 19/20 (USB), 26-37 (flash e PSRAM), 43/44 (UART0).
void tarefa_sonda(void *)
{
    const int P[] = {1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 21, 38, 39, 40, 41, 42, 47, 48};
    for (int p : P) {
        gpio_reset_pin((gpio_num_t)p);
        gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT);
        gpio_set_pull_mode((gpio_num_t)p, GPIO_PULLUP_ONLY);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    std::string base, seq;
    bool antes[64] = {};
    for (int p : P) {
        antes[p] = gpio_get_level((gpio_num_t)p) == 0;
        if (antes[p]) {
            base += " " + std::to_string(p);
        }
    }
    int ultimo = -1;
    while (true) {
        std::string agora;
        for (int p : P) {
            bool zero = gpio_get_level((gpio_num_t)p) == 0;
            if (zero) {
                agora += " " + std::to_string(p);
            }
            if (zero && !antes[p] && p != ultimo) {
                seq += " " + std::to_string(p);
                ultimo = p;
                ESP_LOGI(TAG, "sonda: GPIO %d foi a 0", p);
            }
            antes[p] = zero;
        }
        {
            Trava t;
            s_estado.sonda = "em 0 no boot:" + (base.empty() ? std::string(" nenhum") : base) +
                             " | em 0 agora:" + (agora.empty() ? std::string(" nenhum") : agora) +
                             " | sequencia:" + (seq.empty() ? std::string(" nenhuma") : seq);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

} // namespace

// Teste de montagem dos GPIOs 9 a 14, antes de qualquer SPI:
// - cada pino como entrada com pull-up e depois pull-down: "0" fixo = preso ao GND, "1" fixo = preso ao 3V3, "~" = solto
//   (ou entrada de alta impedância do rádio);
// - cada pino em nível alto e depois baixo, com os outros como entrada com pull-down/pull-up: quem acompanha está em
//   curto com ele (ou ligado a ele pelo rádio).
static std::string testar_continuidade()
{
    const int P[] = {8, 9, 10, 11, 12, 13, 14, 21};
    auto entrada = [](int p, bool sobe) {
        gpio_reset_pin((gpio_num_t)p);
        gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT);
        gpio_set_pull_mode((gpio_num_t)p, sobe ? GPIO_PULLUP_ONLY : GPIO_PULLDOWN_ONLY);
    };
    std::string r = "niveis:";
    for (int p : P) {
        entrada(p, true);
        esp_rom_delay_us(200);
        int a = gpio_get_level((gpio_num_t)p);
        entrada(p, false);
        esp_rom_delay_us(200);
        int b = gpio_get_level((gpio_num_t)p);
        char c = (a && b) ? '1' : (!a && !b) ? '0' : '~';
        r += " " + std::to_string(p) + "=" + c;
    }
    r += " | curtos:";
    bool algum = false;
    for (int d : P) {
        for (int q : P) {
            if (q == d) {
                continue;
            }
            // d em alto com q puxado para baixo, e d em baixo com q puxado para cima: q acompanha d nos dois casos?
            entrada(q, false);
            gpio_reset_pin((gpio_num_t)d);
            gpio_set_direction((gpio_num_t)d, GPIO_MODE_OUTPUT);
            gpio_set_level((gpio_num_t)d, 1);
            esp_rom_delay_us(200);
            int alto = gpio_get_level((gpio_num_t)q);
            entrada(q, true);
            gpio_set_level((gpio_num_t)d, 0);
            esp_rom_delay_us(200);
            int baixo = gpio_get_level((gpio_num_t)q);
            if (alto == 1 && baixo == 0) {
                r += " " + std::to_string(d) + "->" + std::to_string(q);
                algum = true;
            }
            entrada(d, false);
        }
    }
    if (!algum) {
        r += " nenhum";
    }
    for (int p : P) {
        gpio_reset_pin((gpio_num_t)p);
    }
    return r;
}

void lora_start()
{
    s_mutex = xSemaphoreCreateMutex();
    s_fila = xQueueCreate(4, sizeof(Pedido));
    s_estado.continuidade = testar_continuidade();
    ESP_LOGI(TAG, "montagem: %s", s_estado.continuidade.c_str());
    sx1276_reset(PIN_RST);
    // Diagnóstico da montagem: tenta a pinagem prevista; se o rádio não responder (versão 0x12), procura a ligação
    // certa entre os GPIOs 9 a 14, testando SCK, MISO, MOSI e NSS em todas as atribuições (360, poucos ms cada).
    // Os pinos fora da tentativa ficam como entrada; o RST do SX1276 tem pull-up interno e pode ficar solto.
    uint8_t versao = 0;
    esp_err_t err = sx1276_spi_init(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_NSS, &versao);
    char b[96];
    snprintf(b, sizeof(b), "prevista SCK %d MISO %d MOSI %d NSS %d -> 0x%02x", PIN_SCK, PIN_MISO, PIN_MOSI, PIN_NSS,
             versao);
    s_estado.pinos = b;
    if (err != ESP_OK) {
        sx1276_spi_deinit();
        const int P[] = {8, 9, 10, 11, 12, 13, 14, 21};
        int lidas[256] = {0};
        bool achou = false;
        constexpr int NP = sizeof(P) / sizeof(P[0]);
        for (int a = 0; a < NP && !achou; a++)
            for (int m = 0; m < NP && !achou; m++)
                for (int o = 0; o < NP && !achou; o++)
                    for (int c = 0; c < NP && !achou; c++) {
                        if (a == m || a == o || a == c || m == o || m == c || o == c) {
                            continue;
                        }
                        for (int p : P) {
                            gpio_reset_pin((gpio_num_t)p);
                            gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT);
                        }
                        if (sx1276_spi_init(P[a], P[m], P[o], P[c], &versao) == ESP_OK) {
                            snprintf(b, sizeof(b), "encontrada SCK %d MISO %d MOSI %d NSS %d -> 0x12", P[a], P[m], P[o],
                                     P[c]);
                            s_estado.pinos = b;
                            ESP_LOGW(TAG, "%s (diferente da prevista)", b);
                            achou = true;
                            err = ESP_OK;
                            break;
                        }
                        lidas[versao]++;
                        sx1276_spi_deinit();
                    }
        if (!achou) {
            std::string r = s_estado.pinos + "; varredura dos GPIOs 8-14 e 21 sem 0x12, leituras:";
            for (int v = 0; v < 256; v++) {
                if (lidas[v]) {
                    snprintf(b, sizeof(b), " 0x%02x x%d", v, lidas[v]);
                    r += b;
                }
            }
            s_estado.pinos = r;
        }
    }
    s_estado.versao = versao;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SX1276 nao respondeu em nenhuma pinagem: conferir 3V3, GND, NSS (10) e RST (9)");
        xTaskCreatePinnedToCore(tarefa_sonda, "lora_sonda", 4096, nullptr, 2, nullptr, 0);
        return;
    }
    sx1276_config_t cfg = {.freq_khz = 915000, .sf = 7, .tx_power = 14};
    if (sx1276_configurar(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "falha ao configurar o SX1276");
        return;
    }
    uint8_t chave[16];
    if (!enlace_chave_hex(LORA_CHAVE, chave) || enlace_iniciar(chave, ENLACE_ORIGEM_PORTEIRO) != ESP_OK) {
        ESP_LOGE(TAG, "LORA_CHAVE invalida no secrets.h (32 digitos hexadecimais)");
        return;
    }
    s_estado.ok = true;
    ESP_LOGI(TAG, "SX1276 encontrado (versao 0x%02x): 915 MHz, SF7, 14 dBm", versao);
    // pilha interna: a tarefa grava o contador na NVS (flash), o que não pode acontecer com a pilha na PSRAM
    xTaskCreatePinnedToCore(tarefa, "lora", 6144, nullptr, 3, nullptr, 0);
}

LoraEstado lora_estado()
{
    if (!s_mutex) {
        return {};
    }
    Trava t;
    LoraEstado e = s_estado;
    e.segundos_desde_ultimo = s_ultimo_rx_us ? (esp_timer_get_time() - s_ultimo_rx_us) / 1e6f : -1;
    return e;
}

void lora_abrir(LoraMotivo motivo, const std::string &quem)
{
    if (!s_fila) {
        return;
    }
    {
        Trava t;
        if (!s_estado.ok) {
            return;
        }
        int64_t agora = esp_timer_get_time();
        if (s_ultimo_abrir_us && agora - s_ultimo_abrir_us < LORA_INTERVALO_ABRIR_S * 1000000LL) {
            s_estado.ignorados++;
            return;
        }
        s_ultimo_abrir_us = agora;
    }
    Pedido p = {motivo, {}, Quadro::Abrir, 0};
    snprintf(p.quem, sizeof(p.quem), "%s", quem.c_str());
    xQueueSend(s_fila, &p, 0);
}

bool lora_enviar_modo(int modo)
{
    if (!s_fila) {
        return false;
    }
    {
        Trava t;
        if (!s_estado.ok) {
            return false;
        }
    }
    Pedido p = {LoraMotivo::Servidor, {}, Quadro::Modo, (uint8_t)modo};
    return xQueueSend(s_fila, &p, pdMS_TO_TICKS(100)) == pdTRUE;
}
