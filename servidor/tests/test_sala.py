"""Testes da sala de aula (docs/sala-de-aula.md): usuários e permissões, SIGAA, política, exceções, feriados
(cache do S3 e API simulada), eventos com motivo e sensor da porta. Não usam o LFW nem o ONNX (extrator falso).

Rodar: cd servidor && .venv/bin/python -m pytest tests -q
"""
import io
import json
import sys
import urllib.request
from datetime import datetime
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import pytest
from cryptography.fernet import Fernet
from fastapi.testclient import TestClient
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from central import politica as pol  # noqa: E402
from central.app import criar_app  # noqa: E402
from central.banco import Banco  # noqa: E402
from central.config import FERIADOS_BRASILAPI, Config  # noqa: E402
from central.mqtt import Ponte  # noqa: E402
from central.sigaa import CsvInvalido, ler_csv  # noqa: E402

AQUI = Path(__file__).parent
ADMIN = ("admin", "teste")
PROF_A = ("jones", "senha-do-jones")
PROF_B = ("maria", "senha-da-maria")
FUSO = pol.FUSO


class ExtratorFalso:
    """Um vetor aleatório normalizado por foto: nunca parece duplicata."""
    def __init__(self):
        self.rng = np.random.default_rng(1)

    def extrair(self, _jpeg):
        v = self.rng.standard_normal(512).astype("<f4")
        return v / np.linalg.norm(v)


class PonteFalsa:
    conectado = True

    def __init__(self):
        self.pub = []

    def publicar_cadastro(self, pid, nome, vetor, versao, **extra):
        self.pub.append(("cadastro", pid))

    def remover_cadastro(self, pid):
        self.pub.append(("remover", pid))

    def publicar_politica(self, nova=True):
        self.pub.append(("politica",))

    def publicar_contexto(self):
        self.pub.append(("contexto",))

    def abrir_porta(self):
        self.pub.append(("abrir",))

    def politicas(self):
        return self.pub.count(("politica",))


class ClienteFalso:
    def __init__(self):
        self.pub = []

    def publish(self, topico, payload=None, qos=0, retain=False):
        self.pub.append((topico, payload, retain))


def cfg(tmp_path, **extra):
    return Config(dados=tmp_path, chave_fotos=Fernet.generate_key(), admin_usuario="admin", admin_senha="teste",
                  mqtt_host="", mqtt_porta=0, mqtt_usuario="", mqtt_senha="", mqtt_ca=None, limiar=0.5, **extra)


@pytest.fixture
def cli(tmp_path):
    ponte = PonteFalsa()
    with TestClient(criar_app(cfg(tmp_path), ponte=ponte, extrator=ExtratorFalso())) as c:
        c.ponte = ponte
        c.banco = Banco(tmp_path / "central.sqlite3")
        yield c


def jpeg():
    b = io.BytesIO()
    Image.new("RGB", (64, 64), (120, 90, 60)).save(b, "JPEG")
    return b.getvalue()


def cadastrar(cli, nome, matricula="", tag=""):
    r = cli.post("/api/pessoas", data={"nome": nome, "consentimento": "true", "matricula": matricula, "tag": tag},
                 files={"foto": ("f.jpg", jpeg(), "image/jpeg")}, auth=ADMIN)
    assert r.status_code == 201, r.text
    return r.json()["id"]


def criar_professores(cli):
    ids = {}
    for login, senha in (PROF_A, PROF_B):
        r = cli.post("/api/usuarios", json={"login": login, "nome": login.title(), "senha": senha}, auth=ADMIN)
        assert r.status_code == 201, r.text
        ids[login] = r.json()["id"]
    return ids


def criar_turma(cli, auth, codigo="PPMEC0166 - T03", horarios=None):
    r = cli.post("/api/turmas", json={"codigo": codigo, "nome": "Tópicos Avançados em Sistemas Mecatrônicos 3",
                                      "horarios": horarios or [{"dia": 2, "inicio": "10:00", "fim": "11:50"},
                                                               {"dia": 4, "inicio": "10:00", "fim": "11:50"}]},
                 auth=auth)
    assert r.status_code == 201, r.text
    return r.json()["id"]


def enviar_csv(cli, tid, dados, auth, **campos):
    return cli.post(f"/api/turmas/{tid}/alunos/sigaa", data=campos, files={"arquivo": ("lista.csv", dados, "text/csv")},
                    auth=auth)


# --- autenticação e permissões ----------------------------------------------------------------------------------
def test_admin_do_env_e_usuarios_com_hash(cli):
    assert cli.get("/api/eu", auth=ADMIN).json()["perfil"] == "admin"
    criar_professores(cli)
    assert cli.get("/api/eu", auth=PROF_A).json()["perfil"] == "professor"
    assert cli.get("/api/eu", auth=(PROF_A[0], "errada")).status_code == 401
    u = cli.banco.usuario_por_login("jones")
    assert u["senha_hash"].startswith("scrypt$") and PROF_A[1] not in u["senha_hash"]
    # desativado não entra
    cli.put(f"/api/usuarios/{u['id']}", json={"ativo": False}, auth=ADMIN)
    assert cli.get("/api/eu", auth=PROF_A).status_code == 401
    # troca de senha pelo próprio usuário
    cli.put(f"/api/usuarios/{u['id']}", json={"ativo": True}, auth=ADMIN)
    assert cli.put("/api/eu/senha", json={"atual": PROF_A[1], "nova": "nova-senha-1"}, auth=PROF_A).status_code == 200
    assert cli.get("/api/eu", auth=(PROF_A[0], "nova-senha-1")).status_code == 200
    assert cli.get("/api/eu", auth=PROF_A).status_code == 401


