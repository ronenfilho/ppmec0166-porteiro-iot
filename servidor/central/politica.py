"""Política de acesso da sala de aula (contrato `porteiro/politica` em docs/sala-de-aula.md).

`montar_politica` gera o JSON retido que o ESP32-S3 usa para decidir a entrada (rosto e RFID).
`decidir` e `avaliar_sala` são a REFERÊNCIA em Python da regra do S3: a central usa para o painel ("status da sala
agora") e os testes usam para fixar o comportamento esperado. Quem decide de verdade é o S3.

Fuso: America/Sao_Paulo, que é UTC−3 fixo (sem horário de verão desde 2019), como no contrato.
"""
import json
import time
from datetime import date, datetime, timedelta, timezone

FUSO = timezone(timedelta(hours=-3))
TOLERANCIA_PADRAO = {"antes": 15, "depois": 15}
LIMITE_BYTES = 16 * 1024  # o S3 aceita até 16 KB
# negado: o motivo mais específico vence
PRIORIDADE = {"aula_cancelada": 3, "feriado": 2, "fora_do_horario": 1}
MOTIVOS = {
    "livre": "professor ou coordenação (entra a qualquer hora)",
    "horario": "no horário da aula",
    "excecao": "exceção: sala liberada",
    "aula_cancelada": "aula cancelada (exceção de bloqueio)",
    "feriado": "feriado",
    "fora_do_horario": "fora do horário da turma",
    "sem_turma": "não está em nenhuma turma",
    "desconhecido": "rosto ou tag não reconhecidos",
    "sem_relogio": "porteiro sem relógio sincronizado",
}


def _min(hhmm):
    h, m = hhmm.split(":")
    return int(h) * 60 + int(m)


def dia_contrato(d: date):
    """0 = domingo … 6 = sábado (o weekday() do Python começa na segunda)."""
    return (d.weekday() + 1) % 7


def montar_politica(banco, versao, sala="Sala de aula", tolerancia=None, hoje=None):
    tol = tolerancia or TOLERANCIA_PADRAO
    hoje = hoje or datetime.now(FUSO).date()
    desde = (hoje - timedelta(days=1)).isoformat()  # exceções passadas não vão: mantém o JSON pequeno
    turmas = []
    for t in banco.listar_turmas():
        item = {
            "id": t["id"],
            "codigo": t["codigo"],
            "nome": t["nome"],
            "professor": t["professor"],
            "horarios": [{"dia": h["dia"], "inicio": h["inicio"], "fim": h["fim"]} for h in t["horarios"]],
            "pessoas": banco.pessoas_da_turma(t["id"]),
            "excecoes": [{"data": e["data"], "inicio": e["inicio"], "fim": e["fim"], "tipo": e["tipo"]}
                         for e in banco.listar_excecoes([t["id"]], desde)],
        }
        # campo opcional: só vai quando a turma usa tolerância diferente da global
        if (t["tolerancia_antes"], t["tolerancia_depois"]) != (tol["antes"], tol["depois"]):
            item["tolerancia_min"] = {"antes": t["tolerancia_antes"], "depois": t["tolerancia_depois"]}
        turmas.append(item)
    return {
        "versao": versao,
        "gerado_em": int(time.time()),
        "sala": sala,
        "tolerancia_min": {"antes": tol["antes"], "depois": tol["depois"]},
        "livres": banco.livres(),
        "tags": banco.tags_ativas(),
        "turmas": turmas,
    }


def serializar(pol):
    return json.dumps(pol, ensure_ascii=False, separators=(",", ":"))


# --- regra de referência (a mesma do S3) ------------------------------------------------------------------------
def avaliar_turma(turma, t: datetime, feriados, tol_global=None):
    """Motivo da turma no instante t: excecao/horario (libera) ou aula_cancelada/feriado/fora_do_horario."""
    tol = turma.get("tolerancia_min") or tol_global or TOLERANCIA_PADRAO
    t = t.astimezone(FUSO)
    data, agora = t.date().isoformat(), t.hour * 60 + t.minute
    exc = [e for e in turma.get("excecoes", []) if e["data"] == data and _min(e["inicio"]) <= agora <= _min(e["fim"])]
    if any(e["tipo"] == "bloquear" for e in exc):
        return "aula_cancelada"
    if any(e["tipo"] == "liberar" for e in exc):
        return "excecao"
    if data in feriados:
        return "feriado"
    dia = dia_contrato(t.date())
    for h in turma.get("horarios", []):
        if h["dia"] == dia and _min(h["inicio"]) - tol["antes"] <= agora <= _min(h["fim"]) + tol["depois"]:
            return "horario"
    return "fora_do_horario"


def decidir(pol, pessoa_id, t: datetime, feriados=(), relogio_ok=True):
    """(resultado, motivo, turma_id) para a pessoa no instante t, como o S3 decide."""
    if pessoa_id is None:
        return "negado", "desconhecido", None
    if pessoa_id in pol.get("livres", []):
        return "liberado", "livre", None
    if not relogio_ok:
        return "negado", "sem_relogio", None
    turmas = [tu for tu in pol.get("turmas", []) if pessoa_id in tu.get("pessoas", [])]
    if not turmas:
        return "negado", "sem_turma", None
    pior, pior_turma = None, None
    for tu in turmas:
        m = avaliar_turma(tu, t, feriados, pol.get("tolerancia_min"))
        if m in ("excecao", "horario"):
            return "liberado", m, tu["id"]
        if pior is None or PRIORIDADE[m] > PRIORIDADE[pior]:
            pior, pior_turma = m, tu["id"]
    return "negado", pior, pior_turma


def proxima_aula(turma, t: datetime, feriados, dias=14):
    """Próxima ocorrência de horário que não é feriado nem aula cancelada (início e fim em epoch)."""
    t = t.astimezone(FUSO)
    for k in range(dias + 1):
        d = t.date() + timedelta(days=k)
        for h in sorted(turma.get("horarios", []), key=lambda h: h["inicio"]):
            if h["dia"] != dia_contrato(d):
                continue
            ini = datetime.combine(d, datetime.min.time(), FUSO) + timedelta(minutes=_min(h["inicio"]))
            fim = datetime.combine(d, datetime.min.time(), FUSO) + timedelta(minutes=_min(h["fim"]))
            if fim < t:
                continue
            if avaliar_turma(turma, ini, feriados) in ("feriado", "aula_cancelada"):
                continue
            return {"inicio": int(ini.timestamp()), "fim": int(fim.timestamp()), "dia": h["dia"],
                    "data": d.isoformat(), "hora": f'{h["inicio"]}–{h["fim"]}'}
    return None


def avaliar_sala(pol, t: datetime, feriados=()):
    """Modo da sala (contrato LoRa ENLACE_MODO): 1 = aula em andamento, 0 = sala fechada; mais o porquê por turma."""
    turmas = []
    for tu in pol.get("turmas", []):
        m = avaliar_turma(tu, t, feriados, pol.get("tolerancia_min"))
        turmas.append({"id": tu["id"], "codigo": tu["codigo"], "nome": tu["nome"], "motivo": m,
                       "liberando": m in ("excecao", "horario"), "descricao": MOTIVOS[m],
                       "proxima_aula": proxima_aula(tu, t, feriados)})
    modo = 1 if any(x["liberando"] for x in turmas) else 0
    return {"modo": modo, "agora": int(t.timestamp()), "feriado_hoje": t.astimezone(FUSO).date().isoformat() in feriados,
            "turmas": turmas}
