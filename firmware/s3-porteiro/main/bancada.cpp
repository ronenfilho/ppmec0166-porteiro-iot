#include "bancada.hpp"
#include "lora_porta.hpp"

// Bancada de compressão da galeria (avaliação offline, sem tocar na base de cadastros real).
// Mede na própria placa o custo de busca por cadastro em cada formato e confere a busca TurboQuant 4 bits
// contra o resultado do computador. Comandos chegam pelo canal USB (coleta_serial.cpp, prefixo "BEN?").
//
// Formatos (512 dimensões):
//   float32  2048 B  produto interno em ponto flutuante (o que a DataBase do ESP-DL faz hoje)
//   int8      514 B  produto interno inteiro (int8 x int8 -> int32) + escala
//   tq4       256 B  TurboQuant-mse 4 bits: consulta girada (Pi q) uma vez; por cadastro, 512 consultas a uma
//                    tabela de 16 centróides (busca assimétrica, a galeria nunca é descomprimida)
//   ks2        34 B  estimativa KS2 (L=32 níveis, m=256): 32 consultas a uma tabela por consulta + 1 divisão

#include "esp_heap_caps.h"
#include "porteiro.hpp"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

constexpr int D = 512;
constexpr int TQ_BYTES = D / 2;
constexpr int KS_L = 32, KS_M = 256;

float *s_pi = nullptr;          // rotação do TurboQuant (D x D, linha-maior), em PSRAM
float s_centroides[16];
uint8_t *s_gal = nullptr;       // galeria TurboQuant 4 bits (n x 256 B, nibble alto = dimensão par)
int s_n = 0, s_cap = 0;
float *s_ks_S = nullptr;        // tabelas do KS2: L x m x d' (d' = 16), em PSRAM (512 KB)
uint8_t *s_ks_idx = nullptr;    // códigos KS2 da galeria: n x L índices (1 B cada)
float *s_ks_A = nullptr;        // ângulo de referência A de cada cadastro
int s_ks_n = 0;
constexpr int KS_DL = D / KS_L;

void *psram(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
}

void girar(const float *q, float *qr)
{
    for (int i = 0; i < D; i++) {
        const float *linha = s_pi + (size_t)i * D;
        float s = 0;
        for (int j = 0; j < D; j++) {
            s += linha[j] * q[j];
        }
        qr[i] = s;
    }
}

// Pontuação assimétrica TurboQuant 4 bits: <Pi q, c[código]>, seguida de cosseno (divide pela norma da
// reconstrução, guardada junto não é necessária: usa-se a norma calculada na mesma passada).
inline float pontuar_tq4(const float *qr, const uint8_t *cod)
{
    float s = 0, n2 = 0;
    for (int b = 0; b < TQ_BYTES; b++) {
        float c0 = s_centroides[cod[b] >> 4], c1 = s_centroides[cod[b] & 15];
        s += qr[2 * b] * c0 + qr[2 * b + 1] * c1;
        n2 += c0 * c0 + c1 * c1;
    }
    return s / sqrtf(n2);
}

std::string json_erro(const char *msg)
{
    return std::string("{\"erro\":\"") + msg + "\"}";
}

// 'Q': top-1 da consulta na galeria TurboQuant real (correção contra o computador)
std::string consultar(const uint8_t *p, size_t len)
{
    if (len != D * sizeof(float) || !s_pi || s_n == 0) {
        return json_erro("consulta invalida ou galeria vazia");
    }
    float q[D], qr[D];
    memcpy(q, p, sizeof(q));
    int64_t t0 = esp_timer_get_time();
    girar(q, qr);
    int64_t t1 = esp_timer_get_time();
    int melhor = -1;
    float s_melhor = -2;
    for (int i = 0; i < s_n; i++) {
        float s = pontuar_tq4(qr, s_gal + (size_t)i * TQ_BYTES);
        if (s > s_melhor) {
            s_melhor = s;
            melhor = i;
        }
    }
    int64_t t2 = esp_timer_get_time();
    char buf[160];
    snprintf(buf, sizeof(buf), "{\"top1\":%d,\"sim\":%.6f,\"us_rotacao\":%lld,\"us_varredura\":%lld,\"n\":%d}",
             melhor, s_melhor, (long long)(t1 - t0), (long long)(t2 - t1), s_n);
    return buf;
}

