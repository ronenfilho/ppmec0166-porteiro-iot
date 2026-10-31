#include "sinc_mqtt.hpp"

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lora_porta.hpp"
#include "mbedtls/base64.h"
#include "mqtt_client.h"
#include "secrets.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>

static const char *TAG = "sinc";

extern const char mqtt_ca_pem_start[] asm("_binary_mqtt_ca_pem_start");

namespace {

constexpr int DIM = 512;
constexpr const char *NO = "porteiro-s3";
constexpr const char *TOPICO_STATUS = "porteiro/porteiro-s3/status";
constexpr const char *PREFIXO_MODELO = "mfn_s8_v1/"; // mesmo modelo de embedding da placa
constexpr int SINC_INTERVALO_EVENTO_S = 10;
constexpr int64_t QUIETO_US = 5 * 1000000;            // sem retidos por 5 s = rajada inicial terminou
const std::string ARQ_MAPA = std::string(CONFIG_SPIFLASH_MOUNT_POINT) + "/sinc.map";
const std::string ARQ_TAGS = std::string(CONFIG_SPIFLASH_MOUNT_POINT) + "/rfid.lst";
constexpr int ID_TAGS = -2; // mensagem da fila com a lista de tags (gravada pela tarefa sinc, que tem pilha interna)

struct Entrada {
    int local;
    uint32_t crc; // CRC do payload: retido repetido (a cada reconexão) não regrava a flash
};

struct Mensagem {
    int id_servidor;
    char *payload; // nullptr = exclusão
    int len;
    bool retido;
};

esp_mqtt_client_handle_t s_cli = nullptr;
SemaphoreHandle_t s_mutex;
QueueHandle_t s_fila;
std::map<int, Entrada> s_mapa;     // id do servidor -> cadastro local
std::set<int> s_vistos;            // ids recebidos desde a última conexão (reconciliação)
volatile bool s_conectado = false;
volatile bool s_reconciliar = false;
volatile int64_t s_ultimo_retido = 0;
std::map<int, int64_t> s_ultimo_evento; // id local (ou -1, desconhecido) -> instante do último evento

// fragmentos de uma mensagem grande (o esp-mqtt entrega em pedaços do tamanho do buffer)
std::string s_frag_topico, s_frag_dados;
std::set<std::string> s_tags; // UIDs autorizados (último retido porteiro/rfid/autorizadas)

struct Trava {
    Trava() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Trava() { xSemaphoreGive(s_mutex); }
};

void salvar_mapa()
{
    FILE *f = fopen(ARQ_MAPA.c_str(), "w");
    if (!f) {
        ESP_LOGE(TAG, "falha ao gravar %s", ARQ_MAPA.c_str());
        return;
    }
    for (const auto &[srv, e] : s_mapa) {
        fprintf(f, "%d %d %lu\n", srv, e.local, (unsigned long)e.crc);
    }
    fclose(f);
}

void carregar_tags()
{
    FILE *f = fopen(ARQ_TAGS.c_str(), "r");
    if (!f) {
        return;
    }
    char uid[32];
    while (fscanf(f, "%31s", uid) == 1) {
        s_tags.insert(uid);
    }
    fclose(f);
    ESP_LOGI(TAG, "tags RFID autorizadas (cache local): %d", (int)s_tags.size());
}

void aplicar_tags(const char *payload, int len)
{
    cJSON *j = cJSON_ParseWithLength(payload, len);
    if (!cJSON_IsArray(j)) {
        cJSON_Delete(j);
        return;
    }
    std::set<std::string> novas;
    cJSON *it;
    cJSON_ArrayForEach(it, j)
    {
        if (cJSON_IsString(it) && strlen(it->valuestring) < 32) {
            novas.insert(it->valuestring);
        }
    }
    cJSON_Delete(j);
    {
        Trava t;
        if (novas == s_tags) {
            return;
        }
        s_tags = novas;
    }
    FILE *f = fopen(ARQ_TAGS.c_str(), "w");
    if (f) {
        for (const auto &u : novas) {
            fprintf(f, "%s\n", u.c_str());
        }
        fclose(f);
    }
    ESP_LOGI(TAG, "tags RFID autorizadas atualizadas: %d", (int)novas.size());
}

void carregar_mapa()
{
    FILE *f = fopen(ARQ_MAPA.c_str(), "r");
    if (!f) {
        return;
    }
    int srv, local;
    unsigned long crc;
    while (fscanf(f, "%d %d %lu", &srv, &local, &crc) == 3) {
        s_mapa[srv] = {local, (uint32_t)crc};
    }
    fclose(f);
    ESP_LOGI(TAG, "mapa de sincronizacao: %d cadastros do servidor", (int)s_mapa.size());
}

// Sempre enfileira: quem envia é a tarefa do esp-mqtt. Publicar direto (esp_mqtt_client_publish) cifra o TLS na pilha
// de quem chama, e a tarefa do servidor HTTP não tem pilha para isso.
void enviar(const char *topico, const char *txt, bool retido)
{
    esp_mqtt_client_enqueue(s_cli, topico, txt, 0, 1, retido, true);
}

const char *motivo_reset()
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "energia";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panico";
    case ESP_RST_INT_WDT: return "watchdog_interrupcao";
    case ESP_RST_TASK_WDT: return "watchdog_tarefa";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "queda_de_tensao";
    case ESP_RST_USB: return "usb";
    default: return "outro";
    }
}

