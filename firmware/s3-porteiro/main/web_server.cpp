#include "web_server.hpp"

#include "cJSON.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "contexto.hpp"
#include "porteiro.hpp"
#include "sinc_mqtt.hpp"
#include "lora_porta.hpp"
#include "secrets.h"
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static const char *TAG = "web";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
// Certificado autoassinado do HTTPS (tools/gerar_certificado.sh): a câmera ao vivo do navegador exige HTTPS.
extern const unsigned char servercert_start[] asm("_binary_servercert_pem_start");
extern const unsigned char servercert_end[] asm("_binary_servercert_pem_end");
extern const unsigned char prvtkey_start[] asm("_binary_prvtkey_pem_start");
extern const unsigned char prvtkey_end[] asm("_binary_prvtkey_pem_end");

namespace {

constexpr size_t MAX_UPLOAD = CONFIG_PORTEIRO_MAX_UPLOAD_KB * 1024;

// ---------- utilitários ----------

esp_err_t enviar_json(httpd_req_t *req, cJSON *json, const char *status = "200 OK")
{
    char *txt = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    esp_err_t ret = httpd_resp_sendstr(req, txt);
    free(txt);
    return ret;
}

esp_err_t erro_json(httpd_req_t *req, const char *status, const char *msg)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "erro", msg);
    return enviar_json(req, j, status);
}

bool autorizado(httpd_req_t *req)
{
    char token[64] = {0};
    return httpd_req_get_hdr_value_str(req, "X-Admin-Token", token, sizeof(token)) == ESP_OK &&
        strcmp(token, ADMIN_TOKEN) == 0;
}

std::string url_decode(const char *s)
{
    std::string out;
    for (; *s; s++) {
        if (*s == '+') {
            out += ' ';
        } else if (*s == '%' && s[1] && s[2]) {
            char hex[3] = {s[1], s[2], 0};
            out += (char)strtol(hex, nullptr, 16);
            s += 2;
        } else {
            out += *s;
        }
    }
    return out;
}

// Lê um parâmetro da query string (já decodificado). Retorna false se ausente.
bool query_param(httpd_req_t *req, const char *chave, std::string &valor)
{
    size_t len = httpd_req_get_url_query_len(req);
    if (len == 0) {
        return false;
    }
    std::string q(len + 1, '\0');
    char bruto[128] = {0};
    if (httpd_req_get_url_query_str(req, q.data(), q.size()) != ESP_OK ||
        httpd_query_key_value(q.c_str(), chave, bruto, sizeof(bruto)) != ESP_OK) {
        return false;
    }
    valor = url_decode(bruto);
    return true;
}

// Recebe o corpo (JPEG cru) num buffer em PSRAM. Responde o erro HTTP e retorna nullptr em caso de falha.
uint8_t *receber_jpeg(httpd_req_t *req, size_t &len)
{
    len = req->content_len;
    if (len == 0) {
        erro_json(req, "400 Bad Request", "corpo vazio: envie a foto como image/jpeg");
        return nullptr;
    }
    if (len > MAX_UPLOAD) {
        erro_json(req, "413 Payload Too Large", "foto grande demais: reduza para 640 px no maior lado");
        return nullptr;
    }
    auto *buf = (uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (!buf) {
        erro_json(req, "503 Service Unavailable", "sem memoria para receber a foto");
        return nullptr;
    }
    size_t lido = 0;
    while (lido < len) {
        int r = httpd_req_recv(req, (char *)buf + lido, len - lido);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            heap_caps_free(buf);
            return nullptr; // conexão caiu: não há como responder
        }
        lido += r;
    }
    return buf;
}

cJSON *caixa_json(const Caixa &c)
{
    cJSON *j = cJSON_CreateObject();
    int box[4] = {c.x1, c.y1, c.x2, c.y2};
    cJSON_AddItemToObject(j, "box", cJSON_CreateIntArray(box, 4));
    cJSON_AddNumberToObject(j, "score", c.score);
    return j;
}

