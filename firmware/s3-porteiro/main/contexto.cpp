#include "contexto.hpp"

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lora_porta.hpp"
#include "nvs.h"
#include "sinc_mqtt.hpp"
#include <cstdio>
#include <cstring>
#include <ctime>
#include <set>

static const char *TAG = "contexto";

namespace {

constexpr const char *TOPICO_POLITICA = "porteiro/politica";
constexpr const char *TOPICO_CONFIG = "porteiro/contexto/config";
constexpr const char *TOPICO_FERIADOS = "porteiro/contexto/feriados";
constexpr const char *NVS_NS = "contexto";
constexpr size_t MAX_POLITICA = 16 * 1024;
constexpr size_t MAX_RESPOSTA = 16 * 1024; // BrasilAPI: ~2-3 KB
constexpr int64_t DIA_US = 24LL * 3600 * 1000000;
constexpr int64_t RETENTAR_US = 10LL * 60 * 1000000;
constexpr int64_t MODO_REENVIO_US = 60LL * 1000000;
constexpr int64_t MODO_CALCULO_US = 5LL * 1000000;
const std::string ARQ_POLITICA = std::string(CONFIG_SPIFLASH_MOUNT_POINT) + "/politica.json";
const std::string ARQ_POLITICA_TMP = std::string(CONFIG_SPIFLASH_MOUNT_POINT) + "/politica.tmp";

enum class Tipo { Politica, Config, MqttConectou, Relogio };

struct Mensagem {
    Tipo tipo;
    char *dados; // PSRAM; nullptr nos avisos
    int len;
};

SemaphoreHandle_t s_mutex;
QueueHandle_t s_fila;

// estado protegido por s_mutex
politica::Politica s_pol;
bool s_tem_politica = false;
uint32_t s_crc_politica = 0;
std::string s_origem_politica = "nenhuma"; // "flash" ou "mqtt"
std::set<std::string> s_feriados;
int s_feriados_ano = 0;           // ano da lista em vigor (0 = nenhuma)
std::string s_feriados_url;       // URL configurada (com {ano})
std::string s_feriados_pub;       // último JSON publicado em porteiro/contexto/feriados
std::string s_feriados_erro;
long long s_feriados_consulta = 0; // epoch da última tentativa
bool s_feriados_ultima_ok = false;
volatile bool s_relogio_ok = false;
volatile bool s_rede_ok = false;
volatile int s_modo = 2;

struct Trava {
    Trava() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Trava() { xSemaphoreGive(s_mutex); }
};

int ano_atual()
{
    time_t t = time(nullptr);
    struct tm tm;
    localtime_r(&t, &tm);
    return tm.tm_year + 1900;
}

politica::Instante agora()
{
    time_t t = time(nullptr);
    struct tm tm;
    localtime_r(&t, &tm);
    char d[16];
    strftime(d, sizeof(d), "%Y-%m-%d", &tm);
    politica::Instante i;
    i.data = d;
    i.dia_semana = tm.tm_wday;
    i.minuto = tm.tm_hour * 60 + tm.tm_min;
    return i;
}

// Monta o contexto da regra; chamar com s_mutex.
politica::Contexto contexto_atual(bool &feriados_ok)
{
    politica::Contexto c;
    c.relogio_ok = s_relogio_ok;
    c.tem_politica = s_tem_politica;
    if (c.relogio_ok) {
        c.agora = agora();
    }
    feriados_ok = c.relogio_ok && s_feriados_ano == ano_atual();
    c.feriados = feriados_ok ? &s_feriados : nullptr; // sem lista do ano: o dia não é feriado (falha segura do doc)
    return c;
}

// ---------- NVS (URL e cache de feriados) ----------

std::string nvs_ler(const char *chave)
{
    nvs_handle_t h;
    std::string r;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return r;
    }
    size_t n = 0;
    if (nvs_get_blob(h, chave, nullptr, &n) == ESP_OK && n > 0) {
        r.resize(n);
        if (nvs_get_blob(h, chave, r.data(), &n) != ESP_OK) {
            r.clear();
        }
    }
    nvs_close(h);
    return r;
}

