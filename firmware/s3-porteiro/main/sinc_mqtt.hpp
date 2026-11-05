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
// - Ponte com o nó da porta (LoRa, etapa 4): assina porteiro/porta/comando ("ABRIR" remoto do painel)
//   e repassa ao rádio; publica porteiro/porta/status (retido) com o estado que o nó informa pelo rádio.
// - Sala de aula (docs/sala-de-aula.md): assina porteiro/politica e porteiro/contexto/config (retidos), entregues ao
//   contexto (contexto.hpp). O RFID é decidido no S3 pela política; porteiro/eventos registra face e rfid com motivo,
//   turma_id, uid e feriados_ok. Publica porteiro/porta/sensor (repasse da barreira de laser) e porteiro/contexto/feriados (retido).

#include "contexto.hpp"
#include "porteiro.hpp"
#include <vector>

void sinc_start();                                     // chamar depois que a rede (STA) conectou
// Chamado pelo POST /api/consulta, com a decisão de cada rosto (mesma ordem de r.rostos).
void sinc_publicar_consulta(const ConsultaResultado &r, const std::vector<Acesso> &acessos);
// Evento de acesso em porteiro/eventos. metodo "face" (rosto e r preenchidos) ou "rfid" (uid preenchido).
void sinc_publicar_evento(const char *metodo, const Acesso &a, const std::string &uid, const std::string &nome,
                          const RostoResultado *rosto = nullptr, const ConsultaResultado *r = nullptr);
bool sinc_conectado();
int sinc_id_servidor(int id_local);                    // -1 se o cadastro é só local
// Cadastro feito na página deste nó: publica em porteiro/cadastros/novo (nome, embedding, foto, id local). O servidor
// grava, atribui o id global e devolve o retido com origem_no e id_local, que aqui só é mapeado (não duplica).
// Enfileirado com QoS 1: se o broker estiver fora, segue quando reconectar.
void sinc_publicar_cadastro_local(int id_local, const std::string &nome, const float *emb, const uint8_t *jpeg,
                                  size_t len);
// Estado do nó da porta (JSON pronto), retido em porteiro/porta/status. Ignorado sem conexão (a tarefa LoRa republica).
void sinc_publicar_porta(const char *json);
// Estado da barreira de laser (JSON pronto), em porteiro/porta/sensor. Ignorado sem conexão.
void sinc_publicar_sensor(const char *json);
// Publicação retida genérica (porteiro/contexto/feriados). Ignorada sem conexão: quem chama republica ao conectar.
void sinc_publicar_retido(const char *topico, const char *txt);
