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
// - Ponte com o nó da porta (LoRa, etapa 4): assina porteiro/porta/comando ("ABRIR", decisão do servidor, p. ex. RFID)
//   e repassa ao rádio; publica porteiro/porta/status (retido) com o estado que o nó informa pelo rádio.
// - RFID: publica porteiro/rfid/leitura com o UID que o nó leu, recebe porteiro/rfid/decisao e guarda o retido
//   porteiro/rfid/autorizadas em rfid.lst (FAT), para decidir sem o servidor.

#include "porteiro.hpp"

void sinc_start();                                     // chamar depois que a rede (STA) conectou
void sinc_publicar_consulta(const ConsultaResultado &r); // chamado pelo POST /api/consulta
bool sinc_conectado();
int sinc_id_servidor(int id_local);                    // -1 se o cadastro é só local
// Cadastro feito na página deste nó: publica em porteiro/cadastros/novo (nome, embedding, foto, id local). O servidor
// grava, atribui o id global e devolve o retido com origem_no e id_local, que aqui só é mapeado (não duplica).
// Enfileirado com QoS 1: se o broker estiver fora, segue quando reconectar.
void sinc_publicar_cadastro_local(int id_local, const std::string &nome, const float *emb, const uint8_t *jpeg,
                                  size_t len);
// Estado do nó da porta (JSON pronto), retido em porteiro/porta/status. Ignorado sem conexão (a tarefa LoRa republica).
void sinc_publicar_porta(const char *json);
// UID lido no nó da porta (hexadecimal, maiúsculas): o servidor decide e responde em porteiro/rfid/decisao.
void sinc_publicar_rfid(const std::string &uid);
// A tag está na última lista de autorizadas recebida do servidor (guardada na flash; vale offline).
bool sinc_tag_autorizada(const std::string &uid);
