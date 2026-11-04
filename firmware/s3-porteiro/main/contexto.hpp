#pragma once

// Contexto da regra de acesso da sala (docs/sala-de-aula.md): relógio (SNTP), feriados (consulta HTTPS a uma API web,
// com cache na NVS), política das turmas (porteiro/politica, guardada no FAT) e modo da sala enviado ao nó da porta.
//
// - Relógio: SNTP em pool.ntp.org e a.ntp.br, fuso fixo UTC−3 (TZ "<-03>3", sem horário de verão).
// - Feriados: GET na URL de porteiro/contexto/config (padrão CONFIG_PORTEIRO_FERIADOS_URL, `{ano}` substituído pelo
//   ano corrente) no boot (depois do relógio), 1x por dia e quando a URL muda; nova tentativa a cada 10 min em erro.
//   Resultado retido em porteiro/contexto/feriados. A última lista válida do ano fica na NVS e vale offline.
// - Política: último JSON válido de porteiro/politica, em /storage/politica.json (até 16 KB: não cabe na NVS de 20 KB,
//   e aumentar a NVS moveria a partição dos cadastros). Mensagem vazia ou inválida não apaga a anterior.
// - Modo: calculado a cada 5 s e quando a política ou os feriados mudam; o quadro ENLACE_MODO vai ao nó da porta na
//   mudança e a cada 60 s.

#include "politica.hpp"
#include <string>

struct cJSON;

struct Acesso {
    politica::Decisao d;
    int pessoa_id = -1;   // id global (servidor central); -1 = desconhecido
    bool feriados_ok = false;
    long long ts = 0;     // epoch do relógio; 0 sem relógio
};

void contexto_start();            // depois de porteiro::init (FAT montado) e lora_start; não depende de rede
void contexto_rede_ok();          // a rede STA conectou: inicia o SNTP e libera a consulta de feriados
void contexto_receber(const std::string &topico, const char *dados, int len); // porteiro/politica e contexto/config
void contexto_mqtt_conectou();    // republica o retido de feriados
bool contexto_relogio_ok();
int contexto_modo();              // enlace_modo_t
Acesso contexto_decidir(int pessoa_id);
Acesso contexto_decidir_tag(const std::string &uid); // pessoa pela tabela tags da política
void contexto_status(cJSON *j);   // campos do /api/status
