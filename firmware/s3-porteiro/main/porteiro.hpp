#pragma once

// Núcleo do porteiro: recebe um JPEG, conta pessoas e reconhece os rostos presentes.
// Toda a inferência roda no S3; a base guarda só embeddings (nunca fotos) e um mapa id -> nome.
// As operações são serializadas por um mutex: só uma imagem decodificada em memória por vez (ver marco 2).

#include "esp_err.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

struct Caixa {
    int x1, y1, x2, y2;
    float score;
};

struct RostoResultado {
    Caixa caixa;
    int id;              // id do embedding mais próximo na base (-1 se a base estiver vazia)
    std::string nome;    // nome do cadastro; vazio se não reconhecido
    float similaridade;  // cosseno com o mais próximo (reportado mesmo abaixo do limiar, para a curva FAR×FRR)
    bool reconhecido;    // similaridade >= limiar
};

struct Tempos {
    float decode_ms = 0, pessoas_ms = 0, rostos_ms = 0, reconhecer_ms = 0, total_ms = 0;
};

struct ConsultaResultado {
    int largura = 0, altura = 0;
    std::vector<Caixa> pessoas;
    std::vector<RostoResultado> rostos;
    Tempos tempos;
};

// Embedding de um rosto, exportado para avaliação offline (L2-normalizado, como o que vai para a base).
struct EmbeddingResultado {
    Caixa caixa;
    std::vector<float> emb;
};

struct ExtracaoResultado {
    int largura = 0, altura = 0;
    std::vector<EmbeddingResultado> rostos;
    int saida_dtype = -1;    // dtype da saída crua do modelo (dl::dtype_t), antes do assign para float
    int saida_expoente = 0;  // expoente de quantização da saída crua (valor = inteiro * 2^expoente)
    float tempo_ms = 0;
};

struct Cadastro {
    int id;
    std::string nome;
    std::vector<float> emb; // preenchido só no cadastro por foto (vai ao servidor central)
};

namespace porteiro {

// Monta o FAT da base e prepara os modelos (carga preguiçosa na 1ª inferência).
esp_err_t init();

// Consulta completa: decodificar + contar pessoas + detectar e reconhecer cada rosto.
// limiar < 0 usa o padrão (CONFIG_PORTEIRO_LIMIAR_PADRAO).
esp_err_t consultar(const uint8_t *jpeg, size_t len, float limiar, ConsultaResultado &out);

// Cadastra o maior rosto da foto com o nome dado. Exige exatamente 1 rosto na foto.
esp_err_t cadastrar(const uint8_t *jpeg, size_t len, const std::string &nome, Cadastro &out, std::string &erro);

// Detecta os rostos e devolve o embedding de cada um, sem consultar nem alterar a base.
esp_err_t extrair(const uint8_t *jpeg, size_t len, ExtracaoResultado &out);

// Cadastro de um embedding já pronto (512 floats, vindo do servidor central por MQTT), com a mesma guarda de memória
// do cadastro por foto. Devolve o id local da galeria.
esp_err_t cadastrar_embedding(const float *emb, const std::string &nome, int &id, std::string &erro);
bool existe(int id);

std::vector<Cadastro> listar();
esp_err_t excluir(int id);
esp_err_t excluir_todos();

float limiar_padrao();

} // namespace porteiro