void publicar_status(bool online)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "online", online);
    if (online) {
        cJSON_AddStringToObject(j, "versao", esp_app_get_description()->version);
        cJSON_AddNumberToObject(j, "cadastros", porteiro::listar().size());
        {
            Trava t;
            cJSON_AddNumberToObject(j, "sincronizados", s_mapa.size());
        }
        esp_netif_ip_info_t ip;
        if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip) == ESP_OK) {
            char b[16];
            snprintf(b, sizeof(b), IPSTR, IP2STR(&ip.ip));
            cJSON_AddStringToObject(j, "ip", b);
        }
        cJSON_AddNumberToObject(j, "psram_livre_kb", heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
        cJSON_AddNumberToObject(j, "interna_livre_kb", heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
        cJSON_AddStringToObject(j, "reset", motivo_reset());
        cJSON_AddNumberToObject(j, "uptime_s", esp_timer_get_time() / 1000000);
    }
    char *txt = cJSON_PrintUnformatted(j);
    enviar(TOPICO_STATUS, txt, true);
    free(txt);
    cJSON_Delete(j);
}

void excluir_local(int srv)
{
    int local;
    {
        Trava t;
        auto it = s_mapa.find(srv);
        if (it == s_mapa.end()) {
            return;
        }
        local = it->second.local;
        s_mapa.erase(it);
        salvar_mapa();
    }
    porteiro::excluir(local);
    ESP_LOGI(TAG, "excluido: servidor id=%d (local %d)", srv, local);
}