void add_memoria(cJSON *j)
{
    cJSON *m = cJSON_AddObjectToObject(j, "memoria_kb");
    cJSON_AddNumberToObject(m, "interna_livre", heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    cJSON_AddNumberToObject(m, "psram_livre", heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    cJSON_AddNumberToObject(m, "psram_maior_bloco", heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024);
}

// ---------- handlers ----------

esp_err_t get_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start);
}

// POST /api/consulta[?limiar=0.5]  corpo: image/jpeg
esp_err_t post_consulta(httpd_req_t *req)
{
    int64_t t0 = esp_timer_get_time();
    size_t len;
    uint8_t *jpeg = receber_jpeg(req, len);
    if (!jpeg) {
        return ESP_OK;
    }
    float recebimento_ms = (esp_timer_get_time() - t0) / 1000.0f;

    std::string s;
    float limiar = query_param(req, "limiar", s) ? strtof(s.c_str(), nullptr) : -1.0f;

    ConsultaResultado r;
    esp_err_t ret = porteiro::consultar(jpeg, len, limiar, r);
    heap_caps_free(jpeg);
    if (ret != ESP_OK) {
        return erro_json(req, "422 Unprocessable Entity", "nao foi possivel decodificar o JPEG");
    }

    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "largura", r.largura);
    cJSON_AddNumberToObject(j, "altura", r.altura);
    cJSON_AddNumberToObject(j, "limiar", limiar < 0 ? porteiro::limiar_padrao() : limiar);
    cJSON_AddNumberToObject(j, "num_pessoas", r.pessoas.size());
    cJSON *pessoas = cJSON_AddArrayToObject(j, "pessoas");
    for (const auto &p : r.pessoas) {
        cJSON_AddItemToArray(pessoas, caixa_json(p));
    }
    int reconhecidos = 0;
    // Regra da sala (docs/sala-de-aula.md) para cada rosto, pelo id global do servidor. Cadastro só local (sem id
    // global) ou rosto não reconhecido = "desconhecido". O primeiro liberado abre a porta direto pelo rádio.
    std::vector<Acesso> acessos;
    const RostoResultado *liberado = nullptr;
    const Acesso *decisivo = nullptr; // decisão mostrada ao aluno: a do liberado ou a do primeiro reconhecido
    cJSON *rostos = cJSON_AddArrayToObject(j, "rostos");
    acessos.reserve(r.rostos.size());
    for (const auto &f : r.rostos) {
        acessos.push_back(contexto_decidir(f.reconhecido ? sinc_id_servidor(f.id) : -1));
    }
    for (size_t i = 0; i < r.rostos.size(); i++) {
        const auto &f = r.rostos[i];
        const Acesso &a = acessos[i];
        cJSON *rj = caixa_json(f.caixa);
        cJSON_AddNumberToObject(rj, "id", f.id);
        cJSON_AddNumberToObject(rj, "similaridade", f.similaridade);
        cJSON_AddBoolToObject(rj, "reconhecido", f.reconhecido);
        if (f.reconhecido) {
            cJSON_AddStringToObject(rj, "nome", f.nome.c_str());
            reconhecidos++;
            if (a.d.liberado && !liberado) {
                liberado = &f;
                decisivo = &a;
            } else if (!decisivo) {
                decisivo = &a;
            }
        } else {
            cJSON_AddNullToObject(rj, "nome");
        }
        cJSON *aj = cJSON_AddObjectToObject(rj, "acesso");
        cJSON_AddBoolToObject(aj, "liberado", a.d.liberado);
        cJSON_AddStringToObject(aj, "motivo", a.d.motivo);
        if (a.d.turma_id >= 0) {
            cJSON_AddNumberToObject(aj, "turma_id", a.d.turma_id);
            cJSON_AddStringToObject(aj, "turma", a.d.turma_codigo.c_str());
        }
        cJSON_AddItemToArray(rostos, rj);
    }
    if (!decisivo && !acessos.empty()) {
        decisivo = &acessos[0];
    }
    cJSON *acj = cJSON_AddObjectToObject(j, "acesso");
    cJSON_AddBoolToObject(acj, "liberado", liberado != nullptr);
    if (decisivo) {
        cJSON_AddStringToObject(acj, "motivo", decisivo->d.motivo);
        if (decisivo->d.turma_id >= 0) {
            cJSON_AddNumberToObject(acj, "turma_id", decisivo->d.turma_id);
            cJSON_AddStringToObject(acj, "turma", decisivo->d.turma_codigo.c_str());
        }
        cJSON_AddBoolToObject(acj, "feriados_ok", decisivo->feriados_ok);
    } else {
        cJSON_AddNullToObject(acj, "motivo");
    }
    cJSON_AddNumberToObject(acj, "modo", contexto_modo());
    cJSON_AddNumberToObject(j, "num_rostos", r.rostos.size());
    cJSON_AddNumberToObject(j, "num_reconhecidos", reconhecidos);
    cJSON *t = cJSON_AddObjectToObject(j, "tempos_ms");
    cJSON_AddNumberToObject(t, "recebimento", recebimento_ms);
    cJSON_AddNumberToObject(t, "decode", r.tempos.decode_ms);
    cJSON_AddNumberToObject(t, "pessoas", r.tempos.pessoas_ms);
    cJSON_AddNumberToObject(t, "rostos", r.tempos.rostos_ms);
    cJSON_AddNumberToObject(t, "reconhecer", r.tempos.reconhecer_ms);
    cJSON_AddNumberToObject(t, "inferencia_total", r.tempos.total_ms);
    cJSON_AddNumberToObject(t, "requisicao_total", (esp_timer_get_time() - t0) / 1000.0f);
    cJSON_AddNumberToObject(j, "bytes_jpeg", len);
    add_memoria(j);

    if (liberado) {
        lora_abrir(LoraMotivo::Face, liberado->nome);
    }
    sinc_publicar_consulta(r, acessos);
    ESP_LOGI(TAG, "consulta %dx%d %u B: %d pessoas, %d rostos (%d reconhecidos) em %.0f ms", r.largura, r.altura,
             (unsigned)len, (int)r.pessoas.size(), (int)r.rostos.size(), reconhecidos, r.tempos.total_ms);
    return enviar_json(req, j);
}