def test_professor_so_ve_e_altera_as_proprias_turmas(cli):
    ids = criar_professores(cli)
    ta = criar_turma(cli, PROF_A, "PPMEC0166 - T03")
    tb = criar_turma(cli, PROF_B, "PPMEC2108 - T01")
    assert [t["id"] for t in cli.get("/api/turmas", auth=PROF_A).json()] == [ta]
    assert {t["id"] for t in cli.get("/api/turmas", auth=ADMIN).json()} == {ta, tb}
    assert cli.get(f"/api/turmas/{tb}", auth=PROF_A).status_code == 403
    assert cli.put(f"/api/turmas/{tb}", json={"nome": "x"}, auth=PROF_A).status_code == 403
    assert cli.put(f"/api/turmas/{tb}/horarios", json=[], auth=PROF_A).status_code == 403
    assert enviar_csv(cli, tb, b"Matricula;Nome\n123456;Ze\n", PROF_A).status_code == 403
    assert cli.post(f"/api/turmas/{tb}/excecoes", json={"data": "2099-01-01", "inicio": "10:00", "fim": "11:00",
                                                        "tipo": "liberar"}, auth=PROF_A).status_code == 403
    assert cli.delete(f"/api/turmas/{tb}", auth=PROF_A).status_code == 403
    # exceção da turma B criada pela coordenação: o professor A não vê nem apaga
    e = cli.post(f"/api/turmas/{tb}/excecoes", json={"data": "2099-01-01", "inicio": "10:00", "fim": "11:00",
                                                     "tipo": "liberar"}, auth=ADMIN).json()
    assert cli.get("/api/excecoes", auth=PROF_A).json() == []
    assert cli.delete(f"/api/excecoes/{e['id']}", auth=PROF_A).status_code == 403
    # o professor não transfere turma nem cria para outro
    assert cli.put(f"/api/turmas/{ta}", json={"professor_id": ids["maria"]}, auth=PROF_A).status_code == 403
    assert cli.post("/api/turmas", json={"codigo": "X1", "nome": "X", "professor_id": ids["maria"]},
                    auth=PROF_A).status_code == 403
    # coisas só da coordenação
    for metodo, url in [("get", "/api/usuarios"), ("get", "/api/pessoas"), ("post", "/api/porta/abrir"),
                        ("get", "/api/nos"), ("get", "/api/sensor"), ("get", "/api/politica"),
                        ("get", "/api/simulada/feriados"), ("delete", "/api/tags/04A1B2C3")]:
        assert getattr(cli, metodo)(url, auth=PROF_A).status_code == 403, url
    assert cli.put("/api/contexto", json={"feriados_url": "http://x/{ano}"}, auth=PROF_A).status_code == 403
    # a coordenação mexe em qualquer turma
    assert cli.put(f"/api/turmas/{tb}", json={"nome": "Outra"}, auth=ADMIN).status_code == 200
    assert cli.put(f"/api/turmas/{ta}", json={"professor_id": ids["maria"]}, auth=ADMIN).status_code == 200
    assert cli.get(f"/api/turmas/{ta}", auth=PROF_A).status_code == 403


def test_eventos_filtrados_por_turma_do_professor(cli):
    criar_professores(cli)
    ta, tb = criar_turma(cli, PROF_A, "A1"), criar_turma(cli, PROF_B, "B1")
    cli.banco.registrar_evento("face", "liberado", turma_id=ta, motivo="horario")
    cli.banco.registrar_evento("rfid", "negado", turma_id=tb, motivo="fora_do_horario")
    cli.banco.registrar_evento("face", "negado", motivo="desconhecido")
    assert [e["turma_id"] for e in cli.get("/api/eventos", auth=PROF_A).json()] == [ta]
    assert len(cli.get("/api/eventos", auth=ADMIN).json()) == 3


# --- SIGAA --------------------------------------------------------------------------------------------------------
def test_ler_csv_do_sigaa_latin1_ponto_e_virgula():
    alunos, ignorados = ler_csv((AQUI / "sigaa_exemplo.csv").read_bytes())
    assert [a["matricula"] for a in alunos] == ["241000001", "241000002", "241000003", "241000004"]
    assert alunos[1]["nome"] == "Bruno César Lima" and alunos[2]["email"] is None
    assert [i["motivo"].split(":")[0] for i in ignorados] == ["sem matrícula", "matrícula repetida"]


def test_ler_csv_utf8_virgula_e_discente():
    dados = "﻿Matricula,Discente,Email\n\n200012345,José Ávila,jose@unb.br\n,,\n".encode("utf-8")
    alunos, ignorados = ler_csv(dados)
    assert alunos == [{"matricula": "200012345", "nome": "José Ávila", "email": "jose@unb.br", "linha": 3}]
    assert ignorados == []
    with pytest.raises(CsvInvalido):
        ler_csv(b"Nome;Curso\nAna;Mec\n")