void nvs_gravar(const char *chave, const std::string &v)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (nvs_set_blob(h, chave, v.data(), v.size()) != ESP_OK || nvs_commit(h) != ESP_OK) {
        ESP_LOGW(TAG, "falha ao gravar %s na NVS", chave);
    }
    nvs_close(h);
}

// Lista compacta guardada na NVS: {"ano":2026,"datas":["2026-01-01",...]} (só as datas; os nomes vão no retido).
void gravar_cache_feriados(int ano, const std::set<std::string> &datas)
{
    std::string s = "{\"ano\":" + std::to_string(ano) + ",\"datas\":[";
    bool primeiro = true;
    for (const auto &d : datas) {
        s += (primeiro ? "\"" : ",\"") + d + "\"";
        primeiro = false;
    }
    s += "]}";
    nvs_gravar("feriados", s);
}

void carregar_cache_feriados()
{
    std::string s = nvs_ler("feriados");
    cJSON *j = cJSON_ParseWithLength(s.data(), s.size());
    const cJSON *ano = cJSON_GetObjectItem(j, "ano"), *datas = cJSON_GetObjectItem(j, "datas"), *it;
    if (cJSON_IsNumber(ano) && cJSON_IsArray(datas)) {
        Trava t;
        s_feriados.clear();
        cJSON_ArrayForEach(it, datas)
        {
            if (cJSON_IsString(it)) {
                s_feriados.insert(it->valuestring);
            }
        }
        s_feriados_ano = ano->valueint;
        ESP_LOGI(TAG, "feriados de %d no cache da NVS: %d", s_feriados_ano, (int)s_feriados.size());
    }
    cJSON_Delete(j);
    std::string url = nvs_ler("url");
    Trava t;
    s_feriados_url = url.empty() ? CONFIG_PORTEIRO_FERIADOS_URL : url;
}

// ---------- política ----------

bool aplicar_politica(const char *dados, size_t len, bool da_flash)
{
    if (len == 0) {
        ESP_LOGW(TAG, "politica vazia ignorada: continua a anterior");
        return false;
    }
    if (len > MAX_POLITICA) {
        ESP_LOGW(TAG, "politica com %u B recusada (max %u)", (unsigned)len, (unsigned)MAX_POLITICA);
        return false;
    }
    uint32_t crc = esp_rom_crc32_le(0, (const uint8_t *)dados, len);
    {
        Trava t;
        if (s_tem_politica && crc == s_crc_politica) {
            return false; // retido repetido (reconexão): nada a fazer
        }
    }
    politica::Politica p;
    std::string erro;
    if (!politica::interpretar(dados, len, p, erro)) {
        ESP_LOGW(TAG, "politica invalida (%s): continua a anterior", erro.c_str());
        return false;
    }
    int versao = p.versao, turmas = p.turmas.size(), tags = p.tags.size();
    {
        Trava t;
        s_pol = std::move(p);
        s_tem_politica = true;
        s_crc_politica = crc;
        s_origem_politica = da_flash ? "flash" : "mqtt";
    }
    ESP_LOGI(TAG, "politica v%d (%s): %d turmas, %d tags, %u B", versao, da_flash ? "flash" : "mqtt", turmas, tags,
             (unsigned)len);
    if (!da_flash) {
        FILE *f = fopen(ARQ_POLITICA_TMP.c_str(), "w");
        bool ok = f && fwrite(dados, 1, len, f) == len;
        if (f) {
            ok = fclose(f) == 0 && ok;
        }
        if (ok) {
            remove(ARQ_POLITICA.c_str());
            ok = rename(ARQ_POLITICA_TMP.c_str(), ARQ_POLITICA.c_str()) == 0;
        }
        if (!ok) {
            ESP_LOGE(TAG, "falha ao gravar %s", ARQ_POLITICA.c_str());
        }
    }
    return true;
}