void aplicar_cadastro(int srv, const char *payload, int len)
{
    cJSON *j = cJSON_ParseWithLength(payload, len);
    const cJSON *nome = cJSON_GetObjectItem(j, "nome"), *emb = cJSON_GetObjectItem(j, "emb"),
                *versao = cJSON_GetObjectItem(j, "versao_modelo");
    if (!cJSON_IsString(nome) || !cJSON_IsString(emb) || !cJSON_IsString(versao)) {
        ESP_LOGW(TAG, "cadastro %d invalido", srv);
        cJSON_Delete(j);
        return;
    }
    // CRC só do nome e do vetor: o mesmo cadastro republicado (reconexão, reinício do servidor) não regrava a flash
    uint32_t crc = esp_rom_crc32_le(0, (const uint8_t *)nome->valuestring, strlen(nome->valuestring));
    crc = esp_rom_crc32_le(crc, (const uint8_t *)emb->valuestring, strlen(emb->valuestring));
    {
        Trava t;
        auto it = s_mapa.find(srv);
        if (it != s_mapa.end() && it->second.crc == crc && porteiro::existe(it->second.local)) {
            cJSON_Delete(j);
            return;
        }
    }
    // cadastro que nasceu aqui (página deste nó): já está na galeria, só falta ligar ao id do servidor
    const cJSON *origem = cJSON_GetObjectItem(j, "origem_no"), *id_local = cJSON_GetObjectItem(j, "id_local");
    if (cJSON_IsString(origem) && strcmp(origem->valuestring, NO) == 0 && cJSON_IsNumber(id_local) &&
        porteiro::existe(id_local->valueint) && sinc_id_servidor(id_local->valueint) < 0) {
        {
            Trava t;
            s_mapa[srv] = {id_local->valueint, crc};
            salvar_mapa();
        }
        ESP_LOGI(TAG, "cadastro local %d confirmado pelo servidor como id=%d", id_local->valueint, srv);
        cJSON_Delete(j);
        return;
    }
    if (strncmp(versao->valuestring, PREFIXO_MODELO, strlen(PREFIXO_MODELO)) != 0) {
        ESP_LOGW(TAG, "cadastro %d recusado: modelo %s incompativel", srv, versao->valuestring);
        cJSON_Delete(j);
        return;
    }
    float v[DIM];
    size_t olen = 0;
    int r = mbedtls_base64_decode((unsigned char *)v, sizeof(v), &olen, (const unsigned char *)emb->valuestring,
                                  strlen(emb->valuestring));
    std::string n = nome->valuestring;
    cJSON_Delete(j);
    if (r != 0 || olen != sizeof(v)) {
        ESP_LOGW(TAG, "cadastro %d: embedding com %u bytes", srv, (unsigned)olen);
        return;
    }
    float norma = 0;
    for (float x : v) {
        norma += x * x;
    }
    norma = sqrtf(norma);
    for (float &x : v) {
        x /= norma;
    }
    excluir_local(srv); // atualização: troca o cadastro antigo pelo novo
    int local = -1;
    std::string erro;
    if (porteiro::cadastrar_embedding(v, n, local, erro) != ESP_OK) {
        ESP_LOGE(TAG, "cadastro %d (%s) falhou: %s", srv, n.c_str(), erro.c_str());
        return;
    }
    {
        Trava t;
        s_mapa[srv] = {local, crc};
        salvar_mapa();
    }
    ESP_LOGI(TAG, "sincronizado: servidor id=%d -> local %d (%s)", srv, local, n.c_str());
}

void reconciliar()
{
    std::vector<int> sobra;
    {
        Trava t;
        for (const auto &[srv, e] : s_mapa) {
            if (!s_vistos.count(srv)) {
                sobra.push_back(srv);
            }
        }
    }
    for (int srv : sobra) {
        ESP_LOGI(TAG, "reconciliacao: id=%d nao existe mais no servidor", srv);
        excluir_local(srv);
    }
    publicar_status(true);
}

void tarefa(void *)
{
    Mensagem m;
    while (true) {
        if (xQueueReceive(s_fila, &m, pdMS_TO_TICKS(1000)) == pdTRUE) {
            if (m.id_servidor == ID_TAGS) {
                aplicar_tags(m.payload ? m.payload : "[]", m.payload ? m.len : 2);
                heap_caps_free(m.payload);
            } else if (m.payload) {
                aplicar_cadastro(m.id_servidor, m.payload, m.len);
                heap_caps_free(m.payload);
            } else {
                excluir_local(m.id_servidor);
            }
            continue;
        }
        // fila vazia: terminou a rajada de retidos da conexão?
        if (s_reconciliar && esp_timer_get_time() - s_ultimo_retido > QUIETO_US) {
            s_reconciliar = false;
            reconciliar();
        }
    }
}