def test_importacao_sigaa_upsert_e_relatorio(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    cadastrar(cli, "Ana Beatriz", matricula="241000001", tag="04A1B2C3")
    cadastrar(cli, "Bruno", matricula="241000002")
    r = enviar_csv(cli, tid, (AQUI / "sigaa_exemplo.csv").read_bytes(), PROF_A)
    assert r.status_code == 200, r.text
    d = r.json()
    assert sorted(d["novos"]) == ["241000001", "241000002", "241000003", "241000004"]
    assert d["atualizados"] == [] and len(d["ignorados"]) == 2
    assert {a["matricula"] for a in d["sem_rosto"]} == {"241000003", "241000004"}
    assert {a["matricula"] for a in d["sem_tag"]} == {"241000002", "241000003", "241000004"}
    # reenvio com um nome corrigido e um aluno a menos: atualiza, não duplica; ausente só sai com substituir
    novo = "Matrícula;Nome\n241000001;Ana Beatriz Souza Lima\n241000002;Bruno César Lima\n241000003;Camila Gonçalves\n"
    d = enviar_csv(cli, tid, novo.encode("latin-1"), PROF_A).json()
    assert d["novos"] == [] and d["atualizados"] == ["241000001"] and d["sem_alteracao"] == 2
    assert d["ausentes_no_arquivo"] == ["241000004"] and d["total_na_turma"] == 4
    d = enviar_csv(cli, tid, novo.encode("latin-1"), PROF_A, substituir="true").json()
    assert d["ausentes_removidos"] and d["total_na_turma"] == 3
    alunos = cli.get(f"/api/turmas/{tid}/alunos", auth=PROF_A).json()
    ana = next(a for a in alunos if a["matricula"] == "241000001")
    assert ana["tem_rosto"] and ana["tem_tag"] and ana["nome"] == "Ana Beatriz Souza Lima"
    assert enviar_csv(cli, tid, b"Nome;Curso\nAna;Mec\n", PROF_A).status_code == 422


# --- política -----------------------------------------------------------------------------------------------------
def test_politica_no_formato_do_contrato(cli):
    ids = criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    p_ana = cadastrar(cli, "Ana", matricula="241000001", tag="04a1b2c3")
    p_bruno = cadastrar(cli, "Bruno", matricula="241000002")
    cadastrar(cli, "Sem turma", matricula="999999")
    p_prof = cadastrar(cli, "Jones (rosto)")
    cli.put(f"/api/usuarios/{ids['jones']}", json={"pessoa_id": p_prof}, auth=ADMIN)
    enviar_csv(cli, tid, "Matrícula;Nome\n241000001;Ana\n241000002;Bruno\n241000003;Sem cadastro\n".encode(), PROF_A)
    cli.post(f"/api/turmas/{tid}/excecoes", json={"data": "2099-11-20", "inicio": "10:00", "fim": "11:50",
                                                  "tipo": "liberar", "motivo": "reposição"}, auth=PROF_A)
    cli.banco.gravar_contexto("politica_versao", 16)
    p = cli.get("/api/politica", auth=ADMIN).json()
    assert set(p) == {"versao", "gerado_em", "sala", "tolerancia_min", "livres", "tags", "turmas"}
    assert p["versao"] == 16 and p["sala"] == "Sala de aula" and p["tolerancia_min"] == {"antes": 15, "depois": 15}
    assert p["livres"] == [p_prof] and p["tags"] == {"04A1B2C3": p_ana}
    t = p["turmas"][0]
    assert t == {"id": tid, "codigo": "PPMEC0166 - T03", "nome": "Tópicos Avançados em Sistemas Mecatrônicos 3",
                 "professor": "Jones", "horarios": [{"dia": 2, "inicio": "10:00", "fim": "11:50"},
                                                    {"dia": 4, "inicio": "10:00", "fim": "11:50"}],
                 "pessoas": [p_ana, p_bruno],
                 "excecoes": [{"data": "2099-11-20", "inicio": "10:00", "fim": "11:50", "tipo": "liberar"}]}


def test_politica_publicada_retida_com_versao_crescente(tmp_path):
    banco = Banco(tmp_path / "b.sqlite3")
    banco.garantir_admin_env("admin")
    ponte = Ponte(cfg(tmp_path), banco)
    ponte.c = ClienteFalso()
    ponte.republicar_tudo()
    ponte.publicar_politica()
    pub = [(json.loads(p), r) for t, p, r in ponte.c.pub if t == "porteiro/politica"]
    assert [d["versao"] for d, _ in pub] == [1, 2] and all(r for _, r in pub)
    ctx = [(json.loads(p), r) for t, p, r in ponte.c.pub if t == "porteiro/contexto/config"]
    assert ctx == [({"feriados_url": FERIADOS_BRASILAPI}, True)]
    assert ("porteiro/rfid/autorizadas", b"", True) in ponte.c.pub  # limpa o retido do contrato antigo
    # reconectar republica a mesma versão (não a incrementa)
    ponte.republicar_tudo()
    assert json.loads([p for t, p, _ in ponte.c.pub if t == "porteiro/politica"][-1])["versao"] == 2


def test_politica_com_60_alunos_cabe_no_s3(tmp_path):
    banco = Banco(tmp_path / "b.sqlite3")
    banco.garantir_admin_env("admin")
    prof = banco.usuario_por_login("admin")["id"]
    for k in range(4):
        tid = banco.criar_turma(f"TURMA{k}", "Turma com nome comprido de disciplina " * 2, prof)
        banco.definir_horarios(tid, [{"dia": d, "inicio": "08:00", "fim": "09:50"} for d in (1, 3, 5)])
        linhas = []
        for i in range(60):
            m = f"24{k:02d}{i:05d}"
            linhas.append({"matricula": m, "nome": f"Aluno {i}", "email": None})
            banco.criar_pessoa(f"Aluno {i}", "x", "h", b"\0" * 2048, "v", matricula=m)
            banco.associar_tag(f"{k:02X}{i:06X}", banco.pessoa_por_matricula(m)["id"])
        banco.importar_alunos(tid, linhas)
    texto = pol.serializar(pol.montar_politica(banco, 1))
    assert len(texto.encode()) < pol.LIMITE_BYTES, len(texto.encode())


def test_toda_mudanca_publica_a_politica(cli):
    criar_professores(cli)
    n = cli.ponte.politicas()
    tid = criar_turma(cli, PROF_A)
    cli.put(f"/api/turmas/{tid}/horarios", json=[{"dia": 1, "inicio": "08:00", "fim": "09:00"}], auth=PROF_A)
    enviar_csv(cli, tid, b"Matricula;Nome\n123456;Ze\n", PROF_A)
    e = cli.post(f"/api/turmas/{tid}/excecoes", json={"data": "2099-01-01", "inicio": "08:00", "fim": "09:00",
                                                      "tipo": "bloquear"}, auth=PROF_A).json()
    cli.delete(f"/api/excecoes/{e['id']}", auth=PROF_A)
    pid = cadastrar(cli, "Zé", matricula="123456")
    cli.post(f"/api/pessoas/{pid}/tags", json={"uid": "AABBCCDD"}, auth=ADMIN)
    cli.delete("/api/tags/AABBCCDD", auth=ADMIN)
    cli.put(f"/api/pessoas/{pid}", json={"matricula": ""}, auth=ADMIN)
    assert cli.ponte.politicas() - n == 9


# --- vínculo avulso de pessoa à turma (coordenação, sem CSV) -------------------------------------------------------
def vincular(cli, tid, pid, auth=ADMIN, **extra):
    return cli.post(f"/api/turmas/{tid}/alunos", json={"pessoa_id": pid, **extra}, auth=auth)


def test_vincular_pessoa_com_matricula(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    pid = cadastrar(cli, "Ana", matricula="241000001", tag="04A1B2C3")
    n = cli.ponte.politicas()
    r = vincular(cli, tid, pid)
    assert r.status_code == 201, r.text
    d = r.json()
    assert d["matricula"] == "241000001" and d["nome"] == "Ana" and d["pessoa_id"] == pid
    assert d["tem_rosto"] and d["tem_tag"] and d["ja_estava"] is False
    assert cli.ponte.politicas() - n == 1
    alunos = cli.get(f"/api/turmas/{tid}/alunos", auth=PROF_A).json()
    assert [a["matricula"] for a in alunos] == ["241000001"]
    # matrícula diferente da que a pessoa já tem: 409; a mesma (formatada) passa
    r = vincular(cli, tid, pid, matricula="241000009")
    assert r.status_code == 409 and "241000001" in r.json()["detail"]
    assert vincular(cli, tid, pid, matricula="24/1000001").status_code == 200
    assert vincular(cli, tid, 999).status_code == 404
    assert vincular(cli, 999, pid).status_code == 404
    assert vincular(cli, tid, pid, matricula="ab").status_code == 422


def test_vincular_pessoa_sem_matricula_gera_interna(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    for i in range(6):
        cadastrar(cli, f"Pessoa {i}")
    pid = cadastrar(cli, "Visitante")
    assert pid == 7
    r = vincular(cli, tid, pid)
    assert r.status_code == 201, r.text
    assert r.json()["matricula"] == "P0007" and r.json()["tem_rosto"]
    assert cli.banco.pessoa(pid)["matricula"] == "P0007"
    # estável: numa segunda turma, usa a mesma
    t2 = criar_turma(cli, PROF_B, "OUTRA")
    assert vincular(cli, t2, pid).json()["matricula"] == "P0007"
    # sem matrícula, com a do corpo: grava a do SIGAA
    r = vincular(cli, tid, 1, matricula="24/1000005")
    assert r.status_code == 201 and r.json()["matricula"] == "241000005"
    assert cli.banco.pessoa(1)["matricula"] == "241000005"


def test_vincular_matricula_do_corpo_ja_usada(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    cadastrar(cli, "Ana", matricula="241000001")
    pid = cadastrar(cli, "Bruno")
    r = vincular(cli, tid, pid, matricula="241000001")
    assert r.status_code == 409 and "Ana" in r.json()["detail"]
    assert cli.banco.pessoa(pid)["matricula"] is None
    assert cli.get(f"/api/turmas/{tid}/alunos", auth=ADMIN).json() == []


def test_vincular_quem_ja_estava_nao_duplica(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    pid = cadastrar(cli, "Ana Beatriz", matricula="241000001")
    enviar_csv(cli, tid, "Matrícula;Nome\n241000001;Ana Beatriz Souza\n".encode(), PROF_A)
    r = vincular(cli, tid, pid)
    assert r.status_code == 200 and r.json()["ja_estava"] is True
    assert r.json()["nome"] == "Ana Beatriz Souza"   # não sobrescreve o nome do SIGAA
    assert len(cli.get(f"/api/turmas/{tid}/alunos", auth=ADMIN).json()) == 1


def test_vincular_so_coordenacao(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    pid = cadastrar(cli, "Ana", matricula="241000001")
    assert vincular(cli, tid, pid, auth=PROF_A).status_code == 403
    assert cli.get(f"/api/turmas/{tid}/alunos", auth=PROF_A).json() == []


def test_vincular_entra_na_politica_e_tirar_sai(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    p_ana = cadastrar(cli, "Ana", matricula="241000001")
    p_vis = cadastrar(cli, "Visitante")
    turma = lambda: cli.get("/api/politica", auth=ADMIN).json()["turmas"][0]  # noqa: E731
    assert turma()["pessoas"] == []
    vincular(cli, tid, p_ana)
    vincular(cli, tid, p_vis)
    assert turma()["pessoas"] == [p_ana, p_vis]
    n = cli.ponte.politicas()
    assert cli.delete(f"/api/turmas/{tid}/alunos/P{p_vis:04d}", auth=ADMIN).status_code == 200
    assert turma()["pessoas"] == [p_ana] and cli.ponte.politicas() - n == 1


# --- regra de referência e exceções -------------------------------------------------------------------------------
POL = {"versao": 1, "livres": [1], "tolerancia_min": {"antes": 15, "depois": 15}, "turmas": [
    {"id": 3, "codigo": "T3", "nome": "T3", "pessoas": [7, 8],
     "horarios": [{"dia": 2, "inicio": "10:00", "fim": "11:50"}],   # terça
     "excecoes": [{"data": "2026-11-12", "inicio": "14:00", "fim": "16:00", "tipo": "liberar"},
                  {"data": "2026-11-17", "inicio": "10:00", "fim": "11:50", "tipo": "bloquear"}]},
    {"id": 4, "codigo": "T4", "nome": "T4", "pessoas": [8], "horarios": [{"dia": 4, "inicio": "10:00", "fim": "11:50"}],
     "excecoes": []}]}


def em(dia, hora):
    return datetime.fromisoformat(f"2026-11-{dia:02d}T{hora}:00").replace(tzinfo=FUSO)


def test_regra_de_acesso_de_referencia():
    assert pol.decidir(POL, 1, em(15, "03:00")) == ("liberado", "livre", None)   # domingo de madrugada
    assert pol.decidir(POL, None, em(10, "10:30")) == ("negado", "desconhecido", None)
    assert pol.decidir(POL, 99, em(10, "10:30")) == ("negado", "sem_turma", None)
    assert pol.decidir(POL, 7, em(10, "09:45")) == ("liberado", "horario", 3)   # terça, 15 min antes
    assert pol.decidir(POL, 7, em(10, "12:05")) == ("liberado", "horario", 3)   # 15 min depois
    assert pol.decidir(POL, 7, em(10, "12:06")) == ("negado", "fora_do_horario", 3)
    assert pol.decidir(POL, 7, em(10, "10:30"), relogio_ok=False) == ("negado", "sem_relogio", None)
    assert pol.decidir(POL, 7, em(12, "15:00")) == ("liberado", "excecao", 3)   # quinta, exceção de liberar
    assert pol.decidir(POL, 7, em(17, "10:30")) == ("negado", "aula_cancelada", 3)
    assert pol.decidir(POL, 7, em(10, "10:30"), {"2026-11-10"}) == ("negado", "feriado", 3)
    # feriado com exceção de liberar: a exceção vence
    assert pol.decidir(POL, 7, em(12, "15:00"), {"2026-11-12"}) == ("liberado", "excecao", 3)
    # pessoa em duas turmas: a segunda libera na quinta; na terça cancelada vence feriado/fora do horário
    assert pol.decidir(POL, 8, em(12, "10:30")) == ("liberado", "horario", 4)
    assert pol.decidir(POL, 8, em(17, "10:30")) == ("negado", "aula_cancelada", 3)


def test_status_da_sala():
    s = pol.avaliar_sala(POL, em(10, "10:30"))
    assert s["modo"] == 1 and [t["motivo"] for t in s["turmas"]] == ["horario", "fora_do_horario"]
    s = pol.avaliar_sala(POL, em(20, "10:30"), {"2026-11-20"})
    assert s["modo"] == 0 and s["feriado_hoje"] and s["turmas"][0]["proxima_aula"]["data"] == "2026-11-24"
    # a próxima aula pula a terça cancelada (17/11)
    assert pol.avaliar_sala(POL, em(16, "12:00"))["turmas"][0]["proxima_aula"]["data"] == "2026-11-24"


def test_excecoes_validacao_e_listagem(cli):
    criar_professores(cli)
    tid = criar_turma(cli, PROF_A)
    base = {"data": "2099-11-20", "inicio": "10:00", "fim": "11:50", "tipo": "liberar"}
    assert cli.post(f"/api/turmas/{tid}/excecoes", json=base | {"tipo": "abrir"}, auth=PROF_A).status_code == 422
    assert cli.post(f"/api/turmas/{tid}/excecoes", json=base | {"fim": "09:00"}, auth=PROF_A).status_code == 422
    assert cli.post(f"/api/turmas/{tid}/excecoes", json=base | {"data": "20/11/2099"}, auth=PROF_A).status_code == 422
    assert cli.post(f"/api/turmas/{tid}/excecoes", json=base | {"data": "2020-01-01"}, auth=PROF_A).status_code == 422
    r = cli.post(f"/api/turmas/{tid}/excecoes", json=base | {"motivo": "Consciência Negra: reposição"}, auth=PROF_A)
    assert r.status_code == 201 and r.json()["criado_por"] == "jones"
    lista = cli.get("/api/excecoes", auth=PROF_A).json()
    assert len(lista) == 1 and lista[0]["turma_codigo"] == "PPMEC0166 - T03"
    assert cli.get(f"/api/turmas/{tid}", auth=PROF_A).json()["excecoes"][0]["tipo"] == "liberar"
    assert cli.delete(f"/api/excecoes/{lista[0]['id']}", auth=PROF_A).status_code == 200
    assert cli.get("/api/excecoes", auth=PROF_A).json() == []


# --- feriados: cache do S3, API simulada e URL ------------------------------------------------------------------
def test_feriados_do_s3_vao_para_o_cache(tmp_path):
    banco = Banco(tmp_path / "b.sqlite3")
    ponte = Ponte(cfg(tmp_path), banco)
    ponte.c = ClienteFalso()
    msg = lambda d: SimpleNamespace(topic="porteiro/contexto/feriados", payload=json.dumps(d).encode(), retain=True)  # noqa: E731
    ponte._feriados(None, None, msg({"ano": 2026, "url": "https://brasilapi.com.br/api/feriados/v1/2026", "ok": True,
                                     "consultado_em": 1793750400, "feriados": [
                                         {"date": "2026-11-15", "name": "Proclamação da República"},
                                         {"date": "2026-11-20", "name": "Dia da Consciência Negra"}]}))
    assert banco.datas_feriado() == {"2026-11-15", "2026-11-20"}
    assert banco.listar_feriados()[1]["nome"] == "Dia da Consciência Negra"
    # consulta que falhou: mantém o cache e registra a falha
    ponte._feriados(None, None, msg({"ano": 2026, "url": "x", "ok": False, "feriados": []}))
    assert len(banco.listar_feriados()) == 2 and banco.ler_contexto("feriados_status")["ok"] is False


def test_api_simulada_e_troca_de_url(cli, tmp_path):
    assert cli.post("/api/simulada/feriados", json={"data": "2026-11-05", "nome": "Feriado da demonstração"},
                    auth=ADMIN).status_code == 201
    cli.post("/api/simulada/feriados", json={"data": "2027-01-01", "nome": "Confraternização"}, auth=ADMIN)
    r = cli.get("/api/simulada/feriados/2026")  # sem login, como a BrasilAPI
    assert r.status_code == 200 and r.json() == [{"date": "2026-11-05", "name": "Feriado da demonstração",
                                                   "type": "national"}]
    cli.banco.guardar_feriados(2026, "u", 1.0, [{"date": "2026-12-25", "name": "Natal"}])
    assert cli.post("/api/simulada/feriados/copiar", auth=ADMIN).json()["copiados"] == 1
    assert cli.delete("/api/simulada/feriados/2026-11-05", auth=ADMIN).status_code == 200
    assert [f["date"] for f in cli.get("/api/simulada/feriados/2026").json()] == ["2026-12-25"]
    # troca da URL pela coordenação: publica porteiro/contexto/config
    url = "http://192.168.0.10:8095/api/simulada/feriados/{ano}"
    assert cli.put("/api/contexto", json={"feriados_url": "http://sem-ano/"}, auth=ADMIN).status_code == 422
    assert cli.put("/api/contexto", json={"feriados_url": url}, auth=ADMIN).status_code == 200
    assert ("contexto",) in cli.ponte.pub and cli.get("/api/contexto", auth=ADMIN).json()["feriados_url"] == url
    assert cli.get("/api/feriados", auth=ADMIN).json()["feriados_url"] == url


def test_listener_da_simulada_na_rede_local(tmp_path):
    from central.simulada import ServidorSimulada
    banco = Banco(tmp_path / "b.sqlite3")
    banco.definir_feriado_simulado("2026-11-05", "Amanhã")
    srv = ServidorSimulada(banco, 0, host="127.0.0.1")
    srv.iniciar()
    try:
        base = f"http://127.0.0.1:{srv.porta}"
        with urllib.request.urlopen(f"{base}/api/simulada/feriados/2026") as r:
            assert json.loads(r.read()) == [{"date": "2026-11-05", "name": "Amanhã", "type": "national"}]
        with pytest.raises(urllib.error.HTTPError):  # nada do painel nesse listener
            urllib.request.urlopen(f"{base}/api/pessoas")
    finally:
        srv.parar()


# --- eventos com motivo e sensor ----------------------------------------------------------------------------------
def test_ingestao_de_eventos_com_motivo_e_de_sensor(tmp_path):
    banco = Banco(tmp_path / "b.sqlite3")
    banco.garantir_admin_env("admin")
    tid = banco.criar_turma("T", "T", banco.usuario_por_login("admin")["id"])
    pid = banco.criar_pessoa("Ana", "x", "h", b"\0" * 2048, "v", matricula="1234")
    banco.associar_tag("04A1B2C3", pid)
    ponte = Ponte(cfg(tmp_path), banco)
    ponte.c = ClienteFalso()
    msg = lambda t, d: SimpleNamespace(topic=t, payload=json.dumps(d).encode(), retain=False)  # noqa: E731
    ponte._evento(None, None, msg("porteiro/eventos", {"ts": 1793750400, "metodo": "rfid", "uid": "04a1b2c3",
                                                       "pessoa_id": pid, "resultado": "liberado", "motivo": "horario",
                                                       "turma_id": tid, "feriados_ok": True}))
    ponte._evento(None, None, msg("porteiro/eventos", {"ts": 1793750460, "metodo": "face", "pessoa_id": pid,
                                                       "similaridade": 0.7, "resultado": "negado", "motivo": "feriado",
                                                       "turma_id": tid, "feriados_ok": False}))
    ponte._evento(None, None, msg("porteiro/eventos", {"ts": 12, "metodo": "face", "pessoa_id": None,
                                                       "resultado": "negado", "motivo": "desconhecido",
                                                       "turma_id": None}))
    ev = banco.listar_eventos()
    assert [(e["metodo"], e["motivo"], e["turma_id"], e["feriados_ok"]) for e in ev] == [
        ("face", "desconhecido", None, None), ("face", "feriado", tid, 0), ("rfid", "horario", tid, 1)]
    assert ev[0]["ts"] > 1.6e9  # sem relógio no S3 (ts = uptime): vale a hora da central
    assert ev[2]["uid"] == "04A1B2C3" and ev[2]["turma_codigo"] == "T"
    assert not [t for t, *_ in ponte.c.pub if t == "porteiro/porta/comando"]

    ponte._sensor(None, None, msg("porteiro/porta/sensor", {"ts": 1793750400, "distancia_cm": 87, "presenca": True,
                                                            "aproximacoes": 12, "passagens": 9, "modo": 1}))
    ponte._sensor(None, None, msg("porteiro/porta/sensor", {"ts": 1793750415, "distancia_cm": 65535,
                                                            "presenca": False, "aproximacoes": 12, "passagens": 9,
                                                            "modo": 0}))
    ponte._sensor(None, None, SimpleNamespace(topic="porteiro/porta/sensor", payload=b"lixo", retain=False))
    lt = banco.listar_leituras()
    assert [(x["distancia_cm"], x["presenca"], x["modo"]) for x in lt] == [(None, 0, 0), (87, 1, 1)]
    assert lt[1]["aproximacoes"] == 12 and lt[1]["passagens"] == 9
    assert lt[0]["estado"] is None and lt[0]["contraste_mv"] is None  # payload sem estado: colunas da barreira vazias


def _ponte_barreira(tmp_path):
    banco = Banco(tmp_path / "b.sqlite3")
    ponte = Ponte(cfg(tmp_path), banco)
    ponte.c = ClienteFalso()
    return banco, ponte


def _msg(t, d):
    return SimpleNamespace(topic=t, payload=json.dumps(d).encode(), retain=False)


def test_sensor_barreira_de_laser(tmp_path):
    banco, ponte = _ponte_barreira(tmp_path)
    base = {"luz_mv": 405, "contraste_mv": 424, "cortes": 12, "ultimo_ms": 1600, "uptime_s": 3600, "rssi_dbm": -60}
    ponte._sensor(None, None, _msg("porteiro/porta/sensor", base | {"ts": 1793750400, "estado": "livre"}))
    ponte._sensor(None, None, _msg("porteiro/porta/sensor", base | {"ts": 1793750401, "estado": "cortado",
                                                                    "contraste_mv": 40, "cortes": 13}))
    ponte._sensor(None, None, _msg("porteiro/porta/sensor", base | {"ts": 1793750412, "estado": "falha",
                                                                    "contraste_mv": -5, "cortes": 13}))
    lt = banco.listar_leituras()
    assert [(x["estado"], x["presenca"], x["contraste_mv"], x["cortes"], x["aproximacoes"]) for x in lt] == [
        ("falha", 0, -5, 13, 13), ("cortado", 1, 40, 13, 13), ("livre", 0, 424, 12, 12)]
    x = lt[2]
    assert (x["luz_mv"], x["ultimo_ms"], x["rssi_dbm"], x["ts"], x["distancia_cm"]) == (405, 1600, -60, 1793750400, None)


def test_sensor_barreira_com_campos_nulos_ou_ausentes(tmp_path):
    banco, ponte = _ponte_barreira(tmp_path)
    ponte._sensor(None, None, _msg("porteiro/porta/sensor", {"ts": None, "estado": "cortado", "luz_mv": None,
                                                             "contraste_mv": None, "cortes": None, "ultimo_ms": None,
                                                             "rssi_dbm": None}))
    ponte._sensor(None, None, _msg("porteiro/porta/sensor", {"estado": "livre"}))
    ponte._sensor(None, None, _msg("porteiro/porta/sensor", {"estado": "quebrado", "contraste_mv": "x", "cortes": 3}))
    ponte._sensor(None, None, _msg("porteiro/porta/sensor", {}))
    lt = banco.listar_leituras()
    assert len(lt) == 4 and all(x["ts"] > 1.6e9 for x in lt)  # sem relógio no S3: vale a hora da central
    por_estado = {x["estado"]: x for x in lt}
    assert por_estado["cortado"]["presenca"] == 1 and por_estado["cortado"]["cortes"] is None
    assert por_estado["livre"]["presenca"] == 0
    # estado desconhecido não é gravado como estado; o resto do quadro fica
    estranho = [x for x in lt if x["estado"] is None and x["aproximacoes"] == 3]
    assert len(estranho) == 1 and estranho[0]["contraste_mv"] is None


def test_status_da_porta_com_passagens(tmp_path):
    banco, ponte = _ponte_barreira(tmp_path)
    ponte._status(None, None, _msg("porteiro/porta/status", {"online": True, "aberta": False, "modo": 1,
                                                             "passagens": 7}))
    st = json.loads({n["id"]: n for n in banco.listar_nos()}["porta"]["status"])
    assert st["passagens"] == 7 and st["modo"] == 1
    ponte._status(None, None, _msg("porteiro/porta/status", {"online": True, "passagens": "lixo"}))
    st = json.loads({n["id"]: n for n in banco.listar_nos()}["porta"]["status"])
    assert st["passagens"] is None and "modo" not in st


def test_api_da_barreira_e_sala_agora(cli):
    b = cli.banco
    b.atualizar_no("porta", "porta-lora", True, None, json.dumps({"online": True, "modo": 0, "passagens": 4}))
    b.registrar_leitura(1793750400, estado="cortado", contraste_mv=30, cortes=5, ultimo_ms=None, rssi_dbm=-61)
    lt = cli.get("/api/sensor", auth=ADMIN).json()
    assert lt[0]["estado"] == "cortado" and lt[0]["contraste_mv"] == 30 and lt[0]["rssi_dbm"] == -61
    assert lt[0]["presenca"] == 1 and lt[0]["aproximacoes"] == 5
    s = cli.get("/api/sala/agora", auth=ADMIN).json()
    assert s["ultima_leitura"]["estado"] == "cortado" and s["porta"] == {"modo": 0, "passagens": 4}


def test_migracao_da_tabela_do_sensor(tmp_path):
    import sqlite3
    caminho = tmp_path / "sensor.sqlite3"
    con = sqlite3.connect(caminho)
    con.executescript("""
        CREATE TABLE leituras_sensor (id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL NOT NULL, distancia_cm INTEGER,
                                      presenca INTEGER, aproximacoes INTEGER, passagens INTEGER, modo INTEGER);
        INSERT INTO leituras_sensor (ts, distancia_cm, presenca, aproximacoes, passagens, modo)
            VALUES (1793750000, 87, 1, 12, 9, 1);""")
    con.commit()
    con.close()
    banco = Banco(caminho)
    banco.registrar_leitura(1793750400, estado="livre", luz_mv=405, contraste_mv=424, cortes=1, ultimo_ms=900,
                            rssi_dbm=-60)
    novo, antigo = banco.listar_leituras()
    assert (antigo["distancia_cm"], antigo["presenca"], antigo["passagens"], antigo["estado"]) == (87, 1, 9, None)
    assert (novo["estado"], novo["contraste_mv"], novo["aproximacoes"], novo["presenca"]) == ("livre", 424, 1, 0)


def test_sala_agora_e_pessoa_com_matricula(cli):
    criar_professores(cli)
    criar_turma(cli, PROF_A, horarios=[{"dia": d, "inicio": "00:00", "fim": "23:59"} for d in range(7)])
    criar_turma(cli, PROF_B, "OUTRA")
    s = cli.get("/api/sala/agora", auth=PROF_A).json()
    assert s["modo"] == 1 and len(s["turmas"]) == 1 and s["turmas"][0]["motivo"] == "horario"
    assert len(cli.get("/api/sala/agora", auth=ADMIN).json()["turmas"]) == 2
    pid = cadastrar(cli, "Ana", matricula="24/1000001")
    assert cli.banco.pessoa(pid)["matricula"] == "241000001"
    r = cli.post("/api/pessoas", data={"nome": "B", "consentimento": "true", "matricula": "241000001"},
                 files={"foto": ("f.jpg", jpeg(), "image/jpeg")}, auth=ADMIN)
    assert r.status_code == 409


def test_migracao_de_banco_antigo(tmp_path):
    import sqlite3
    caminho = tmp_path / "antigo.sqlite3"
    con = sqlite3.connect(caminho)
    con.executescript("""
        CREATE TABLE pessoas (id INTEGER PRIMARY KEY AUTOINCREMENT, nome TEXT NOT NULL, ativo INTEGER NOT NULL DEFAULT 1,
                              consentimento_em REAL NOT NULL, criado_em REAL NOT NULL);
        CREATE TABLE eventos (id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL NOT NULL, no_id TEXT,
            metodo TEXT NOT NULL CHECK (metodo IN ('face', 'rfid')), pessoa_id INTEGER REFERENCES pessoas(id),
            resultado TEXT NOT NULL CHECK (resultado IN ('liberado', 'negado')), similaridade REAL,
            num_pessoas INTEGER, latencia_ms REAL);
        INSERT INTO pessoas (nome, consentimento_em, criado_em) VALUES ('Antiga', 1, 1);
        INSERT INTO eventos (ts, metodo, pessoa_id, resultado) VALUES (1, 'face', 1, 'liberado');""")
    con.commit()
    con.close()
    banco = Banco(caminho)
    assert banco.pessoa(1)["nome"] == "Antiga" and banco.pessoa(1)["matricula"] is None
    ev = banco.listar_eventos()
    assert len(ev) == 1 and ev[0]["motivo"] is None and ev[0]["nome"] == "Antiga"
    banco.registrar_evento("rfid", "negado", uid="AB12", motivo="sem_turma")
