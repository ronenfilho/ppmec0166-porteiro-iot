"""Testes do servidor central (MVP). Usam fotos do LFW em ../dados/lfw (base pública, fora do Git).

Rodar: cd servidor && .venv/bin/python -m pytest tests -q
"""
import base64
import io
import json
import sys
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import pytest
from cryptography.fernet import Fernet
from fastapi.testclient import TestClient
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from central.app import criar_app  # noqa: E402
from central.banco import Banco  # noqa: E402
from central.config import Config  # noqa: E402
from central.mqtt import Ponte  # noqa: E402

LFW = Path(__file__).resolve().parents[2] / "dados" / "lfw"
pytestmark = pytest.mark.skipif(not LFW.exists(), reason="LFW ausente (tools/avaliacao/baixar_dados.sh)")
AUTH = ("admin", "teste")


class PonteFalsa:
    conectado = True

    def __init__(self):
        self.pub = []

    def publicar_cadastro(self, pid, nome, vetor, versao):
        self.pub.append(("cadastro", pid, nome, len(vetor), versao))

    def remover_cadastro(self, pid):
        self.pub.append(("remover", pid))

    def publicar_politica(self, nova=True):
        self.pub.append(("politica",))

    def publicar_contexto(self):
        self.pub.append(("contexto",))

    def abrir_porta(self):
        self.pub.append(("abrir",))


def cfg(tmp_path):
    return Config(dados=tmp_path, chave_fotos=Fernet.generate_key(), admin_usuario="admin", admin_senha="teste",
                  mqtt_host="", mqtt_porta=0, mqtt_usuario="", mqtt_senha="", mqtt_ca=None, limiar=0.5)


@pytest.fixture
def cli(tmp_path):
    ponte = PonteFalsa()
    with TestClient(criar_app(cfg(tmp_path), ponte=ponte)) as c:
        c.ponte = ponte
        yield c


def foto(nome, i=1):
    return (LFW / nome / f"{nome}_{i:04d}.jpg").read_bytes()


def cadastrar(cli, nome, dados, **extra):
    campos = {"nome": nome.replace("_", " "), "consentimento": "true"} | extra
    return cli.post("/api/pessoas", data=campos, files={"foto": ("f.jpg", dados, "image/jpeg")}, auth=AUTH)


def test_exige_login(cli):
    assert cli.get("/api/pessoas").status_code == 401
    assert cli.get("/api/pessoas", auth=("admin", "errada")).status_code == 401
    assert cli.get("/api/saude").status_code == 200


def test_cadastro_publica_e_cifra_a_foto(cli, tmp_path):
    r = cadastrar(cli, "George_W_Bush", foto("George_W_Bush"))
    assert r.status_code == 201, r.text
    pid = r.json()["id"]
    assert ("cadastro", pid, "George W Bush", 512 * 4, r.json()["versao_modelo"]) in cli.ponte.pub
    arqs = list((tmp_path / "fotos").iterdir())
    assert len(arqs) == 1 and not arqs[0].read_bytes().startswith(b"\xff\xd8")  # cifrada em repouso
    img = cli.get(f"/api/pessoas/{pid}/foto", auth=AUTH)
    assert img.status_code == 200 and img.content.startswith(b"\xff\xd8")


def test_abrir_porta(cli):
    assert cli.post("/api/porta/abrir").status_code == 401
    assert cli.post("/api/porta/abrir", auth=AUTH).status_code == 200
    assert ("abrir",) in cli.ponte.pub


def test_recusas(cli):
    assert cadastrar(cli, "Sem", foto("George_W_Bush"), consentimento="false").status_code == 422
    vazio = io.BytesIO()
    Image.new("RGB", (320, 240), (128, 128, 128)).save(vazio, "JPEG")
    r = cadastrar(cli, "Ninguem", vazio.getvalue())
    assert r.status_code == 422 and "nenhum rosto" in r.json()["detail"]
    assert cadastrar(cli, "Lixo", b"nao e imagem").status_code == 422


def test_duplicata_e_forcar(cli):
    assert cadastrar(cli, "Colin_Powell", foto("Colin_Powell", 1)).status_code == 201
    r = cadastrar(cli, "Outro nome", foto("Colin_Powell", 2))
    assert r.status_code == 409 and r.json()["detail"]["similaridade"] >= 0.5
    assert cadastrar(cli, "Outro nome", foto("Colin_Powell", 2), forcar="true").status_code == 201


def test_exclusao_em_cascata_anonimiza_eventos(cli, tmp_path):
    pid = cadastrar(cli, "Tony_Blair", foto("Tony_Blair"), tag="04a1b2c3").json()["id"]
    banco = Banco(tmp_path / "central.sqlite3")
    banco.registrar_evento("face", "liberado", pessoa_id=pid, similaridade=0.8)
    assert banco.dono_da_tag("04A1B2C3")["id"] == pid
    assert cli.delete(f"/api/pessoas/{pid}", auth=AUTH).status_code == 200
    assert ("remover", pid) in cli.ponte.pub
    assert banco.dono_da_tag("04A1B2C3") is None
    assert banco.listar_eventos()[0]["pessoa_id"] is None  # histórico mantido, sem a pessoa
    assert not list((tmp_path / "fotos").iterdir())


class ClienteFalso:
    def __init__(self):
        self.pub = []

    def publish(self, topico, payload=None, qos=0, retain=False):
        self.pub.append((topico, payload, retain))


