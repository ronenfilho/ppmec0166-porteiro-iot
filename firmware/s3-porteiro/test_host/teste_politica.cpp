// Teste de host da regra de acesso (main/politica.cpp), com os casos de docs/sala-de-aula.md.
// Rodar: ./test_host/rodar.sh  (compila com o c++ do sistema e o cJSON do ESP-IDF)
#include "politica.hpp"

#include <cstdio>
#include <cstring>

using namespace politica;

static int falhas = 0, total = 0;

static void confere(const char *caso, const Decisao &d, bool lib, const char *motivo, int turma = -2)
{
    total++;
    bool ok = d.liberado == lib && strcmp(d.motivo, motivo) == 0 && (turma == -2 || d.turma_id == turma);
    if (!ok) {
        falhas++;
    }
    printf("%s %-58s -> %s/%s turma=%d\n", ok ? "ok  " : "FALHA", caso, d.liberado ? "liberado" : "negado", d.motivo,
           d.turma_id);
}

static void confere_modo(const char *caso, int obtido, int esperado)
{
    total++;
    if (obtido != esperado) {
        falhas++;
    }
    printf("%s %-58s -> modo %d\n", obtido == esperado ? "ok  " : "FALHA", caso, obtido);
}

static Contexto ctx(const char *data, int dia, const char *hora, const std::set<std::string> *fer = nullptr)
{
    Contexto c;
    c.relogio_ok = true;
    c.tem_politica = true;
    c.agora = {data, dia, minutos(hora)};
    c.feriados = fer;
    return c;
}

