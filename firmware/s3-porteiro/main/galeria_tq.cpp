#include "galeria_tq.hpp"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "galeria_tq_param.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

static const char *TAG = "galeria";

namespace galeria {
namespace {

constexpr int D = TQ_D;
constexpr int BITS = 4;
constexpr int NIVEIS = 1 << BITS;
constexpr int COD_BYTES = D * BITS / 8; // 256
constexpr int POR_BLOCO = 120;          // registros por bloco (~32 KB): não exige memória contígua grande
constexpr uint32_t MAGICO = 0x31475154;  // "TQG1"

struct Registro {
    uint16_t id;
    uint16_t nome_len;
    float norma; // ||c||: a pontuação é o cosseno <q', c> / ||c||
    uint8_t cod[COD_BYTES];
};

struct Cabecalho {
    uint32_t magico;
    uint16_t dim;
    uint8_t bits;
    uint8_t versao;
    uint32_t quantidade;
    uint32_t proximo_id;
};

std::string s_dir, s_arquivo;
std::vector<Registro *> s_blocos; // blocos de POR_BLOCO registros na PSRAM
std::vector<std::string> s_nomes; // mesmo índice dos registros
int s_n = 0;
uint32_t s_proximo_id = 1;
// buffers de trabalho estáticos (2 KB cada): na pilha estourariam a tarefa principal na migração.
// Todas as chamadas da galeria são serializadas pelo mutex do porteiro (e a migração roda antes das tarefas).
float s_girado[D];
float s_emb_migracao[D];

Registro &reg(int i)
{
    return s_blocos[i / POR_BLOCO][i % POR_BLOCO];
}

// FWHT in-place (ordem de Sylvester), sem normalização.
void fwht(float *v)
{
    for (int h = 1; h < D; h <<= 1) {
        for (int i = 0; i < D; i += h << 1) {
            for (int j = i; j < i + h; j++) {
                float a = v[j], b = v[j + h];
                v[j] = a + b;
                v[j + h] = a - b;
            }
        }
    }
}

// y = H·D3·H·D2·H·D1·x com H normalizada (1/sqrt(D) por FWHT), igual a rnap/turboquant.py: rotacao_hadamard.
void girar(const float *x, float *y)
{
    memcpy(y, x, sizeof(float) * D);
    const float esc = 1.0f / sqrtf((float)D);
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < D; i++) {
            if (TQ_SINAIS[k][i >> 3] >> (i & 7) & 1) {
                y[i] = -y[i];
            }
        }
        fwht(y);
        for (int i = 0; i < D; i++) {
            y[i] *= esc;
        }
    }
}

uint8_t quantizar(float v)
{
    // índice do centróide = nº de fronteiras (pontos médios entre centróides vizinhos) menores que v
    int k = 0;
    while (k < NIVEIS - 1 && v > 0.5f * (TQ_CENTROIDES_4B[k] + TQ_CENTROIDES_4B[k + 1])) {
        k++;
    }
    return (uint8_t)k;
}

void codificar(const float *emb, Registro &r)
{
    float *y = s_girado;
    girar(emb, y);
    float n2 = 0;
    for (int b = 0; b < COD_BYTES; b++) {
        uint8_t hi = quantizar(y[2 * b]), lo = quantizar(y[2 * b + 1]);
        r.cod[b] = (uint8_t)(hi << 4 | lo);
        n2 += TQ_CENTROIDES_4B[hi] * TQ_CENTROIDES_4B[hi] + TQ_CENTROIDES_4B[lo] * TQ_CENTROIDES_4B[lo];
    }
    r.norma = sqrtf(n2);
}

bool reservar(int n)
{
    while ((int)s_blocos.size() * POR_BLOCO < n) {
        auto *b = (Registro *)heap_caps_malloc(sizeof(Registro) * POR_BLOCO, MALLOC_CAP_SPIRAM);
        if (!b) {
            return false;
        }
        s_blocos.push_back(b);
    }
    return true;
}

bool acrescentar_memoria(const Registro &r, const std::string &nome)
{
    if (!reservar(s_n + 1)) {
        return false;
    }
    reg(s_n) = r;
    s_nomes.push_back(nome);
    s_n++;
    return true;
}

bool gravar_cabecalho(FILE *f)
{
    Cabecalho c = {MAGICO, (uint16_t)D, (uint8_t)BITS, 1, (uint32_t)s_n, s_proximo_id};
    return fseek(f, 0, SEEK_SET) == 0 && fwrite(&c, sizeof(c), 1, f) == 1;
}