// POST /api/cadastro?nome=Fulano  header X-Admin-Token  corpo: image/jpeg com exatamente 1 rosto
esp_err_t post_cadastro(httpd_req_t *req)
{
    if (!autorizado(req)) {
        return erro_json(req, "401 Unauthorized", "token de administrador invalido");
    }
    std::string nome;
    if (!query_param(req, "nome", nome) || nome.empty() || nome.size() > 60 || nome.find(';') != std::string::npos) {
        return erro_json(req, "400 Bad Request", "informe ?nome= (ate 60 caracteres, sem ';')");
    }
    std::string consentimento;
    if (!query_param(req, "consentimento", consentimento) || consentimento != "1") {
        // LGPD: a foto vai para o servidor central (cifrada) e o vetor biométrico fica nos dispositivos
        return erro_json(req, "400 Bad Request", "o cadastro exige o consentimento da pessoa (?consentimento=1)");
    }
    size_t len;
    uint8_t *jpeg = receber_jpeg(req, len);
    if (!jpeg) {
        return ESP_OK;
    }
    Cadastro c;
    std::string erro;
    esp_err_t ret = porteiro::cadastrar(jpeg, len, nome, c, erro);
    if (ret == ESP_OK) {
        sinc_publicar_cadastro_local(c.id, c.nome, c.emb.data(), jpeg, len);
    }
    heap_caps_free(jpeg);
    if (ret == ESP_ERR_NO_MEM) {
        return erro_json(req, "507 Insufficient Storage", erro.c_str());
    }
    if (ret != ESP_OK) {
        return erro_json(req, "422 Unprocessable Entity", erro.c_str());
    }
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "id", c.id);
    cJSON_AddStringToObject(j, "nome", c.nome.c_str());
    return enviar_json(req, j, "201 Created");
}