// 'F': busca completa na placa com dados reais — rotação (compartilhada com o TurboQuant), tabela KS2 da consulta,
// filtro KS2 (estimativa >= tau) e etapa exata TurboQuant 4 bits só nos sobreviventes. Payload: 512 float32 + tau.
std::string filtrar(const uint8_t *p, size_t len)
{
    if (len != (D + 1) * sizeof(float) || !s_pi || !s_ks_S || s_ks_n != s_n || s_n == 0) {
        return json_erro("filtro: consulta invalida ou galeria/KS2 incompletos");
    }
    float q[D], qr[D], tau;
    memcpy(q, p, sizeof(q));
    memcpy(&tau, p + sizeof(q), sizeof(float));
    // tabela da consulta (32 KB) e lista de sobreviventes alocadas só durante a busca, na PSRAM:
    // vetores estáticos aqui ocupariam ~96 KB de RAM interna permanentemente (falta para Wi-Fi/TLS)
    auto *tabela_dram = (float *)psram(KS_L * KS_M * sizeof(float));
    auto *sobrev = (int *)psram(s_n * sizeof(int));
    if (!tabela_dram || !sobrev) {
        heap_caps_free(tabela_dram);
        heap_caps_free(sobrev);
        return json_erro("sem memoria para a busca com filtro");
    }
    int64_t t0 = esp_timer_get_time();
    girar(q, qr);
    int64_t t1 = esp_timer_get_time();
    for (int l = 0; l < KS_L; l++) {
        const float *ql = qr + l * KS_DL;
        const float *Sl = s_ks_S + (size_t)l * KS_M * KS_DL;
        for (int j = 0; j < KS_M; j++) {
            float acc = 0;
            for (int t = 0; t < KS_DL; t++) {
                acc += ql[t] * Sl[j * KS_DL + t];
            }
            tabela_dram[l * KS_M + j] = acc;
        }
    }
    int64_t t2 = esp_timer_get_time();
    int ns = 0;
    for (int i = 0; i < s_n; i++) {
        const uint8_t *c = s_ks_idx + (size_t)i * KS_L;
        float est = 0;
        for (int l = 0; l < KS_L; l++) {
            est += tabela_dram[l * KS_M + c[l]];
        }
        if (est >= tau * s_ks_A[i]) { // est / A >= tau, sem divisão
            sobrev[ns++] = i;
        }
    }
    int64_t t3 = esp_timer_get_time();
    int melhor = -1;
    float s_melhor = -2;
    for (int k = 0; k < ns; k++) {
        float sc = pontuar_tq4(qr, s_gal + (size_t)sobrev[k] * TQ_BYTES);
        if (sc > s_melhor) {
            s_melhor = sc;
            melhor = sobrev[k];
        }
    }
    int64_t t4 = esp_timer_get_time();
    heap_caps_free(tabela_dram);
    heap_caps_free(sobrev);
    char buf[260];
    snprintf(buf, sizeof(buf),
             "{\"top1\":%d,\"sim\":%.6f,\"sobreviventes\":%d,\"n\":%d,\"us_rotacao\":%lld,\"us_tabela\":%lld,"
             "\"us_filtro\":%lld,\"us_exata\":%lld,\"us_total\":%lld}",
             melhor, s_melhor, ns, s_n, (long long)(t1 - t0), (long long)(t2 - t1), (long long)(t3 - t2),
             (long long)(t4 - t3), (long long)(t4 - t0));
    return buf;
}

