#include "porteiro.hpp"

#include "dl_image_jpeg.hpp"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "galeria_tq.hpp"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"
#include "pedestrian_detect.hpp"
#include "spiflash_fatfs.hpp"
#include <cstdio>
#include <algorithm>
#include <filesystem>

static const char *TAG = "porteiro";

namespace porteiro {
namespace {

SemaphoreHandle_t s_mutex;
HumanFaceDetect *s_face_detect;
HumanFaceFeat *s_feat;
PedestrianDetect *s_ped_detect;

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
    // Galeria comprimida (TurboQuant 4 bits): migra sozinha a base antiga do ESP-DL na primeira vez
    ESP_RETURN_ON_ERROR(galeria::init(CONFIG_SPIFLASH_MOUNT_POINT), TAG, "falha ao carregar a galeria");
    ESP_LOGI(TAG, "base carregada: %d embeddings", galeria::quantidade());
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
        if (galeria::quantidade() > 0) {
            auto *feat = s_feat->run(img, r.keypoint);
            auto top = galeria::consultar((const float *)feat->data); // sempre devolve o mais próximo
            rr.id = top.id;
            rr.similaridade = top.similaridade;
            rr.reconhecido = rr.similaridade >= limiar && rr.id > 0;
            if (rr.reconhecido) {
                rr.nome = top.nome;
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
        // reserva de PSRAM para a inferência (modelos + foto decodificada); sem ela a consulta deixaria de funcionar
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
    auto *feat = s_feat->run(img, rostos.front().keypoint);
    int id = -1;
    esp_err_t ret = galeria::cadastrar((const float *)feat->data, nome, id);
    heap_caps_free(img.data);
    if (ret != ESP_OK) {
        erro = ret == ESP_ERR_NO_MEM ? "base cheia: memoria insuficiente para novos cadastros" : "falha ao gravar a base";
        return ret;
    }
    out.id = id;
    out.nome = nome;
    out.emb.assign((const float *)feat->data, (const float *)feat->data + feat->get_size());
    ESP_LOGI(TAG, "cadastrado id=%d nome=%s (base: %d)", out.id, nome.c_str(), galeria::quantidade());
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

esp_err_t cadastrar_embedding(const float *emb, const std::string &nome, int &id, std::string &erro)
{
    Lock lock;
    if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < CONFIG_PORTEIRO_RESERVA_PSRAM_KB * 1024 ||
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < CONFIG_PORTEIRO_RESERVA_INTERNA_KB * 1024) {
        erro = "base cheia: memoria insuficiente para novos cadastros";
        return ESP_ERR_NO_MEM;
    }
    esp_err_t ret = galeria::cadastrar(emb, nome, id);
    if (ret != ESP_OK) {
        erro = ret == ESP_ERR_NO_MEM ? "base cheia: memoria insuficiente para novos cadastros" : "falha ao gravar a base";
    }
    return ret;
}

bool existe(int id)
{
    Lock lock;
    for (const auto &[i, nome] : galeria::listar()) {
        if (i == id) {
            return true;
        }
    }
    return false;
}

std::vector<Cadastro> listar()
{
    Lock lock;
    std::vector<Cadastro> v;
    for (const auto &[id, nome] : galeria::listar()) {
        v.push_back({id, nome});
    }
    std::sort(v.begin(), v.end(), [](const Cadastro &a, const Cadastro &b) { return a.id < b.id; });
    return v;
}

esp_err_t excluir(int id)
{
    Lock lock;
    return galeria::excluir(id);
}

esp_err_t excluir_todos()
{
    Lock lock;
    return galeria::excluir_todos();
}

} // namespace porteiro