// POST /api/embedding  header X-Admin-Token  corpo: image/jpeg
// Devolve o embedding de cada rosto (dado biométrico: exige o token). Usado na avaliação offline de compressão.
esp_err_t post_embedding(httpd_req_t *req)
{
    if (!autorizado(req)) {
        return erro_json(req, "401 Unauthorized", "token de administrador invalido");
    }
    size_t len;
    uint8_t *jpeg = receber_jpeg(req, len);
    if (!jpeg) {
        return ESP_OK;
    }
    ExtracaoResultado r;
    esp_err_t ret = porteiro::extrair(jpeg, len, r);
    heap_caps_free(jpeg);
    if (ret != ESP_OK) {
        return erro_json(req, "422 Unprocessable Entity", "nao foi possivel decodificar o JPEG");
    }
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "largura", r.largura);
    cJSON_AddNumberToObject(j, "altura", r.altura);
    cJSON_AddNumberToObject(j, "saida_dtype", r.saida_dtype);
    cJSON_AddNumberToObject(j, "saida_expoente", r.saida_expoente);
    cJSON_AddNumberToObject(j, "tempo_ms", r.tempo_ms);
    cJSON *rostos = cJSON_AddArrayToObject(j, "rostos");
    for (const auto &f : r.rostos) {
        cJSON *rj = caixa_json(f.caixa);
        cJSON_AddItemToObject(rj, "emb", cJSON_CreateFloatArray(f.emb.data(), f.emb.size()));
        cJSON_AddItemToArray(rostos, rj);
    }
    return enviar_json(req, j);
}

// GET /api/cadastros
esp_err_t get_cadastros(httpd_req_t *req)
{
    cJSON *arr = cJSON_CreateArray();
    for (const auto &c : porteiro::listar()) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "id", c.id);
        cJSON_AddStringToObject(j, "nome", c.nome.c_str());
        cJSON_AddItemToArray(arr, j);
    }
    return enviar_json(req, arr);
}

// POST /api/porta/abrir   header X-Admin-Token: aciona a porta pelo rádio (teste do enlace, sem reconhecimento)
esp_err_t post_porta_abrir(httpd_req_t *req)
{
    if (!autorizado(req)) {
        return erro_json(req, "401 Unauthorized", "token de administrador invalido");
    }
    if (!lora_estado().ok) {
        return erro_json(req, "503 Service Unavailable", "radio LoRa nao inicializado");
    }
    lora_abrir(LoraMotivo::Teste, "pagina");
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "pedido", "enviado ao radio; resultado em /api/status (lora.ultimo_resultado)");
    return enviar_json(req, j);
}

// DELETE /api/cadastros?id=N  ou  ?todos=1   header X-Admin-Token
esp_err_t delete_cadastros(httpd_req_t *req)
{
    if (!autorizado(req)) {
        return erro_json(req, "401 Unauthorized", "token de administrador invalido");
    }
    std::string v;
    esp_err_t ret;
    if (query_param(req, "todos", v) && v == "1") {
        ret = porteiro::excluir_todos();
    } else if (query_param(req, "id", v)) {
        ret = porteiro::excluir(atoi(v.c_str()));
    } else {
        return erro_json(req, "400 Bad Request", "informe ?id=N ou ?todos=1");
    }
    if (ret == ESP_ERR_NOT_FOUND) {
        return erro_json(req, "404 Not Found", "id inexistente");
    }
    if (ret != ESP_OK) {
        return erro_json(req, "500 Internal Server Error", "falha ao excluir");
    }
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, nullptr, 0);
}

