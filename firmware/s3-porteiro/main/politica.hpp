#pragma once

// Regra de acesso da sala de aula (docs/sala-de-aula.md), como função pura: sem relógio, rede nem flash. As entradas
// são explícitas (política já interpretada, instante local, feriados), para rodar igual na placa e no teste de host
// (test_host/).

#include <map>
#include <set>
#include <string>
#include <vector>

namespace politica {

struct Faixa {
    int ini = 0, fim = 0; // minutos desde 00:00, fim exclusivo
};

struct Horario {
    int dia = 0; // 0 = domingo ... 6 = sábado
    Faixa faixa;
};

struct Excecao {
    std::string data; // "AAAA-MM-DD"
    Faixa faixa;      // sem inicio/fim no JSON: o dia todo
    bool liberar = false; // false = bloquear
};

struct Turma {
    int id = 0;
    std::string codigo;
    std::vector<Horario> horarios;
    std::set<int> pessoas;
    std::vector<Excecao> excecoes;
    int antes = -1, depois = -1; // tolerância própria da turma; -1 = usa a da política
};

struct Politica {
    int versao = 0;
    long long gerado_em = 0;
    std::string sala;
    int antes = 15, depois = 15; // tolerância em minutos
    std::set<int> livres;
    std::map<std::string, int> tags; // UID (hex maiúsculo) -> pessoa
    std::vector<Turma> turmas;
};

// Instante no fuso de Brasília (UTC−3).
struct Instante {
    std::string data; // "AAAA-MM-DD"
    int dia_semana = 0; // 0 = domingo
    int minuto = 0;     // 0..1439
};

struct Contexto {
    bool relogio_ok = false;
    bool tem_politica = false;
    Instante agora;
    const std::set<std::string> *feriados = nullptr; // datas "AAAA-MM-DD"; nulo ou vazio = nenhum feriado conhecido
};

struct Decisao {
    bool liberado = false;
    const char *motivo = "desconhecido"; // livre, horario, excecao, aula_cancelada, feriado, fora_do_horario,
                                         // sem_turma, desconhecido, sem_relogio, sem_politica
    int turma_id = -1;                   // turma que liberou ou que deu o motivo da recusa (-1 = nenhuma)
    std::string turma_codigo;
};

// Interpreta o JSON de porteiro/politica. false (e erro preenchido) se inválido; a política anterior continua valendo.
bool interpretar(const char *json, size_t len, Politica &out, std::string &erro);

// pessoa < 0 = rosto ou tag não reconhecidos.
Decisao decidir(const Politica &p, const Contexto &c, int pessoa);

// Modo da sala (enlace_modo_t): 0 = fechada, 1 = aula (alguma turma liberando agora), 2 = falha segura.
int modo_sala(const Politica &p, const Contexto &c);

// "HH:MM" -> minutos; -1 se inválido.
int minutos(const char *hhmm);

} // namespace politica