// 'B': varredura sintética de N cadastros em cada formato (tempo independe do conteúdo), mais memória livre
std::string bancada_sintetica(const uint8_t *p, size_t len)
{
    if (len != 8) {
        return json_erro("payload: uint32 N, uint32 repeticoes");
    }
    uint32_t n, reps;
    memcpy(&n, p, 4);
    memcpy(&reps, p + 4, 4);
    float q[D], qr[D];
    int8_t q8[D];
    for (int i = 0; i < D; i++) {
        q[i] = qr[i] = (esp_random() % 2001 - 1000) / 1000.0f / 22.6f;
        q8[i] = (int8_t)(esp_random() % 255 - 127);
    }
    for (int i = 0; i < 16; i++) {
        s_centroides[i] = (i - 7.5f) / 80.0f;
    }
    std::string out = "{\"n\":" + std::to_string(n) + ",\"repeticoes\":" + std::to_string(reps);
    volatile float sink = 0;
    volatile int32_t sink_i = 0;

    auto medir = [&](const char *nome, size_t bpe, auto &&varrer) {
        uint8_t *g = (uint8_t *)psram((size_t)n * bpe);
        if (!g) {
            out += std::string(",\"") + nome + "_us\":null";
            return;
        }
        uint32_t x = esp_random() | 1; // xorshift32: preenchimento rápido (o tempo de varredura não depende do conteúdo)
        for (size_t i = 0; i < (size_t)n * bpe; i++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            g[i] = (uint8_t)x;
        }
        if (strcmp(nome, "float32") == 0) { // floats válidos e pequenos, para não cair em NaN/denormais
            float *f = (float *)g;
            for (size_t i = 0; i < (size_t)n * D; i++) {
                f[i] = ((int8_t)(i * 2654435761u >> 24)) / 2900.0f;
            }
        }
        int64_t total = 0;
        for (uint32_t r = 0; r < reps; r++) {
            int64_t t0 = esp_timer_get_time();
            varrer(g);
            total += esp_timer_get_time() - t0;
            vTaskDelay(1); // alimenta o watchdog entre varreduras
        }
        heap_caps_free(g);
        char buf[64];
        snprintf(buf, sizeof(buf), ",\"%s_us\":%.1f", nome, (double)total / reps);
        out += buf;
    };

    medir("float32", D * 4, [&](uint8_t *g) {
        const float *f = (const float *)g;
        for (uint32_t i = 0; i < n; i++) {
            float s = 0;
            const float *v = f + (size_t)i * D;
            for (int j = 0; j < D; j++) {
                s += q[j] * v[j];
            }
            sink = sink + s;
        }
    });
    medir("int8", D + 2, [&](uint8_t *g) {
        for (uint32_t i = 0; i < n; i++) {
            const int8_t *v = (const int8_t *)(g + (size_t)i * (D + 2));
            int32_t s = 0;
            for (int j = 0; j < D; j++) {
                s += q8[j] * v[j];
            }
            sink_i = sink_i + s;
        }
    });
    medir("tq4", TQ_BYTES, [&](uint8_t *g) {
        for (uint32_t i = 0; i < n; i++) {
            sink = sink + pontuar_tq4(qr, g + (size_t)i * TQ_BYTES);
        }
    });
    // KS2: tabela da consulta (L x m floats = 32 KB) em RAM interna; código = 32 índices de 1 B + A em fp16
    float *tabela = (float *)heap_caps_malloc(KS_L * KS_M * sizeof(float), MALLOC_CAP_INTERNAL);
    if (tabela) {
        for (int i = 0; i < KS_L * KS_M; i++) {
            tabela[i] = (esp_random() % 1000) / 1000.0f;
        }
        medir("ks2", KS_L + 2, [&](uint8_t *g) {
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t *c = g + (size_t)i * (KS_L + 2);
                float s = 0;
                for (int l = 0; l < KS_L; l++) {
                    s += tabela[l * KS_M + c[l]];
                }
                sink = sink + s * 1.0001f; // a divisão por A entra como 1 multiplicação
            }
        });
        heap_caps_free(tabela);
    }
    // custos fixos por consulta: rotação D x D (TurboQuant) e montagem da tabela KS2 (L x m x d', d' = 16)
    if (s_pi) {
        int64_t t0 = esp_timer_get_time();
        girar(q, qr);
        out += ",\"rotacao_us\":" + std::to_string((long long)(esp_timer_get_time() - t0));
    }
    char buf[200];
    snprintf(buf, sizeof(buf), ",\"psram_livre\":%u,\"psram_maior_bloco\":%u,\"interna_livre\":%u}",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    out += buf;
    return out;
}