// GET /api/status
esp_err_t get_status(httpd_req_t *req)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "uptime_s", esp_timer_get_time() / 1000000);
    cJSON_AddNumberToObject(j, "cadastros", porteiro::listar().size());
    cJSON_AddNumberToObject(j, "limiar_padrao", porteiro::limiar_padrao());
    cJSON_AddNumberToObject(j, "max_upload_kb", CONFIG_PORTEIRO_MAX_UPLOAD_KB);
    add_memoria(j);
    contexto_status(j); // relogio_ok, hora, modo, politica, feriados
    LoraEstado l = lora_estado();
    cJSON *lj = cJSON_AddObjectToObject(j, "lora");
    char v[12];
    snprintf(v, sizeof(v), "0x%02x", (unsigned)(l.versao < 0 ? 0 : l.versao & 0xff));
    cJSON_AddStringToObject(lj, "versao", v);
    cJSON_AddBoolToObject(lj, "ok", l.ok);
    cJSON_AddNumberToObject(lj, "enviados", l.enviados);
    cJSON_AddNumberToObject(lj, "recebidos", l.recebidos);
    cJSON_AddStringToObject(lj, "ultimo", l.ultimo.c_str());
    cJSON_AddNumberToObject(lj, "rssi_dbm", l.rssi);
    cJSON_AddNumberToObject(lj, "snr_db", l.snr);
    cJSON_AddNumberToObject(lj, "segundos_desde_ultimo", l.segundos_desde_ultimo);
    cJSON_AddStringToObject(lj, "pinos", l.pinos.c_str());
    cJSON_AddStringToObject(lj, "continuidade", l.continuidade.c_str());
    cJSON_AddStringToObject(lj, "sonda", l.sonda.c_str());
    cJSON_AddNumberToObject(lj, "rejeitados", l.rejeitados);
    cJSON_AddNumberToObject(lj, "repetidos", l.repetidos);
    cJSON_AddNumberToObject(lj, "eco_antigo", l.eco_antigo);
    cJSON *pj = cJSON_AddObjectToObject(lj, "porta");
    cJSON_AddBoolToObject(pj, "online", l.porta_online);
    cJSON_AddBoolToObject(pj, "aberta", l.porta_aberta);
    cJSON_AddNumberToObject(pj, "rssi_no", l.porta_rssi_no);
    cJSON_AddNumberToObject(pj, "aberturas", l.porta_aberturas);
    cJSON_AddNumberToObject(pj, "uptime_s", l.porta_uptime_s);
    cJSON_AddNumberToObject(pj, "comandos", l.comandos);
    cJSON_AddNumberToObject(pj, "confirmados", l.confirmados);
    cJSON_AddNumberToObject(pj, "sem_resposta", l.sem_resposta);
    cJSON_AddNumberToObject(pj, "ignorados", l.ignorados);
    cJSON_AddStringToObject(pj, "ultimo_comando", l.ultimo_comando.c_str());
    cJSON_AddStringToObject(pj, "ultimo_resultado", l.ultimo_resultado.c_str());
    cJSON_AddNumberToObject(pj, "latencia_ms", l.ultima_latencia_ms);
    cJSON_AddNumberToObject(pj, "tentativas", l.ultimas_tentativas);
    cJSON *rj = cJSON_AddObjectToObject(lj, "rfid");
    cJSON_AddNumberToObject(rj, "lidas", l.rfid_lidas);
    cJSON_AddNumberToObject(rj, "negadas", l.rfid_negadas);
    cJSON_AddNumberToObject(rj, "decididas_localmente", l.rfid_locais);
    cJSON_AddStringToObject(rj, "ultimo_uid", l.rfid_ultimo_uid.c_str());
    cJSON_AddStringToObject(rj, "ultima_decisao", l.rfid_ultima_decisao.c_str());
    cJSON *bj = cJSON_AddObjectToObject(lj, "barreira");
    cJSON_AddNumberToObject(bj, "recebidos", l.barreira_recebidos);
    static const char *const ESTADOS[] = {"livre", "cortado", "falha"};
    if (l.barreira_estado >= 0 && l.barreira_estado <= 2) {
        cJSON_AddStringToObject(bj, "estado", ESTADOS[l.barreira_estado]);
    } else {
        cJSON_AddNullToObject(bj, "estado");
    }
    cJSON_AddNumberToObject(bj, "luz_mv", l.barreira_luz_mv);
    cJSON_AddNumberToObject(bj, "contraste_mv", l.barreira_contraste_mv);
    cJSON_AddNumberToObject(bj, "cortes", l.barreira_cortes);
    cJSON_AddNumberToObject(bj, "ultimo_ms", l.barreira_ultimo_ms);
    cJSON_AddNumberToObject(bj, "rssi_dbm", l.barreira_rssi);
    cJSON_AddNumberToObject(bj, "uptime_s", l.barreira_uptime_s);
    cJSON_AddNumberToObject(pj, "passagens", l.porta_passagens);
    cJSON_AddNumberToObject(pj, "modo_aplicado", l.porta_modo);
    cJSON_AddNumberToObject(pj, "modos_enviados", l.modos_enviados);
    return enviar_json(req, j);
}

} // namespace

