#pragma once

// Galeria de cadastros comprimida com TurboQuant-mse 4 bits (Zandieh et al., ICLR 2026).
//
// Substitui a DataBase do ESP-DL (512 floats = 2.048 B por cadastro) por 256 B de código + norma + nome, o que
// cabe cerca de 7x mais cadastros na PSRAM. Avaliado no projeto final de RNAP (ProjetoFinalRNAP_UnB2026):
// com os embeddings desta placa no LFW, DIR@FPIR1% = 0,889 contra 0,892 do float32 (IC 95% sobrepostos) e o
// limiar de decisão praticamente não se desloca (−0,001), então o limiar padrão continua valendo.
//
// Rotação de Hadamard randomizada (3 FWHT + sinais, 192 B) em vez de matriz densa (1 MiB): a memória fixa some.
// Busca: a consulta é girada uma vez e vira uma tabela de 512 x 16 produtos; cada cadastro custa 512 somas.
// Arquivo na flash: galeria.tq (cabeçalho + registros id, norma, nome, código). Na primeira vez que roda, migra a
// base antiga (face.db + nomes.txt do ESP-DL) preservando ids e nomes.

#include "esp_err.h"
#include <string>
#include <utility>
#include <vector>

namespace galeria {

struct Top1 {
    int id = -1;          // -1 se a galeria estiver vazia
    float similaridade = 0;
    std::string nome;
};

// Carrega a galeria (ou migra a base antiga do ESP-DL). Chamar com o FAT já montado.
esp_err_t init(const std::string &dir);

// Codifica e grava um embedding (512 floats, L2-normalizado). Devolve o id atribuído.
esp_err_t cadastrar(const float *emb, const std::string &nome, int &id);

// Cadastro mais próximo da consulta (cosseno entre a consulta e a reconstrução comprimida).
Top1 consultar(const float *emb);

int quantidade();
std::vector<std::pair<int, std::string>> listar();
esp_err_t excluir(int id);
esp_err_t excluir_todos();

// Bytes ocupados por cadastro na PSRAM (código + cabeçalho do registro), para a guarda de memória.
int bytes_por_cadastro();

} // namespace galeria
