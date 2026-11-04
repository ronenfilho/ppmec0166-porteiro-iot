#include "politica.hpp"

#include "cJSON.h"
#include <cctype>
#include <cstdio>
#include <cstring>

namespace politica {

namespace {

constexpr int SEMANA = 7 * 1440;

enum class Resultado { Bloqueada, Excecao, Feriado, Horario, Fora };

bool cobre(const Faixa &f, int minuto)
{
    return minuto >= f.ini && minuto < f.fim;
}

// Horário semanal com tolerância; a faixa pode atravessar a meia-noite (e o domingo -> sábado).
bool cobre_horario(const Horario &h, int antes, int depois, const Instante &t)
{
    int ini = h.dia * 1440 + h.faixa.ini - antes, fim = h.dia * 1440 + h.faixa.fim + depois;
    int agora = t.dia_semana * 1440 + t.minuto;
    for (int k : {agora, agora + SEMANA, agora - SEMANA}) {
        if (k >= ini && k < fim) {
            return true;
        }
    }
    return false;
}

Resultado avaliar(const Politica &p, const Turma &tu, const Contexto &c)
{
    for (const auto &e : tu.excecoes) {
        if (!e.liberar && e.data == c.agora.data && cobre(e.faixa, c.agora.minuto)) {
            return Resultado::Bloqueada;
        }
    }
    for (const auto &e : tu.excecoes) {
        if (e.liberar && e.data == c.agora.data && cobre(e.faixa, c.agora.minuto)) {
            return Resultado::Excecao;
        }
    }
    if (c.feriados && c.feriados->count(c.agora.data)) {
        return Resultado::Feriado;
    }
    for (const auto &h : tu.horarios) {
        if (cobre_horario(h, tu.antes >= 0 ? tu.antes : p.antes, tu.depois >= 0 ? tu.depois : p.depois, c.agora)) {
            return Resultado::Horario;
        }
    }
    return Resultado::Fora;
}

int prioridade(Resultado r)
{
    switch (r) {
    case Resultado::Bloqueada: return 3;
    case Resultado::Feriado: return 2;
    default: return 1;
    }
}

const char *motivo(Resultado r)
{
    switch (r) {
    case Resultado::Bloqueada: return "aula_cancelada";
    case Resultado::Excecao: return "excecao";
    case Resultado::Feriado: return "feriado";
    case Resultado::Horario: return "horario";
    default: return "fora_do_horario";
    }
}

bool faixa_json(const cJSON *o, Faixa &f, bool opcional)
{
    const cJSON *i = cJSON_GetObjectItem(o, "inicio"), *e = cJSON_GetObjectItem(o, "fim");
    if (opcional && !i && !e) {
        f = {0, 1440};
        return true;
    }
    if (!cJSON_IsString(i) || !cJSON_IsString(e)) {
        return false;
    }
    f.ini = minutos(i->valuestring);
    f.fim = minutos(e->valuestring);
    if (e->valuestring && strcmp(e->valuestring, "24:00") == 0) {
        f.fim = 1440;
    }
    return f.ini >= 0 && f.fim > f.ini;
}

bool data_valida(const char *s)
{
    int a, m, d;
    char resto;
    return s && strlen(s) == 10 && sscanf(s, "%4d-%2d-%2d%c", &a, &m, &d, &resto) == 3 && m >= 1 && m <= 12 &&
        d >= 1 && d <= 31;
}

bool ids(const cJSON *arr, std::set<int> &out)
{
    if (!arr) {
        return true;
    }
    if (!cJSON_IsArray(arr)) {
        return false;
    }
    const cJSON *it;
    cJSON_ArrayForEach(it, arr)
    {
        if (!cJSON_IsNumber(it)) {
            return false;
        }
        out.insert(it->valueint);
    }
    return true;
}

// {"antes":15,"depois":15}, cada campo opcional, de 0 a 240 min. Ausente = mantém os valores de entrada.
bool tolerancia_json(const cJSON *tol, int &antes, int &depois)
{
    if (!tol) {
        return true;
    }
    const cJSON *a = cJSON_GetObjectItem(tol, "antes"), *d = cJSON_GetObjectItem(tol, "depois");
    if (!cJSON_IsObject(tol) || (a && !cJSON_IsNumber(a)) || (d && !cJSON_IsNumber(d))) {
        return false;
    }
    if (a) {
        antes = a->valueint;
    }
    if (d) {
        depois = d->valueint;
    }
    return antes <= 240 && depois <= 240 && (!a || antes >= 0) && (!d || depois >= 0);
}

} // namespace

int minutos(const char *hhmm)
{
    int h, m;
    char resto;
    if (!hhmm || sscanf(hhmm, "%d:%d%c", &h, &m, &resto) != 2 || h < 0 || h > 24 || m < 0 || m > 59 ||
        (h == 24 && m != 0)) {
        return -1;
    }
    return h * 60 + m;
}

bool interpretar(const char *json, size_t len, Politica &out, std::string &erro)
{
    cJSON *j = cJSON_ParseWithLength(json, len);
    Politica p;
    erro.clear();
    auto falha = [&](const char *msg) {
        erro = msg;
        cJSON_Delete(j);
        return false;
    };
    if (!cJSON_IsObject(j)) {
        return falha("JSON invalido");
    }
    const cJSON *v = cJSON_GetObjectItem(j, "versao");
    if (!cJSON_IsNumber(v)) {
        return falha("sem versao");
    }
    p.versao = v->valueint;
    const cJSON *g = cJSON_GetObjectItem(j, "gerado_em");
    if (cJSON_IsNumber(g)) {
        p.gerado_em = (long long)g->valuedouble;
    }
    const cJSON *s = cJSON_GetObjectItem(j, "sala");
    if (cJSON_IsString(s)) {
        p.sala = s->valuestring;
    }
    if (!tolerancia_json(cJSON_GetObjectItem(j, "tolerancia_min"), p.antes, p.depois)) {
        return falha("tolerancia_min invalida");
    }
    if (!ids(cJSON_GetObjectItem(j, "livres"), p.livres)) {
        return falha("livres invalido");
    }
    const cJSON *tags = cJSON_GetObjectItem(j, "tags");
    if (tags) {
        if (!cJSON_IsObject(tags)) {
            return falha("tags invalido");
        }
        const cJSON *it;
        cJSON_ArrayForEach(it, tags)
        {
            if (!cJSON_IsNumber(it) || !it->string || strlen(it->string) > 20) {
                return falha("tag invalida");
            }
            std::string uid = it->string;
            for (char &ch : uid) {
                ch = (char)toupper((unsigned char)ch);
            }
            p.tags[uid] = it->valueint;
        }
    }
    const cJSON *turmas = cJSON_GetObjectItem(j, "turmas");
    if (!cJSON_IsArray(turmas)) {
        return falha("sem turmas");
    }
    const cJSON *tj;
    cJSON_ArrayForEach(tj, turmas)
    {
        Turma t;
        const cJSON *id = cJSON_GetObjectItem(tj, "id"), *cod = cJSON_GetObjectItem(tj, "codigo");
        if (!cJSON_IsNumber(id)) {
            return falha("turma sem id");
        }
        t.id = id->valueint;
        if (cJSON_IsString(cod)) {
            t.codigo = cod->valuestring;
        }
        if (!tolerancia_json(cJSON_GetObjectItem(tj, "tolerancia_min"), t.antes, t.depois)) {
            return falha("tolerancia_min da turma invalida");
        }
        if (!ids(cJSON_GetObjectItem(tj, "pessoas"), t.pessoas)) {
            return falha("pessoas invalido");
        }
        const cJSON *hs = cJSON_GetObjectItem(tj, "horarios"), *h;
        if (hs && !cJSON_IsArray(hs)) {
            return falha("horarios invalido");
        }
        cJSON_ArrayForEach(h, hs)
        {
            Horario x;
            const cJSON *dia = cJSON_GetObjectItem(h, "dia");
            if (!cJSON_IsNumber(dia) || dia->valueint < 0 || dia->valueint > 6 || !faixa_json(h, x.faixa, false)) {
                return falha("horario invalido");
            }
            x.dia = dia->valueint;
            t.horarios.push_back(x);
        }
        const cJSON *es = cJSON_GetObjectItem(tj, "excecoes"), *e;
        if (es && !cJSON_IsArray(es)) {
            return falha("excecoes invalido");
        }
        cJSON_ArrayForEach(e, es)
        {
            Excecao x;
            const cJSON *data = cJSON_GetObjectItem(e, "data"), *tipo = cJSON_GetObjectItem(e, "tipo");
            if (!cJSON_IsString(data) || !data_valida(data->valuestring) || !cJSON_IsString(tipo) ||
                !faixa_json(e, x.faixa, true)) {
                return falha("excecao invalida");
            }
            if (strcmp(tipo->valuestring, "liberar") == 0) {
                x.liberar = true;
            } else if (strcmp(tipo->valuestring, "bloquear") != 0) {
                return falha("excecao com tipo desconhecido");
            }
            x.data = data->valuestring;
            t.excecoes.push_back(x);
        }
        p.turmas.push_back(std::move(t));
    }
    cJSON_Delete(j);
    out = std::move(p);
    return true;
}

Decisao decidir(const Politica &p, const Contexto &c, int pessoa)
{
    Decisao d;
    if (pessoa < 0) {
        d.motivo = "desconhecido";
        return d;
    }
    if (c.tem_politica && p.livres.count(pessoa)) {
        d.liberado = true;
        d.motivo = "livre";
        return d;
    }
    if (!c.tem_politica) {
        d.motivo = "sem_politica";
        return d;
    }
    if (!c.relogio_ok) {
        d.motivo = "sem_relogio";
        return d;
    }
    int melhor = 0;
    for (const auto &t : p.turmas) {
        if (!t.pessoas.count(pessoa)) {
            continue;
        }
        Resultado r = avaliar(p, t, c);
        if (r == Resultado::Excecao || r == Resultado::Horario) {
            d.liberado = true;
            d.motivo = motivo(r);
            d.turma_id = t.id;
            d.turma_codigo = t.codigo;
            return d;
        }
        if (prioridade(r) > melhor) {
            melhor = prioridade(r);
            d.motivo = motivo(r);
            d.turma_id = t.id;
            d.turma_codigo = t.codigo;
        }
    }
    if (!melhor) {
        d.motivo = "sem_turma";
    }
    return d;
}

int modo_sala(const Politica &p, const Contexto &c)
{
    if (!c.tem_politica || !c.relogio_ok) {
        return 2;
    }
    for (const auto &t : p.turmas) {
        Resultado r = avaliar(p, t, c);
        if (r == Resultado::Excecao || r == Resultado::Horario) {
            return 1;
        }
    }
    return 0;
}

} // namespace politica