static esp_err_t registrar_rotas(httpd_handle_t server)
{
    const httpd_uri_t rotas[] = {
        {.uri = "/", .method = HTTP_GET, .handler = get_index, .user_ctx = nullptr},
        {.uri = "/api/consulta", .method = HTTP_POST, .handler = post_consulta, .user_ctx = nullptr},
        {.uri = "/api/cadastro", .method = HTTP_POST, .handler = post_cadastro, .user_ctx = nullptr},
        {.uri = "/api/embedding", .method = HTTP_POST, .handler = post_embedding, .user_ctx = nullptr},
        {.uri = "/api/cadastros", .method = HTTP_GET, .handler = get_cadastros, .user_ctx = nullptr},
        {.uri = "/api/cadastros", .method = HTTP_DELETE, .handler = delete_cadastros, .user_ctx = nullptr},
        {.uri = "/api/status", .method = HTTP_GET, .handler = get_status, .user_ctx = nullptr},
        {.uri = "/api/porta/abrir", .method = HTTP_POST, .handler = post_porta_abrir, .user_ctx = nullptr},
    };
    for (const auto &r : rotas) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &r), TAG, "falha ao registrar %s", r.uri);
    }
    return ESP_OK;
}

esp_err_t web_server_start()
{
    // HTTP (porta 80): página e API, como antes.
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 8;
    cfg.max_open_sockets = 4;
    cfg.recv_wait_timeout = 10;
    cfg.send_wait_timeout = 10;
    cfg.lru_purge_enable = true;
    httpd_handle_t server = nullptr;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &cfg), TAG, "falha ao iniciar o httpd");
    ESP_RETURN_ON_ERROR(registrar_rotas(server), TAG, "rotas HTTP");
    ESP_LOGI(TAG, "servidor HTTP no ar (upload max %d KB)", CONFIG_PORTEIRO_MAX_UPLOAD_KB);

    // HTTPS (porta 443): mesma página e API. Necessário para a aba "Porteiro" (câmera ao vivo via getUserMedia).
    // O TLS aloca na PSRAM (CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC) para não apertar a RAM interna.
    httpd_ssl_config_t scfg = HTTPD_SSL_CONFIG_DEFAULT();
    scfg.httpd.stack_size = 10240;
    scfg.httpd.max_uri_handlers = 8;
    scfg.httpd.max_open_sockets = 3;
    scfg.httpd.recv_wait_timeout = 10;
    scfg.httpd.send_wait_timeout = 10;
    scfg.httpd.lru_purge_enable = true;
    scfg.httpd.ctrl_port = 32769; // diferente do servidor HTTP
    scfg.servercert = servercert_start;
    scfg.servercert_len = servercert_end - servercert_start;
    scfg.prvtkey_pem = prvtkey_start;
    scfg.prvtkey_len = prvtkey_end - prvtkey_start;
    httpd_handle_t sserver = nullptr;
    if (httpd_ssl_start(&sserver, &scfg) == ESP_OK) {
        registrar_rotas(sserver);
        ESP_LOGI(TAG, "servidor HTTPS no ar (porta 443, certificado autoassinado)");
    } else {
        ESP_LOGW(TAG, "falha ao iniciar o HTTPS: a aba Porteiro (camera ao vivo) nao vai funcionar");
    }
    return ESP_OK;
}