void carregar_politica()
{
    for (const std::string &arq : {ARQ_POLITICA, ARQ_POLITICA_TMP}) { // .tmp: queda entre o remove e o rename
        FILE *f = fopen(arq.c_str(), "r");
        if (!f) {
            continue;
        }
        auto *buf = (char *)heap_caps_malloc(MAX_POLITICA, MALLOC_CAP_SPIRAM);
        size_t n = buf ? fread(buf, 1, MAX_POLITICA, f) : 0;
        fclose(f);
        bool ok = n > 0 && aplicar_politica(buf, n, true);
        heap_caps_free(buf);
        if (ok) {
            return;
        }
    }
    ESP_LOGW(TAG, "nenhuma politica guardada: so a regra dos livres (vazia) ate receber porteiro/politica");
}

// ---------- feriados (cliente HTTP) ----------

struct Corpo {
    std::string dados;
    bool estourou = false;
};

esp_err_t ao_http(esp_http_client_event_t *e)
{
    auto *c = (Corpo *)e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA) {
        if (c->dados.size() + e->data_len > MAX_RESPOSTA) {
            c->estourou = true;
        } else {
            c->dados.append((const char *)e->data, e->data_len);
        }
    }
    return ESP_OK;
}

std::string url_do_ano(std::string url, int ano)
{
    size_t p = url.find("{ano}");
    if (p != std::string::npos) {
        url.replace(p, 5, std::to_string(ano));
    }
    return url;
}

// Aceita uma lista [{date,name},...] (BrasilAPI) ou {"feriados":[...]}. Só as datas do ano pedido.
bool interpretar_feriados(const std::string &corpo, int ano, cJSON *saida, std::set<std::string> &datas,
                          std::string &erro)
{
    cJSON *j = cJSON_ParseWithLength(corpo.data(), corpo.size());
    const cJSON *lista = cJSON_IsArray(j) ? j : cJSON_GetObjectItem(j, "feriados"), *it;
    if (!cJSON_IsArray(lista)) {
        erro = "resposta nao e uma lista de feriados";
        cJSON_Delete(j);
        return false;
    }
    char pre[16];
    snprintf(pre, sizeof(pre), "%04d-", ano);
    cJSON_ArrayForEach(it, lista)
    {
        const cJSON *d = cJSON_GetObjectItem(it, "date"), *n = cJSON_GetObjectItem(it, "name");
        if (!cJSON_IsString(d) || strlen(d->valuestring) != 10 || strncmp(d->valuestring, pre, 5) != 0) {
            continue;
        }
        datas.insert(d->valuestring);
        cJSON *f = cJSON_CreateObject();
        cJSON_AddStringToObject(f, "date", d->valuestring);
        cJSON_AddStringToObject(f, "name", cJSON_IsString(n) ? n->valuestring : "");
        cJSON_AddItemToArray(saida, f);
    }
    cJSON_Delete(j);
    if (datas.empty()) {
        erro = "nenhum feriado do ano na resposta";
        return false;
    }
    return true;
}

void publicar_feriados(const std::string &txt)
{
    {
        Trava t;
        s_feriados_pub = txt;
    }
    sinc_publicar_retido(TOPICO_FERIADOS, txt.c_str());
}