// 'K': capacidade real — aloca blocos de N cadastros até a PSRAM recusar (respeitando a reserva do firmware)
std::string capacidade(const uint8_t *p, size_t len)
{
    if (len != 8) {
        return json_erro("payload: uint32 bytes por cadastro, uint32 sobrecarga fixa (bytes)");
    }
    uint32_t bpe, fixo;
    memcpy(&bpe, p, 4);
    memcpy(&fixo, p + 4, 4);
    void *bloco_fixo = fixo ? psram(fixo) : nullptr; // rotação/tabelas que o formato exige (ocupam PSRAM de verdade)
    if (fixo && !bloco_fixo) {
        return json_erro("sem memoria para a sobrecarga fixa");
    }
    const size_t reserva = CONFIG_PORTEIRO_RESERVA_PSRAM_KB * 1024;
    // blocos de ~32 KB para todos os formatos (não exige memória contígua grande, como a lista da DataBase)
    const size_t bloco = bpe >= 32768 ? 1 : 32768 / bpe;
    auto **blocos = (void **)psram(8192 * sizeof(void *)); // 32 KB na PSRAM só durante a medição
    if (!blocos) {
        heap_caps_free(bloco_fixo);
        return json_erro("sem memoria");
    }
    int nb = 0;
    while (nb < 8192 && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > reserva + bloco * bpe) {
        blocos[nb] = psram(bloco * bpe);
        if (!blocos[nb]) {
            break;
        }
        nb++;
    }
    for (int i = 0; i < nb; i++) {
        heap_caps_free(blocos[i]);
    }
    heap_caps_free(bloco_fixo);
    heap_caps_free(blocos);
    return "{\"bytes_por_cadastro\":" + std::to_string(bpe) + ",\"cadastros\":" + std::to_string(nb * bloco) +
           ",\"bloco\":" + std::to_string(bloco) + ",\"fixo\":" + std::to_string(fixo) + "}";
}

} // namespace