int main()
{
    // Exemplo do documento, mais uma exceção de bloquear e uma segunda turma com a pessoa 9.
    const char *json = R"({
      "versao": 17, "gerado_em": 1793750400, "sala": "Sala de aula",
      "tolerancia_min": {"antes": 15, "depois": 15},
      "livres": [1, 2],
      "tags": {"04a1b2c3": 7},
      "turmas": [
        {"id": 3, "codigo": "PPMEC0166 - T03",
         "horarios": [{"dia": 2, "inicio": "10:00", "fim": "11:50"}, {"dia": 4, "inicio": "10:00", "fim": "11:50"}],
         "pessoas": [7, 8, 9],
         "excecoes": [{"data": "2026-11-20", "inicio": "10:00", "fim": "11:50", "tipo": "liberar"},
                      {"data": "2026-11-12", "inicio": "10:00", "fim": "11:50", "tipo": "bloquear"}]},
        {"id": 5, "codigo": "OUTRA",
         "horarios": [{"dia": 4, "inicio": "14:00", "fim": "16:00"}],
         "pessoas": [9]}
      ]})";
    Politica p;
    std::string erro;
    if (!interpretar(json, strlen(json), p, erro)) {
        printf("FALHA ao interpretar: %s\n", erro.c_str());
        return 1;
    }
    total++;
    printf("%s tag em minusculas normalizada\n", p.tags.count("04A1B2C3") && p.tags["04A1B2C3"] == 7 ? "ok  " : "FALHA");
    std::set<std::string> fer = {"2026-11-20", "2026-11-19"};

    // 2026-11-05 é quinta (4); 2026-11-03 terça (2); 2026-11-12 quinta; 2026-11-19 quinta (feriado de teste);
    // 2026-11-20 sexta (5); 2026-11-08 domingo.
    confere("livre (professor) em qualquer horario", decidir(p, ctx("2026-11-08", 0, "03:00"), 1), true, "livre");
    confere("aluno no horario (qui 10:30)", decidir(p, ctx("2026-11-05", 4, "10:30"), 7), true, "horario", 3);
    confere("tolerancia antes (qui 09:45)", decidir(p, ctx("2026-11-05", 4, "09:45"), 7), true, "horario", 3);
    confere("antes da tolerancia (qui 09:44)", decidir(p, ctx("2026-11-05", 4, "09:44"), 7), false, "fora_do_horario", 3);
    confere("tolerancia depois (qui 12:04)", decidir(p, ctx("2026-11-05", 4, "12:04"), 7), true, "horario", 3);
    confere("depois da tolerancia (qui 12:05)", decidir(p, ctx("2026-11-05", 4, "12:05"), 7), false, "fora_do_horario");
    confere("dia sem aula (dom 10:30)", decidir(p, ctx("2026-11-08", 0, "10:30"), 7), false, "fora_do_horario");
    confere("aula cancelada (qui 12/nov 10:30)", decidir(p, ctx("2026-11-12", 4, "10:30"), 7), false, "aula_cancelada", 3);
    confere("feriado com aula (qui 19/nov 10:30)", decidir(p, ctx("2026-11-19", 4, "10:30", &fer), 7), false, "feriado", 3);
    confere("excecao liberar em feriado (sex 20/nov 10:30)", decidir(p, ctx("2026-11-20", 5, "10:30", &fer), 8), true, "excecao", 3);
    confere("fora da excecao (sex 20/nov 12:30)", decidir(p, ctx("2026-11-20", 5, "12:30", &fer), 8), false, "feriado", 3);
    confere("2a turma libera (qui 14:30, pessoa 9)", decidir(p, ctx("2026-11-05", 4, "14:30"), 9), true, "horario", 5);
    confere("cancelada > fora (qui 12/nov 10:30, pessoa 9)", decidir(p, ctx("2026-11-12", 4, "10:30"), 9), false, "aula_cancelada", 3);
    confere("sem turma", decidir(p, ctx("2026-11-05", 4, "10:30"), 42), false, "sem_turma");
    confere("desconhecido", decidir(p, ctx("2026-11-05", 4, "10:30"), -1), false, "desconhecido");
    Contexto sr = ctx("2026-11-05", 4, "10:30");
    sr.relogio_ok = false;
    confere("sem relogio: aluno negado", decidir(p, sr, 7), false, "sem_relogio");
    confere("sem relogio: livre entra", decidir(p, sr, 2), true, "livre");
    Contexto sp = ctx("2026-11-05", 4, "10:30");
    sp.tem_politica = false;
    confere("sem politica: negado", decidir(Politica{}, sp, 7), false, "sem_politica");
    confere("sem feriados (lista nula): horario vale", decidir(p, ctx("2026-11-19", 4, "10:30", nullptr), 7), true, "horario");

    confere_modo("modo: aula (qui 10:30)", modo_sala(p, ctx("2026-11-05", 4, "10:30")), 1);
    confere_modo("modo: fechada (qui 13:00)", modo_sala(p, ctx("2026-11-05", 4, "13:00")), 0);
    confere_modo("modo: fechada em feriado (qui 19/nov 10:30)", modo_sala(p, ctx("2026-11-19", 4, "10:30", &fer)), 0);
    confere_modo("modo: aula em excecao (sex 20/nov 10:30)", modo_sala(p, ctx("2026-11-20", 5, "10:30", &fer)), 1);
    confere_modo("modo: fechada em cancelada (qui 12/nov 10:30)", modo_sala(p, ctx("2026-11-12", 4, "10:30")), 0);
    confere_modo("modo: seguro sem relogio", modo_sala(p, sr), 2);
    confere_modo("modo: seguro sem politica", modo_sala(Politica{}, sp), 2);

    // Tolerância própria da turma (a central só envia quando difere da global).
    const char *jt = R"({"versao": 2, "tolerancia_min": {"antes": 15, "depois": 15},
      "turmas": [{"id": 4, "tolerancia_min": {"antes": 5, "depois": 0},
                  "horarios": [{"dia": 4, "inicio": "10:00", "fim": "11:50"}], "pessoas": [7]}]})";
    Politica pt;
    total++;
    printf("%s politica com tolerancia por turma interpretada\n", interpretar(jt, strlen(jt), pt, erro) ? "ok  " : "FALHA");
    confere("tolerancia da turma antes (qui 09:55)", decidir(pt, ctx("2026-11-05", 4, "09:55"), 7), true, "horario", 4);
    confere("fora da tolerancia da turma (qui 09:54)", decidir(pt, ctx("2026-11-05", 4, "09:54"), 7), false, "fora_do_horario", 4);
    confere("tolerancia da turma depois 0 (qui 11:50)", decidir(pt, ctx("2026-11-05", 4, "11:50"), 7), false, "fora_do_horario", 4);

    const char *invalidas[] = {"{", "[]", R"({"turmas":[]})", R"({"versao":1})",
                               R"({"versao":1,"turmas":[{"id":1,"horarios":[{"dia":7,"inicio":"10:00","fim":"11:00"}]}]})",
                               R"({"versao":1,"turmas":[{"id":1,"horarios":[{"dia":1,"inicio":"11:00","fim":"10:00"}]}]})",
                               R"({"versao":1,"turmas":[{"id":1,"excecoes":[{"data":"2026-13-01","tipo":"liberar"}]}]})",
                               R"({"versao":1,"turmas":[{"id":1,"excecoes":[{"data":"2026-11-01","tipo":"talvez"}]}]})",
                               R"({"versao":1,"turmas":[{"id":1,"tolerancia_min":{"antes":-5}}]})"};
    for (const char *s : invalidas) {
        Politica q;
        total++;
        bool r = interpretar(s, strlen(s), q, erro);
        if (r) {
            falhas++;
        }
        printf("%s politica invalida recusada: %-40.40s (%s)\n", r ? "FALHA" : "ok  ", s, erro.c_str());
    }
    printf("\n%d/%d casos ok\n", total - falhas, total);
    return falhas ? 1 : 0;
}
