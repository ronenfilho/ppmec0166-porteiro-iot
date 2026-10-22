#include "porteiro.hpp"

#include "dl_image_jpeg.hpp"
#include "dl_recognition_database.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"
#include "pedestrian_detect.hpp"
#include "spiflash_fatfs.hpp"
#include <cstdio>
#include <filesystem>

static const char *TAG = "porteiro";

namespace porteiro {
namespace {

const std::string DB_PATH = std::string(CONFIG_SPIFLASH_MOUNT_POINT) + "/face.db";
const std::string NOMES_PATH = std::string(CONFIG_SPIFLASH_MOUNT_POINT) + "/nomes.txt";

SemaphoreHandle_t s_mutex;
HumanFaceDetect *s_face_detect;
HumanFaceFeat *s_feat;
PedestrianDetect *s_ped_detect;
dl::recognition::DataBase *s_db;
std::map<int, std::string> s_nomes; // id do embedding -> nome. Ordenado por id, como a lista interna da DataBase.

struct Lock {
    Lock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_mutex); }
};

float ms_desde(int64_t t0)
{
    return (esp_timer_get_time() - t0) / 1000.0f;
}

Caixa caixa_de(const dl::detect::result_t &r)
{
    return {r.box[0], r.box[1], r.box[2], r.box[3], r.score};
}

void salvar_nomes()
{
    FILE *f = fopen(NOMES_PATH.c_str(), "w");
    if (!f) {
        ESP_LOGE(TAG, "falha ao gravar %s", NOMES_PATH.c_str());
        return;
    }
    for (const auto &[id, nome] : s_nomes) {
        fprintf(f, "%d;%s\n", id, nome.c_str());
    }
    fclose(f);
}

void carregar_nomes()
{
    s_nomes.clear();
    FILE *f = fopen(NOMES_PATH.c_str(), "r");
    if (!f) {
        return;
    }
    char linha[128];
    while (fgets(linha, sizeof(linha), f)) {
        int id;
        char nome[96];
        if (sscanf(linha, "%d;%95[^\n]", &id, nome) == 2) {
            s_nomes[id] = nome;
        }
    }
    fclose(f);
}

// Total de embeddings já cadastrados (inclui excluídos): o id do último cadastro é exatamente esse valor.
int total_cadastrado()
{
    dl::recognition::database_meta meta = {};
    FILE *f = fopen(DB_PATH.c_str(), "rb");
    if (!f) {
        return -1;
    }
    size_t n = fread(&meta, sizeof(meta), 1, f);
    fclose(f);
    return n == 1 ? meta.num_feats_total : -1;
}

// DataBase::query_feat (esp-dl 3.3.13) devolve a POSIÇÃO (1-based) do embedding na lista, não o id
// (a linha com it->id está comentada no fonte). A lista fica sempre em ordem crescente de id, então
// a posição i corresponde ao i-ésimo id vivo de s_nomes.
int id_da_posicao(int posicao)
{
    if (posicao < 1 || posicao > (int)s_nomes.size()) {
        return -1;
    }
    auto it = s_nomes.begin();
    std::advance(it, posicao - 1);
    return it->first;
}

dl::image::img_t decodificar(const uint8_t *jpeg, size_t len)
{
    dl::image::jpeg_img_t src = {.data = (void *)jpeg, .data_len = len};
    return dl::image::sw_decode_jpeg(src, dl::image::DL_IMAGE_PIX_TYPE_RGB888);
}

} // namespace

float limiar_padrao()
{
    return CONFIG_PORTEIRO_LIMIAR_PADRAO / 100.0f;
}

esp_err_t init()
{
    s_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_ERROR(fatfs_flash_mount(), TAG, "falha ao montar o FAT");
    s_face_detect = new HumanFaceDetect();
    s_feat = new HumanFaceFeat();
    s_ped_detect = new PedestrianDetect();
    s_db = new dl::recognition::DataBase(DB_PATH, s_feat->get_feat_len());
    carregar_nomes();
    if ((int)s_nomes.size() != s_db->get_num_feats()) {
        // Base e mapa de nomes fora de sincronia (ex: gravação interrompida): recomeça do zero.
        ESP_LOGW(TAG, "base (%d) e nomes (%d) divergentes: limpando", s_db->get_num_feats(), (int)s_nomes.size());
        s_db->clear_all_feats();
        s_nomes.clear();
        salvar_nomes();
    }
    ESP_LOGI(TAG, "base carregada: %d embeddings", s_db->get_num_feats());
    return ESP_OK;
}