// Consulta a API e devolve true se obteve a lista. Publica o resultado (ok ou erro) no retido.
bool consultar_feriados()
{
    int ano = ano_atual();
    std::string modelo;
    {
        Trava t;
        modelo = s_feriados_url;
    }
    std::string url = url_do_ano(modelo, ano);
    Corpo corpo;
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.event_handler = ao_http;
    cfg.user_data = &corpo;
    cfg.timeout_ms = 10000;
    cfg.buffer_size = 2048;
    cfg.max_redirection_count = 3;
    if (url.rfind("https://", 0) == 0) {
        cfg.crt_bundle_attach = esp_crt_bundle_attach;
    }
    int64_t t0 = esp_timer_get_time();
    std::string erro;
    int status = 0;
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (!cli) {
        erro = "URL invalida";
    } else {
        esp_err_t r = esp_http_client_perform(cli);
        status = esp_http_client_get_status_code(cli);
        esp_http_client_cleanup(cli);
        if (r != ESP_OK) {
            erro = std::string("falha na conexao: ") + esp_err_to_name(r);
        } else if (status != 200) {
            erro = "HTTP " + std::to_string(status);
        } else if (corpo.estourou) {
            erro = "resposta maior que 16 KB";
        }
    }
    float ms = (esp_timer_get_time() - t0) / 1000.0f;
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "ano", ano);
    cJSON_AddStringToObject(j, "url", url.c_str());
    cJSON *lista = cJSON_CreateArray();
    std::set<std::string> datas;
    bool ok = erro.empty() && interpretar_feriados(corpo.dados, ano, lista, datas, erro);
    long long agora_s = time(nullptr);
    cJSON_AddBoolToObject(j, "ok", ok);
    cJSON_AddNumberToObject(j, "consultado_em", (double)agora_s);
    cJSON_AddNumberToObject(j, "latencia_ms", ms);
    if (ok) {
        cJSON_AddItemToObject(j, "feriados", lista);
        ESP_LOGI(TAG, "feriados %d: %d datas de %s (%u B, %.0f ms)", ano, (int)datas.size(), url.c_str(),
                 (unsigned)corpo.dados.size(), ms);
        bool mudou;
        {
            Trava t;
            mudou = datas != s_feriados || s_feriados_ano != ano;
            s_feriados = datas;
            s_feriados_ano = ano;
            s_feriados_erro.clear();
            s_feriados_ultima_ok = true;
            s_feriados_consulta = agora_s;
        }
        if (mudou) {
            gravar_cache_feriados(ano, datas);
        }
    } else {
        cJSON_Delete(lista);
        cJSON_AddStringToObject(j, "erro", erro.c_str());
        // lista em vigor (cache da NVS ou consulta anterior), para o painel ver o que o porteiro está usando
        cJSON *v = cJSON_AddArrayToObject(j, "feriados");
        bool em_cache;
        {
            Trava t;
            em_cache = s_feriados_ano == ano;
            if (em_cache) {
                for (const auto &d : s_feriados) {
                    cJSON *f = cJSON_CreateObject();
                    cJSON_AddStringToObject(f, "date", d.c_str());
                    cJSON_AddItemToArray(v, f);
                }
            }
            s_feriados_erro = erro;
            s_feriados_ultima_ok = false;
            s_feriados_consulta = agora_s;
        }
        cJSON_AddBoolToObject(j, "cache", em_cache);
        ESP_LOGW(TAG, "consulta de feriados em %s falhou: %s (%s)", url.c_str(), erro.c_str(),
                 em_cache ? "vale o cache" : "sem cache: nenhum dia tratado como feriado");
    }
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (txt) {
        publicar_feriados(txt);
        free(txt);
    }
    return ok;
}

bool aplicar_config(const char *dados, int len)
{
    cJSON *j = cJSON_ParseWithLength(dados, len);
    const cJSON *u = cJSON_GetObjectItem(j, "feriados_url");
    std::string url = cJSON_IsString(u) ? u->valuestring : "";
    cJSON_Delete(j);
    if (url.empty()) {
        return false; // sem a chave: mantém a URL atual
    }
    if ((url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) || url.size() > 256) {
        ESP_LOGW(TAG, "feriados_url recusada (precisa comecar com http:// ou https://)");
        return false;
    }
    {
        Trava t;
        if (url == s_feriados_url) {
            return false;
        }
        s_feriados_url = url;
    }
    nvs_gravar("url", url);
    ESP_LOGI(TAG, "feriados_url alterada para %s", url.c_str());
    return true;
}

// ---------- modo da sala ----------

int calcular_modo()
{
    Trava t;
    bool fok;
    politica::Contexto c = contexto_atual(fok);
    return politica::modo_sala(s_pol, c);
}

