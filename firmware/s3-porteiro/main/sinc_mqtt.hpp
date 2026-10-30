#pragma once

// Sincronização com o servidor central por MQTT/TLS (etapa 2 do backlog da entrega; contrato em servidor/README.md).
//
// - Assina porteiro/cadastros/+ (retidos): cada mensagem {id, nome, versao_modelo, emb} vira um cadastro na galeria
//   TurboQuant; mensagem vazia exclui. O mapa id do servidor -> id local fica em sinc.map, no FAT, e a base local
//   continua valendo offline.
// - Ao conectar, recebe todos os retidos de uma vez; o que estava no mapa e não veio foi excluído no servidor enquanto
//   o nó estava fora, e é removido (reconciliação).
// - Publica porteiro/porteiro-s3/status (retido, com LWT) e porteiro/eventos a cada acesso reconhecido ou desconhecido,
//   no máximo um evento por pessoa a cada SINC_INTERVALO_EVENTO_S (a aba Porteiro consulta várias vezes por segundo).

#include "porteiro.hpp"

void sinc_start();                                     // chamar depois que a rede (STA) conectou
void sinc_publicar_consulta(const ConsultaResultado &r); // chamado pelo POST /api/consulta
bool sinc_conectado();
int sinc_id_servidor(int id_local);                    // -1 se o cadastro é só local