void receber(const std::string &topico, const char *dados, int len, bool retido)
{
    if (topico == "porteiro/rfid/decisao") {
        cJSON *j = cJSON_ParseWithLength(dados, len);
        cJSON *uid = cJSON_GetObjectItem(j, "uid"), *res = cJSON_GetObjectItem(j, "resultado");
        if (cJSON_IsString(uid) && cJSON_IsString(res)) {
            lora_rfid_decisao(uid->valuestring, strcmp(res->valuestring, "liberado") == 0);
        }
        cJSON_Delete(j);
        return;
    }
    if (topico == "porteiro/rfid/autorizadas") {
        Mensagem m = {ID_TAGS, nullptr, len, retido};
        if (len > 0) {
            m.payload = (char *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
            if (!m.payload) {
                return;
            }
            memcpy(m.payload, dados, len);
        }
        if (xQueueSend(s_fila, &m, pdMS_TO_TICKS(1000)) != pdTRUE) {
            heap_caps_free(m.payload);
        }
        return;
    }
    if (topico == "porteiro/porta/comando") {
        if (!retido && len == 5 && memcmp(dados, "ABRIR", 5) == 0) {
            lora_abrir(LoraMotivo::Servidor);
        }
        return;
    }
    const char *pre = "porteiro/cadastros/";
    if (topico.rfind(pre, 0) != 0) {
        return;
    }
    int srv = atoi(topico.c_str() + strlen(pre));
    if (srv <= 0) {
        return;
    }
    Mensagem m = {srv, nullptr, len, retido};
    if (len > 0) {
        m.payload = (char *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
        if (!m.payload) {
            return;
        }
        memcpy(m.payload, dados, len);
        Trava t;
        s_vistos.insert(srv);
    }
    if (retido) {
        s_ultimo_retido = esp_timer_get_time();
    }
    if (xQueueSend(s_fila, &m, pdMS_TO_TICKS(1000)) != pdTRUE) {
        heap_caps_free(m.payload);
    }
}

void ao_evento(void *, esp_event_base_t, int32_t id, void *dados)
{
    auto *e = (esp_mqtt_event_handle_t)dados;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        s_conectado = true;
        {
            Trava t;
            s_vistos.clear();
        }
        s_ultimo_retido = esp_timer_get_time();
        s_reconciliar = true;
        esp_mqtt_client_subscribe(s_cli, "porteiro/cadastros/+", 1);
        esp_mqtt_client_subscribe(s_cli, "porteiro/porta/comando", 1);
        esp_mqtt_client_subscribe(s_cli, "porteiro/rfid/decisao", 1);
        esp_mqtt_client_subscribe(s_cli, "porteiro/rfid/autorizadas", 1);
        publicar_status(true);
        ESP_LOGI(TAG, "conectado ao broker");
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        s_conectado = false;
        s_reconciliar = false; // rajada incompleta: não reconcilia (evita apagar cadastros por engano)
        ESP_LOGW(TAG, "desconectado do broker");
        break;
    case MQTT_EVENT_DATA:
        if (e->current_data_offset == 0) {
            s_frag_topico.assign(e->topic, e->topic_len);
            s_frag_dados.clear();
        }
        s_frag_dados.append(e->data, e->data_len);
        if (e->current_data_offset + e->data_len >= e->total_data_len) {
            receber(s_frag_topico, s_frag_dados.data(), s_frag_dados.size(), e->retain);
            s_frag_dados.clear();
            s_frag_dados.shrink_to_fit();
        }
        break;
    case MQTT_EVENT_ERROR:
        if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
            ESP_LOGW(TAG, "erro de transporte: tls=0x%x sock=%d", (int)e->error_handle->esp_tls_last_esp_err,
                     e->error_handle->esp_transport_sock_errno);
        } else if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
            ESP_LOGE(TAG, "broker recusou a conexao (%d): usuario/senha?", e->error_handle->connect_return_code);
        }
        break;
    default:
        break;
    }
}

} // namespace

void sinc_start()
{
    s_mutex = xSemaphoreCreateMutex();
    s_fila = xQueueCreate(64, sizeof(Mensagem));
    carregar_mapa();
    carregar_tags();
    // pilha na RAM interna: a tarefa grava na flash (galeria e sinc.map), e com o cache desligado durante a escrita
    // uma pilha na PSRAM fica inacessível
    xTaskCreatePinnedToCore(tarefa, "sinc", 6144, nullptr, 4, nullptr, 0);

    static const char *lwt = "{\"online\":false}";
    esp_mqtt_client_config_t cfg = {};
    cfg.broker.address.uri = MQTT_URI;
    cfg.broker.verification.certificate = mqtt_ca_pem_start;
    cfg.credentials.username = MQTT_USUARIO;
    cfg.credentials.client_id = NO;
    cfg.credentials.authentication.password = MQTT_SENHA;
    cfg.session.last_will.topic = TOPICO_STATUS;
    cfg.session.last_will.msg = lwt;
    cfg.session.last_will.qos = 1;
    cfg.session.last_will.retain = 1;
    cfg.session.keepalive = 30;
    cfg.buffer.size = 4096; // um cadastro tem ~2,8 KB (512 floats em base64)
    cfg.task.stack_size = 8192;
    s_cli = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(s_cli, MQTT_EVENT_ANY, ao_evento, nullptr);
    esp_mqtt_client_start(s_cli);
    ESP_LOGI(TAG, "cliente MQTT iniciado: %s", MQTT_URI);
}

bool sinc_conectado()
{
    return s_conectado;
}