std::string bancada_comando(char op, const uint8_t *p, size_t len)
{
    switch (op) {
    case 'R': // rotação do TurboQuant
        if (len != (size_t)D * D * sizeof(float)) {
            return json_erro("rotacao: 512x512 float32");
        }
        if (!s_pi && !(s_pi = (float *)psram(len))) {
            return json_erro("sem memoria para a rotacao");
        }
        memcpy(s_pi, p, len);
        return "{\"ok\":\"rotacao\"}";
    case 'C': // centróides de Lloyd-Max (16 float32)
        if (len != sizeof(s_centroides)) {
            return json_erro("centroides: 16 float32");
        }
        memcpy(s_centroides, p, len);
        return "{\"ok\":\"centroides\"}";
    case 'Z': // zera a galeria e reserva capacidade (payload: uint32 capacidade)
        if (len != 4) {
            return json_erro("payload: uint32 capacidade");
        }
        heap_caps_free(s_gal);
        heap_caps_free(s_ks_idx);
        heap_caps_free(s_ks_A);
        s_ks_idx = nullptr;
        s_ks_A = nullptr;
        s_ks_n = 0;
        memcpy(&s_cap, p, 4);
        s_n = 0;
        s_gal = (uint8_t *)psram((size_t)s_cap * TQ_BYTES);
        return s_gal ? "{\"ok\":\"galeria\"}" : json_erro("sem memoria para a galeria");
    case 'G': // acrescenta cadastros (n x 256 B)
        if (!s_gal || len % TQ_BYTES || s_n + (int)(len / TQ_BYTES) > s_cap) {
            return json_erro("galeria cheia ou bloco invalido");
        }
        memcpy(s_gal + (size_t)s_n * TQ_BYTES, p, len);
        s_n += len / TQ_BYTES;
        return "{\"n\":" + std::to_string(s_n) + "}";
    case 'S': // tabelas do KS2 (L x m x d' float32)
        if (len != (size_t)KS_L * KS_M * KS_DL * sizeof(float)) {
            return json_erro("tabelas KS2: 32x256x16 float32");
        }
        if (!s_ks_S && !(s_ks_S = (float *)psram(len))) {
            return json_erro("sem memoria para as tabelas KS2");
        }
        memcpy(s_ks_S, p, len);
        return "{\"ok\":\"tabelas_ks2\"}";
    case 'H': // acrescenta códigos KS2 (n x (32 B de índices + float32 A)), na mesma ordem da galeria
    {
        const size_t reg = KS_L + sizeof(float);
        if (len % reg) {
            return json_erro("bloco KS2 invalido");
        }
        if (!s_ks_idx) {
            s_ks_idx = (uint8_t *)psram((size_t)s_cap * KS_L);
            s_ks_A = (float *)psram((size_t)s_cap * sizeof(float));
            s_ks_n = 0;
        }
        int n = len / reg;
        if (!s_ks_idx || !s_ks_A || s_ks_n + n > s_cap) {
            return json_erro("codigos KS2 excedem a capacidade");
        }
        for (int i = 0; i < n; i++) {
            memcpy(s_ks_idx + (size_t)(s_ks_n + i) * KS_L, p + i * reg, KS_L);
            memcpy(s_ks_A + s_ks_n + i, p + i * reg + KS_L, sizeof(float));
        }
        s_ks_n += n;
        return "{\"ks_n\":" + std::to_string(s_ks_n) + "}";
    }
    case 'F':
        return filtrar(p, len);
    case 'L': // libera todo o estado da bancada (antes de medir capacidade)
        heap_caps_free(s_pi);
        heap_caps_free(s_gal);
        heap_caps_free(s_ks_S);
        heap_caps_free(s_ks_idx);
        heap_caps_free(s_ks_A);
        s_pi = nullptr;
        s_gal = s_ks_idx = nullptr;
        s_ks_S = s_ks_A = nullptr;
        s_n = s_cap = s_ks_n = 0;
        return "{\"ok\":\"liberado\"}";
    case 'P': // consulta completa do porteiro (contagem de pessoas + rostos), igual à da página: carrega todos os modelos
    {
        ConsultaResultado r;
        esp_err_t ret = porteiro::consultar(p, len, -1, r);
        char buf[300];
        int id = r.rostos.empty() ? -1 : r.rostos[0].id;
        float sim = r.rostos.empty() ? 0 : r.rostos[0].similaridade;
        snprintf(buf, sizeof(buf),
                 "{\"ok\":%s,\"largura\":%d,\"altura\":%d,\"pessoas\":%d,\"rostos\":%d,\"ms\":%.0f,"
                 "\"reconhecer_ms\":%.1f,\"id\":%d,\"sim\":%.6f,\"psram_livre\":%u,\"psram_maior_bloco\":%u}",
                 ret == ESP_OK ? "true" : "false", r.largura, r.altura, (int)r.pessoas.size(), (int)r.rostos.size(),
                 r.tempos.total_ms, r.tempos.reconhecer_ms, id, sim, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        return buf;
    }
    case 'Q':
        return consultar(p, len);
    case 'B':
        return bancada_sintetica(p, len);
    case 'K':
        return capacidade(p, len);
    case 'A': // ABRIR de teste pelo LoRa (sem rede): espera o ACK e devolve os contadores do enlace
    {
        lora_abrir(LoraMotivo::Teste, "bancada");
        vTaskDelay(pdMS_TO_TICKS(4000));
        LoraEstado l = lora_estado();
        char buf[300];
        snprintf(buf, sizeof(buf),
                 "{\"comandos\":%d,\"confirmados\":%d,\"sem_resposta\":%d,\"eco_antigo\":%d,\"repetidos\":%d,"
                 "\"rejeitados\":%d,\"tentativas\":%d,\"latencia_ms\":%.0f,\"resultado\":\"%s\"}",
                 l.comandos, l.confirmados, l.sem_resposta, l.eco_antigo, l.repetidos, l.rejeitados,
                 l.ultimas_tentativas, l.ultima_latencia_ms, l.ultimo_resultado.c_str());
        return buf;
    }
    default:
        return json_erro("comando desconhecido");
    }
}