void ao_sincronizar(struct timeval *)
{
    if (!s_relogio_ok) {
        s_relogio_ok = true;
        Mensagem m = {Tipo::Relogio, nullptr, 0};
        xQueueSend(s_fila, &m, 0);
    }
}

void tarefa(void *)
{
    int64_t proxima_consulta = 0; // 0 = assim que houver relógio e rede
    int64_t ultimo_envio = 0, ultimo_calculo = 0;
    int ultimo_modo = -1;
    while (true) {
        Mensagem m;
        bool recalcular = false;
        if (xQueueReceive(s_fila, &m, pdMS_TO_TICKS(1000)) == pdTRUE) {
            switch (m.tipo) {
            case Tipo::Politica:
                recalcular = aplicar_politica(m.dados ? m.dados : "", m.len, false);
                break;
            case Tipo::Config:
                if (m.dados && aplicar_config(m.dados, m.len)) {
                    proxima_consulta = 0;
                }
                break;
            case Tipo::MqttConectou: {
                std::string txt;
                {
                    Trava t;
                    txt = s_feriados_pub;
                }
                if (!txt.empty()) {
                    sinc_publicar_retido(TOPICO_FERIADOS, txt.c_str());
                }
                break;
            }
            case Tipo::Relogio: {
                time_t t = time(nullptr);
                struct tm tm;
                localtime_r(&t, &tm);
                char b[32];
                strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S", &tm);
                ESP_LOGI(TAG, "relogio sincronizado por SNTP: %s (UTC-3)", b);
                recalcular = true;
                break;
            }
            }
            heap_caps_free(m.dados);
        }
        int64_t agora_us = esp_timer_get_time();
        if (s_relogio_ok && s_rede_ok) {
            bool ano_mudou;
            {
                Trava t;
                ano_mudou = s_feriados_ano != 0 && s_feriados_ano != ano_atual() && s_feriados_ultima_ok;
            }
            if (proxima_consulta == 0 || agora_us >= proxima_consulta || ano_mudou) {
                bool ok = consultar_feriados();
                proxima_consulta = agora_us + (ok ? DIA_US : RETENTAR_US);
                recalcular = true;
            }
        }
        if (recalcular || agora_us - ultimo_calculo >= MODO_CALCULO_US) {
            ultimo_calculo = agora_us;
            int modo = calcular_modo();
            s_modo = modo;
            if (modo != ultimo_modo || agora_us - ultimo_envio >= MODO_REENVIO_US) {
                if (modo != ultimo_modo) {
                    ESP_LOGI(TAG, "modo da sala: %d (%s)", modo,
                             modo == 1 ? "aula" : modo == 0 ? "fechada" : "falha segura");
                }
                if (lora_enviar_modo(modo)) {
                    ultimo_envio = agora_us;
                    ultimo_modo = modo;
                }
            }
        }
    }
}

} // namespace

void contexto_start()
{
    setenv("TZ", "<-03>3", 1);
    tzset();
    s_mutex = xSemaphoreCreateMutex();
    s_fila = xQueueCreate(8, sizeof(Mensagem));
    carregar_cache_feriados();
    carregar_politica();
    // pilha interna: grava na flash (política no FAT, cache na NVS); 8 KB para o handshake TLS da consulta HTTPS
    xTaskCreatePinnedToCore(tarefa, "contexto", 8192, nullptr, 3, nullptr, 0);
}

void contexto_rede_ok()
{
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(2, ESP_SNTP_SERVER_LIST("pool.ntp.org", "a.ntp.br"));
    cfg.sync_cb = ao_sincronizar;
    if (esp_netif_sntp_init(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "falha ao iniciar o SNTP");
    }
    s_rede_ok = true;
}