def test_ponte_eventos(tmp_path):
    banco = Banco(tmp_path / "b.sqlite3")
    pid = banco.criar_pessoa("Ana", "x.enc", "h", np.zeros(512, "<f4").tobytes(), "v")
    banco.associar_tag("04A1B2C3", pid)
    ponte = Ponte(cfg(tmp_path), banco)
    ponte.c = ClienteFalso()
    msg = lambda t, d, retain=False: SimpleNamespace(topic=t, payload=json.dumps(d).encode(), retain=retain)  # noqa: E731

    # RFID decidido no S3: a central só registra, sem decisão nem ABRIR
    ponte._evento(None, None, msg("porteiro/eventos", {"metodo": "rfid", "uid": "04a1b2c3", "resultado": "liberado",
                                                       "motivo": "horario", "no": "porteiro-s3"}))
    ponte._evento(None, None, msg("porteiro/eventos", {"metodo": "rfid", "uid": "DEADBEEF", "resultado": "negado",
                                                       "motivo": "desconhecido"}))
    assert not [t for t, *_ in ponte.c.pub if t.startswith("porteiro/rfid") or t == "porteiro/porta/comando"]
    ev = banco.listar_eventos()
    assert [(e["metodo"], e["resultado"], e["pessoa_id"], e["uid"]) for e in ev] == \
        [("rfid", "negado", None, "DEADBEEF"), ("rfid", "liberado", pid, "04A1B2C3")]

    ponte._evento(None, None, msg("porteiro/eventos", {"metodo": "face", "pessoa_id": pid, "similaridade": 0.71,
                                                       "resultado": "liberado", "num_pessoas": 1}))
    ev = banco.listar_eventos()
    assert len(ev) == 3 and ev[0]["metodo"] == "face" and ev[0]["nome"] == "Ana"
    # reconhecido por um cadastro que só existe no S3: o nome informado pelo nó aparece, marcado
    ponte._evento(None, None, msg("porteiro/eventos", {"metodo": "face", "pessoa_id": None, "nome": "Lidia",
                                                       "resultado": "liberado", "similaridade": 0.8}))
    assert banco.listar_eventos()[0]["nome"] == "Lidia (só no porteiro)"
    ponte._evento(None, None, msg("porteiro/eventos", {"metodo": "face", "pessoa_id": None, "resultado": "negado"}))
    assert banco.listar_eventos()[0]["nome"] is None
    # rosto liberado: o S3 já abriu pelo rádio, o servidor não manda comando
    assert [t for t, *_ in ponte.c.pub].count("porteiro/porta/comando") == 0

    ponte._status(None, None, msg("porteiro/porta/status", {"online": True, "aberta": False, "rssi_no": -33}))
    assert {n["id"]: n["tipo"] for n in banco.listar_nos()}["porta"] == "porta-lora"

    # retido órfão (cadastro que não existe no banco) é limpo; o existente fica
    ponte.c.pub.clear()
    ponte._retido(None, None, msg("porteiro/cadastros/999", {"id": 999}, retain=True))
    ponte._retido(None, None, msg(f"porteiro/cadastros/{pid}", {"id": pid}, retain=True))
    assert ponte.c.pub == [("porteiro/cadastros/999", b"", True)]

    ponte._status(None, None, msg("porteiro/porteiro-s3/status", {"online": True, "versao": "abc"}))
    assert {n["id"]: n["online"] for n in banco.listar_nos()}["porteiro-s3"] == 1


def test_cadastro_vindo_do_s3(tmp_path):
    from central.fotos import Fotos
    banco = Banco(tmp_path / "b.sqlite3")
    ponte = Ponte(cfg(tmp_path), banco, Fotos(tmp_path / "fotos", Fernet.generate_key()))
    ponte.c = ClienteFalso()
    v = np.random.default_rng(0).standard_normal(512).astype("<f4")
    d = {"nome": "Bia", "no": "porteiro-s3", "id_local": 851, "consentimento": True,
         "emb": base64.b64encode(v.tobytes()).decode(), "foto": base64.b64encode(foto("George_W_Bush")).decode()}
    sem = SimpleNamespace(topic="porteiro/cadastros/novo", payload=json.dumps(d | {"consentimento": False}).encode(),
                          retain=False)
    ponte._novo(None, None, sem)
    assert banco.listar_pessoas() == []
    ponte._novo(None, None, SimpleNamespace(topic="porteiro/cadastros/novo", payload=json.dumps(d).encode(), retain=False))
    p = banco.listar_pessoas()
    assert len(p) == 1 and p[0]["nome"] == "Bia" and p[0]["origem"] == "s3"
    t, payload, retido = ponte.c.pub[-1]
    r = json.loads(payload)
    assert t == f"porteiro/cadastros/{p[0]['id']}" and retido and r["id_local"] == 851 and r["origem_no"] == "porteiro-s3"
    assert np.array_equal(np.frombuffer(base64.b64decode(r["emb"]), "<f4"), v)


def test_payload_do_contrato():
    from central.mqtt import payload_cadastro
    v = np.arange(512, dtype="<f4")
    d = json.loads(payload_cadastro(7, "Zé", v.tobytes(), "m"))
    assert d["id"] == 7 and d["nome"] == "Zé" and np.array_equal(np.frombuffer(base64.b64decode(d["emb"]), "<f4"), v)