bool gravar_registro(FILE *f, int i)
{
    const Registro &r = reg(i);
    return fwrite(&r.id, 2, 1, f) == 1 && fwrite(&r.norma, 4, 1, f) == 1 && fwrite(&r.nome_len, 2, 1, f) == 1 &&
        fwrite(s_nomes[i].data(), 1, r.nome_len, f) == r.nome_len && fwrite(r.cod, 1, COD_BYTES, f) == COD_BYTES;
}

// Reescreve o arquivo inteiro (usado na migração, exclusão e limpeza; o cadastro só acrescenta no fim).
esp_err_t gravar_tudo()
{
    std::string tmp = s_arquivo + ".tmp";
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) {
        return ESP_FAIL;
    }
    bool ok = gravar_cabecalho(f);
    for (int i = 0; ok && i < s_n; i++) {
        ok = gravar_registro(f, i);
    }
    fclose(f);
    if (!ok) {
        remove(tmp.c_str());
        return ESP_FAIL;
    }
    remove(s_arquivo.c_str());
    return rename(tmp.c_str(), s_arquivo.c_str()) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t carregar()
{
    FILE *f = fopen(s_arquivo.c_str(), "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    Cabecalho c;
    if (fread(&c, sizeof(c), 1, f) != 1 || c.magico != MAGICO || c.dim != D || c.bits != BITS) {
        fclose(f);
        ESP_LOGE(TAG, "galeria.tq invalido");
        return ESP_FAIL;
    }
    s_proximo_id = c.proximo_id;
    // reserva o vetor de nomes de uma vez (com folga para cadastros novos): evita realocações sucessivas que
    // fragmentariam a PSRAM com milhares de cadastros
    s_nomes.reserve(c.quantidade + 256);
    for (uint32_t i = 0; i < c.quantidade; i++) {
        Registro r;
        char nome[256];
        if (fread(&r.id, 2, 1, f) != 1 || fread(&r.norma, 4, 1, f) != 1 || fread(&r.nome_len, 2, 1, f) != 1 ||
            r.nome_len > 255 || fread(nome, 1, r.nome_len, f) != r.nome_len || fread(r.cod, 1, COD_BYTES, f) != COD_BYTES) {
            fclose(f);
            ESP_LOGE(TAG, "galeria.tq truncado no registro %u", (unsigned)i);
            return ESP_FAIL;
        }
        if (!acrescentar_memoria(r, std::string(nome, r.nome_len))) {
            fclose(f);
            ESP_LOGE(TAG, "sem PSRAM para carregar a galeria (%u de %u)", (unsigned)i, (unsigned)c.quantidade);
            return ESP_ERR_NO_MEM;
        }
    }
    fclose(f);
    return ESP_OK;
}

// Migra a base do ESP-DL (face.db: meta uint16 x3, registros uint16 id + 512 floats; nomes.txt "id;nome").
esp_err_t migrar_espdl()
{
    std::string db = s_dir + "/face.db", nomes_txt = s_dir + "/nomes.txt";
    FILE *f = fopen(db.c_str(), "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    std::map<int, std::string> nomes;
    if (FILE *fn = fopen(nomes_txt.c_str(), "r")) {
        char linha[128], nome[96];
        int id;
        while (fgets(linha, sizeof(linha), fn)) {
            if (sscanf(linha, "%d;%95[^\n]", &id, nome) == 2) {
                nomes[id] = nome;
            }
        }
        fclose(fn);
    }
    uint16_t meta[3];
    if (fread(meta, 2, 3, f) != 3 || meta[2] != D) {
        fclose(f);
        return ESP_FAIL;
    }
    float *emb = s_emb_migracao;
    for (int i = 0; i < meta[0]; i++) {
        uint16_t id;
        if (fread(&id, 2, 1, f) != 1 || fread(emb, sizeof(float), D, f) != (size_t)D) {
            fclose(f);
            return ESP_FAIL;
        }
        if (id == 0) {
            continue; // cadastro excluído
        }
        Registro r;
        r.id = id;
        codificar(emb, r);
        std::string nome = nomes.count(id) ? nomes[id] : ("cadastro " + std::to_string(id));
        r.nome_len = nome.size();
        if (!acrescentar_memoria(r, nome)) {
            fclose(f);
            return ESP_ERR_NO_MEM;
        }
    }
    fclose(f);
    s_proximo_id = meta[0] + 1; // ids novos continuam depois do último da base antiga
    if (gravar_tudo() != ESP_OK) {
        return ESP_FAIL;
    }
    remove(db.c_str());
    remove(nomes_txt.c_str());
    ESP_LOGI(TAG, "base do ESP-DL migrada para TurboQuant 4 bits: %d cadastros", s_n);
    return ESP_OK;
}

} // namespace

esp_err_t init(const std::string &dir)
{
    s_dir = dir;
    s_arquivo = dir + "/galeria.tq";
    esp_err_t r = carregar();
    if (r == ESP_ERR_NOT_FOUND) {
        r = migrar_espdl();
        if (r == ESP_ERR_NOT_FOUND) {
            s_n = 0;
            s_proximo_id = 1;
            r = gravar_tudo(); // galeria vazia
        }
    }
    ESP_LOGI(TAG, "galeria TurboQuant %d bits: %d cadastros (%d B cada)", BITS, s_n, bytes_por_cadastro());
    return r;
}

esp_err_t cadastrar(const float *emb, const std::string &nome, int &id)
{
    Registro r;
    r.id = (uint16_t)s_proximo_id;
    r.nome_len = nome.size();
    codificar(emb, r);
    if (!acrescentar_memoria(r, nome)) {
        return ESP_ERR_NO_MEM;
    }
    s_proximo_id++;
    FILE *f = fopen(s_arquivo.c_str(), "rb+");
    bool ok = f && fseek(f, 0, SEEK_END) == 0 && gravar_registro(f, s_n - 1) && gravar_cabecalho(f);
    if (f) {
        fclose(f);
    }
    if (!ok) {
        s_n--;
        s_nomes.pop_back();
        return ESP_FAIL;
    }
    id = r.id;
    return ESP_OK;
}

Top1 consultar(const float *emb)
{
    Top1 out;
    if (s_n == 0) {
        return out;
    }
    float *y = s_girado;
    girar(emb, y);
    // tabela da consulta: lut[i][k] = y_i * c_k (512 x 16 floats = 32 KB), na RAM interna se houver
    auto *lut = (float *)heap_caps_malloc(sizeof(float) * D * NIVEIS, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!lut) {
        lut = (float *)heap_caps_malloc(sizeof(float) * D * NIVEIS, MALLOC_CAP_SPIRAM);
    }
    for (int i = 0; i < D; i++) {
        for (int k = 0; k < NIVEIS; k++) {
            lut[i * NIVEIS + k] = y[i] * TQ_CENTROIDES_4B[k];
        }
    }
    int melhor = -1;
    float s_melhor = -2;
    for (int i = 0; i < s_n; i++) {
        const Registro &r = reg(i);
        const float *l = lut;
        float s = 0;
        for (int b = 0; b < COD_BYTES; b++, l += 2 * NIVEIS) {
            s += l[r.cod[b] >> 4] + l[NIVEIS + (r.cod[b] & 15)];
        }
        s /= r.norma;
        if (s > s_melhor) {
            s_melhor = s;
            melhor = i;
        }
    }
    heap_caps_free(lut);
    out.id = reg(melhor).id;
    out.similaridade = s_melhor;
    out.nome = s_nomes[melhor];
    return out;
}

int quantidade()
{
    return s_n;
}

std::vector<std::pair<int, std::string>> listar()
{
    std::vector<std::pair<int, std::string>> v;
    v.reserve(s_n);
    for (int i = 0; i < s_n; i++) {
        v.emplace_back(reg(i).id, s_nomes[i]);
    }
    return v;
}

esp_err_t excluir(int id)
{
    for (int i = 0; i < s_n; i++) {
        if (reg(i).id == id) {
            // troca com o último (a ordem não importa) e reescreve o arquivo
            reg(i) = reg(s_n - 1);
            s_nomes[i] = s_nomes[s_n - 1];
            s_nomes.pop_back();
            s_n--;
            return gravar_tudo();
        }
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t excluir_todos()
{
    for (auto *b : s_blocos) {
        heap_caps_free(b);
    }
    s_blocos.clear();
    s_nomes.clear();
    s_n = 0;
    return gravar_tudo();
}

int bytes_por_cadastro()
{
    return sizeof(Registro);
}

} // namespace galeria