int sinc_id_servidor(int id_local)
{
    if (!s_mutex) {
        return -1;
    }
    Trava t;
    for (const auto &[srv, e] : s_mapa) {
        if (e.local == id_local) {
            return srv;
        }
    }
    return -1;
}

void sinc_publicar_cadastro_local(int id_local, const std::string &nome, const float *emb, const uint8_t *jpeg,
                                  size_t len)
{
    if (!s_cli) {
        return; // sem rede do servidor (só o AP próprio): o cadastro fica só local
    }
    size_t n_emb = 0, n_foto = 0;
    mbedtls_base64_encode(nullptr, 0, &n_emb, (const unsigned char *)emb, DIM * sizeof(float));
    mbedtls_base64_encode(nullptr, 0, &n_foto, jpeg, len);
    auto *b_emb = (unsigned char *)heap_caps_malloc(n_emb, MALLOC_CAP_SPIRAM);
    auto *b_foto = (unsigned char *)heap_caps_malloc(n_foto, MALLOC_CAP_SPIRAM);
    if (b_emb && b_foto && mbedtls_base64_encode(b_emb, n_emb, &n_emb, (const unsigned char *)emb, DIM * 4) == 0 &&
        mbedtls_base64_encode(b_foto, n_foto, &n_foto, jpeg, len) == 0) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "nome", nome.c_str());
        cJSON_AddStringToObject(j, "no", NO);
        cJSON_AddNumberToObject(j, "id_local", id_local);
        cJSON_AddBoolToObject(j, "consentimento", true); // o POST /api/cadastro só chega aqui com consentimento=1
        cJSON_AddStringToObject(j, "emb", (const char *)b_emb);
        cJSON_AddStringToObject(j, "foto", (const char *)b_foto);
        char *txt = cJSON_PrintUnformatted(j);
        cJSON_Delete(j);
        if (txt) {
            enviar("porteiro/cadastros/novo", txt, false);
            ESP_LOGI(TAG, "cadastro local %d (%s) enviado ao servidor (%u B)", id_local, nome.c_str(),
                     (unsigned)strlen(txt));
            free(txt);
        }
    }
    heap_caps_free(b_emb);
    heap_caps_free(b_foto);
}

void sinc_publicar_consulta(const ConsultaResultado &r)
{
    if (!s_conectado) {
        return;
    }
    int64_t agora = esp_timer_get_time();
    for (const auto &f : r.rostos) {
        int chave = f.reconhecido ? f.id : -1;
        {
            Trava t;
            auto it = s_ultimo_evento.find(chave);
            if (it != s_ultimo_evento.end() && agora - it->second < SINC_INTERVALO_EVENTO_S * 1000000LL) {
                continue;
            }
            s_ultimo_evento[chave] = agora;
        }
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "metodo", "face");
        cJSON_AddStringToObject(j, "no", NO);
        int srv = f.reconhecido ? sinc_id_servidor(f.id) : -1;
        if (srv > 0) {
            cJSON_AddNumberToObject(j, "pessoa_id", srv);
        } else {
            cJSON_AddNullToObject(j, "pessoa_id");
        }
        if (f.reconhecido) {
            cJSON_AddStringToObject(j, "nome", f.nome.c_str()); // informativo (cadastro só local não tem pessoa_id)
        }
        cJSON_AddStringToObject(j, "resultado", f.reconhecido ? "liberado" : "negado");
        cJSON_AddNumberToObject(j, "similaridade", f.similaridade);
        cJSON_AddNumberToObject(j, "num_pessoas", r.pessoas.size());
        cJSON_AddNumberToObject(j, "latencia_ms", r.tempos.total_ms);
        char *txt = cJSON_PrintUnformatted(j);
        enviar("porteiro/eventos", txt, false);
        free(txt);
        cJSON_Delete(j);
    }
}

void sinc_publicar_porta(const char *json)
{
    if (s_conectado) {
        enviar("porteiro/porta/status", json, true);
    }
}

void sinc_publicar_rfid(const std::string &uid)
{
    char txt[96];
    snprintf(txt, sizeof(txt), "{\"uid\":\"%s\",\"no\":\"porta\"}", uid.c_str());
    enviar("porteiro/rfid/leitura", txt, false);
}

bool sinc_tag_autorizada(const std::string &uid)
{
    if (!s_mutex) {
        return false;
    }
    Trava t;
    return s_tags.count(uid) > 0;
}