esp_err_t consultar(const uint8_t *jpeg, size_t len, float limiar, ConsultaResultado &out)
{
    Lock lock;
    if (limiar < 0) {
        limiar = limiar_padrao();
    }
    int64_t t_total = esp_timer_get_time();

    int64_t t0 = esp_timer_get_time();
    auto img = decodificar(jpeg, len);
    out.tempos.decode_ms = ms_desde(t0);
    if (!img.data) {
        return ESP_ERR_INVALID_ARG;
    }
    out.largura = img.width;
    out.altura = img.height;

    t0 = esp_timer_get_time();
    for (const auto &p : s_ped_detect->run(img)) {
        out.pessoas.push_back(caixa_de(p));
    }
    out.tempos.pessoas_ms = ms_desde(t0);

    t0 = esp_timer_get_time();
    auto rostos = s_face_detect->run(img); // cópia: o próximo run() reaproveita o buffer interno
    out.tempos.rostos_ms = ms_desde(t0);

    t0 = esp_timer_get_time();
    for (const auto &r : rostos) {
        RostoResultado rr = {caixa_de(r), -1, "", 0.0f, false};
        if (s_db->get_num_feats() > 0) {
            auto feat = s_feat->run(img, r.keypoint);
            auto top = s_db->query_feat(feat, -2.0f, 1); // limiar < -1: sempre devolve o mais próximo
            if (!top.empty()) {
                rr.id = id_da_posicao(top[0].id);
                rr.similaridade = top[0].similarity;
                rr.reconhecido = rr.similaridade >= limiar && rr.id > 0;
                if (rr.reconhecido) {
                    rr.nome = s_nomes[rr.id];
                }
            }
        }
        out.rostos.push_back(rr);
    }
    out.tempos.reconhecer_ms = ms_desde(t0);

    heap_caps_free(img.data);
    out.tempos.total_ms = ms_desde(t_total);
    return ESP_OK;
}

esp_err_t cadastrar(const uint8_t *jpeg, size_t len, const std::string &nome, Cadastro &out, std::string &erro)
{
    Lock lock;
    auto img = decodificar(jpeg, len);
    if (!img.data) {
        erro = "imagem invalida";
        return ESP_ERR_INVALID_ARG;
    }
    if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < CONFIG_PORTEIRO_RESERVA_PSRAM_KB * 1024 ||
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < CONFIG_PORTEIRO_RESERVA_INTERNA_KB * 1024) {
        // DataBase::enroll_feat (esp-dl 3.3.13) não verifica o malloc do embedding: sem esta guarda, a placa travaria.
        heap_caps_free(img.data);
        erro = "base cheia: memoria insuficiente para novos cadastros";
        return ESP_ERR_NO_MEM;
    }
    auto rostos = s_face_detect->run(img);
    if (rostos.size() != 1) {
        heap_caps_free(img.data);
        erro = rostos.empty() ? "nenhum rosto na foto" : "mais de um rosto na foto";
        return ESP_ERR_INVALID_STATE;
    }
    auto feat = s_feat->run(img, rostos.front().keypoint);
    esp_err_t ret = s_db->enroll_feat(feat);
    heap_caps_free(img.data);
    if (ret != ESP_OK) {
        erro = "falha ao gravar a base";
        return ret;
    }
    out.id = total_cadastrado();
    out.nome = nome;
    s_nomes[out.id] = nome;
    salvar_nomes();
    ESP_LOGI(TAG, "cadastrado id=%d nome=%s (base: %d)", out.id, nome.c_str(), s_db->get_num_feats());
    return ESP_OK;
}

esp_err_t extrair(const uint8_t *jpeg, size_t len, ExtracaoResultado &out)
{
    Lock lock;
    int64_t t0 = esp_timer_get_time();
    auto img = decodificar(jpeg, len);
    if (!img.data) {
        return ESP_ERR_INVALID_ARG;
    }
    out.largura = img.width;
    out.altura = img.height;
    auto rostos = s_face_detect->run(img);
    for (const auto &r : rostos) {
        auto *feat = s_feat->run(img, r.keypoint);
        const float *p = (const float *)feat->data;
        out.rostos.push_back({caixa_de(r), std::vector<float>(p, p + feat->get_size())});
    }
    auto *saida = s_feat->get_raw_model()->get_output();
    out.saida_dtype = (int)saida->dtype;
    out.saida_expoente = (int)saida->exponent;
    heap_caps_free(img.data);
    out.tempo_ms = ms_desde(t0);
    return ESP_OK;
}

std::vector<Cadastro> listar()
{
    Lock lock;
    std::vector<Cadastro> v;
    for (const auto &[id, nome] : s_nomes) {
        v.push_back({id, nome});
    }
    return v;
}

esp_err_t excluir(int id)
{
    Lock lock;
    if (!s_nomes.count(id)) {
        return ESP_ERR_NOT_FOUND;
    }
    ESP_RETURN_ON_ERROR(s_db->delete_feat(id), TAG, "falha ao excluir id %d", id);
    s_nomes.erase(id);
    salvar_nomes();
    return ESP_OK;
}

esp_err_t excluir_todos()
{
    Lock lock;
    ESP_RETURN_ON_ERROR(s_db->clear_all_feats(), TAG, "falha ao limpar a base");
    s_nomes.clear();
    salvar_nomes();
    return ESP_OK;
}

} // namespace porteiro