void contexto_receber(const std::string &topico, const char *dados, int len)
{
    if (!s_fila) {
        return;
    }
    Tipo tipo;
    if (topico == TOPICO_POLITICA) {
        tipo = Tipo::Politica;
    } else if (topico == TOPICO_CONFIG) {
        tipo = Tipo::Config;
    } else {
        return;
    }
    if (len < 0 || (size_t)len > MAX_POLITICA + 1) {
        ESP_LOGW(TAG, "%s com %d B ignorado", topico.c_str(), len);
        return;
    }
    Mensagem m = {tipo, nullptr, len};
    if (len > 0) {
        m.dados = (char *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
        if (!m.dados) {
            return;
        }
        memcpy(m.dados, dados, len);
    }
    if (xQueueSend(s_fila, &m, pdMS_TO_TICKS(1000)) != pdTRUE) {
        heap_caps_free(m.dados);
    }
}

void contexto_mqtt_conectou()
{
    if (s_fila) {
        Mensagem m = {Tipo::MqttConectou, nullptr, 0};
        xQueueSend(s_fila, &m, 0);
    }
}

bool contexto_relogio_ok()
{
    return s_relogio_ok;
}

int contexto_modo()
{
    return s_modo;
}

Acesso contexto_decidir(int pessoa_id)
{
    Acesso a;
    a.pessoa_id = pessoa_id;
    if (!s_mutex) {
        return a;
    }
    Trava t;
    politica::Contexto c = contexto_atual(a.feriados_ok);
    a.d = politica::decidir(s_pol, c, pessoa_id);
    a.ts = s_relogio_ok ? (long long)time(nullptr) : 0;
    return a;
}

Acesso contexto_decidir_tag(const std::string &uid)
{
    int pessoa = -1;
    if (s_mutex) {
        Trava t;
        auto it = s_pol.tags.find(uid);
        if (it != s_pol.tags.end()) {
            pessoa = it->second;
        }
    }
    return contexto_decidir(pessoa);
}

void contexto_status(cJSON *j)
{
    if (!s_mutex) {
        return;
    }
    cJSON_AddBoolToObject(j, "relogio_ok", s_relogio_ok);
    if (s_relogio_ok) {
        time_t t = time(nullptr);
        struct tm tm;
        localtime_r(&t, &tm);
        char b[32];
        strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%S-03:00", &tm);
        cJSON_AddStringToObject(j, "hora", b);
    } else {
        cJSON_AddNullToObject(j, "hora");
    }
    cJSON_AddNumberToObject(j, "modo", s_modo);
    Trava t;
    cJSON *p = cJSON_AddObjectToObject(j, "politica");
    cJSON_AddBoolToObject(p, "ok", s_tem_politica);
    cJSON_AddStringToObject(p, "origem", s_origem_politica.c_str());
    if (s_tem_politica) {
        cJSON_AddNumberToObject(p, "versao", s_pol.versao);
        cJSON_AddNumberToObject(p, "turmas", s_pol.turmas.size());
        cJSON_AddNumberToObject(p, "tags", s_pol.tags.size());
        cJSON_AddNumberToObject(p, "livres", s_pol.livres.size());
        cJSON_AddNumberToObject(p, "tolerancia_antes", s_pol.antes);
        cJSON_AddNumberToObject(p, "tolerancia_depois", s_pol.depois);
    }
    cJSON *f = cJSON_AddObjectToObject(j, "feriados");
    bool fok = s_relogio_ok && s_feriados_ano == ano_atual();
    cJSON_AddBoolToObject(f, "ok", fok);
    cJSON_AddNumberToObject(f, "ano", s_feriados_ano);
    cJSON_AddNumberToObject(f, "quantidade", s_feriados.size());
    cJSON_AddStringToObject(f, "url", s_feriados_url.c_str());
    cJSON_AddBoolToObject(f, "ultima_consulta_ok", s_feriados_ultima_ok);
    cJSON_AddNumberToObject(f, "consultado_em", (double)s_feriados_consulta);
    if (!s_feriados_erro.empty()) {
        cJSON_AddStringToObject(f, "erro", s_feriados_erro.c_str());
    }
}
