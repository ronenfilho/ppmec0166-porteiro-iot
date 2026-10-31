"""Servidor central do porteiro (MVP, etapa 1): API e página de cadastro, banco e ponte MQTT.

Rodar: uvicorn central.app:app --host 0.0.0.0 --port 8090   (variáveis de ambiente em config.py)
Login HTTP Basic (CENTRAL_ADMIN_USUARIO / CENTRAL_ADMIN_SENHA) em tudo, menos em /api/saude.
"""
import logging
import secrets
from contextlib import asynccontextmanager
from pathlib import Path

import numpy as np
from fastapi import Depends, FastAPI, File, Form, HTTPException, Response, UploadFile
from fastapi.responses import FileResponse
from fastapi.security import HTTPBasic, HTTPBasicCredentials
from pydantic import BaseModel

from .banco import Banco
from .config import Config
from .embeddings import VERSAO_MODELO, Extrator, SemRosto, VariosRostos
from .fotos import Fotos, reencodar

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(levelname)s %(message)s")
ESTATICO = Path(__file__).parent / "estatico"
MAX_FOTO = 8 * 1024 * 1024


class Tag(BaseModel):
    uid: str


def criar_app(cfg: Config | None = None, ponte=None, extrator=None):
    estado = {}

    @asynccontextmanager
    async def ciclo(_app):
        c = cfg or Config.do_ambiente()
        estado["cfg"] = c
        estado["banco"] = Banco(c.dados / "central.sqlite3")
        estado["fotos"] = Fotos(c.dados / "fotos", c.chave_fotos)
        estado["extrator"] = extrator or Extrator()
        if ponte is None:
            from .mqtt import Ponte
            estado["ponte"] = Ponte(c, estado["banco"], estado["fotos"])
            estado["ponte"].iniciar()
        else:
            estado["ponte"] = ponte
        yield
        if ponte is None:
            estado["ponte"].parar()

    app = FastAPI(title="Porteiro IoT: servidor central", lifespan=ciclo)
    basic = HTTPBasic()

    def admin(cred: HTTPBasicCredentials = Depends(basic)):
        c = estado["cfg"]
        ok = secrets.compare_digest(cred.username.encode(), c.admin_usuario.encode()) and \
            secrets.compare_digest(cred.password.encode(), c.admin_senha.encode())
        if not ok:
            raise HTTPException(401, "credenciais inválidas", headers={"WWW-Authenticate": "Basic"})

    @app.get("/api/saude")
    def saude():
        p = estado["ponte"]
        return {"mqtt": bool(getattr(p, "conectado", False)), "versao_modelo": VERSAO_MODELO,
                "pessoas": len(estado["banco"].listar_pessoas())}

    @app.get("/", dependencies=[Depends(admin)])
    def pagina():
        return FileResponse(ESTATICO / "index.html")

    @app.get("/api/pessoas", dependencies=[Depends(admin)])
    def listar():
        return estado["banco"].listar_pessoas()

    @app.post("/api/pessoas", dependencies=[Depends(admin)], status_code=201)
    def cadastrar(nome: str = Form(...), consentimento: bool = Form(False), foto: UploadFile = File(...),
                  tag: str = Form(""), forcar: bool = Form(False)):
        nome = nome.strip()
        if not nome:
            raise HTTPException(422, "informe o nome")
        if not consentimento:
            raise HTTPException(422, "o cadastro exige o consentimento explícito da pessoa (LGPD, dado biométrico)")
        dados = foto.file.read(MAX_FOTO + 1)
        if len(dados) > MAX_FOTO:
            raise HTTPException(413, "foto maior que 8 MB")
        try:
            jpeg = reencodar(dados)
        except Exception:
            raise HTTPException(422, "arquivo de imagem inválido")
        try:
            emb = estado["extrator"].extrair(jpeg)
        except (SemRosto, VariosRostos) as e:
            raise HTTPException(422, str(e))
        banco = estado["banco"]
        # aviso de duplicata: a pessoa parece já estar cadastrada (mesmo limiar do porteiro)
        ativos = banco.embeddings_ativos()
        if ativos and not forcar:
            G = np.stack([np.frombuffer(r["vetor"], "<f4") for r in ativos])
            s = G @ emb
            j = int(s.argmax())
            if s[j] >= estado["cfg"].limiar:
                raise HTTPException(409, {"mensagem": f"parece já cadastrada como '{ativos[j]['nome']}'",
                                          "pessoa_id": ativos[j]["id"], "similaridade": round(float(s[j]), 3)})
        arquivo, sha = estado["fotos"].guardar(jpeg)
        pid = banco.criar_pessoa(nome, arquivo, sha, emb.tobytes(), VERSAO_MODELO)
        if tag.strip():
            banco.associar_tag(tag.strip().upper(), pid)
            estado["ponte"].publicar_autorizadas()
        estado["ponte"].publicar_cadastro(pid, nome, emb.tobytes(), VERSAO_MODELO)
        return {"id": pid, "nome": nome, "versao_modelo": VERSAO_MODELO}

    @app.get("/api/pessoas/{pid}/foto", dependencies=[Depends(admin)])
    def foto(pid: int):
        arqs = estado["banco"].arquivos_da_pessoa(pid)
        if not arqs:
            raise HTTPException(404, "sem foto")
        return Response(estado["fotos"].ler(arqs[0]), media_type="image/jpeg",
                        headers={"Cache-Control": "no-store"})

    @app.delete("/api/pessoas/{pid}", dependencies=[Depends(admin)])
    def excluir(pid: int):
        banco = estado["banco"]
        arqs = banco.arquivos_da_pessoa(pid)
        if not banco.excluir_pessoa(pid):
            raise HTTPException(404, "pessoa não encontrada")
        for a in arqs:
            estado["fotos"].apagar(a)
        estado["ponte"].remover_cadastro(pid)
        estado["ponte"].publicar_autorizadas()
        return {"excluida": pid}

    @app.post("/api/pessoas/{pid}/tags", dependencies=[Depends(admin)], status_code=201)
    def associar_tag(pid: int, t: Tag):
        if not estado["banco"].pessoa(pid):
            raise HTTPException(404, "pessoa não encontrada")
        uid = t.uid.strip().upper()
        if not uid:
            raise HTTPException(422, "UID vazio")
        estado["banco"].associar_tag(uid, pid)
        estado["ponte"].publicar_autorizadas()
        return {"uid": uid, "pessoa_id": pid}

    @app.delete("/api/tags/{uid}", dependencies=[Depends(admin)])
    def remover_tag(uid: str):
        if not estado["banco"].remover_tag(uid.upper()):
            raise HTTPException(404, "tag não encontrada")
        estado["ponte"].publicar_autorizadas()
        return {"removida": uid.upper()}

    @app.get("/api/eventos", dependencies=[Depends(admin)])
    def eventos(limite: int = 100):
        return estado["banco"].listar_eventos(min(max(limite, 1), 1000))

    @app.post("/api/porta/abrir", dependencies=[Depends(admin)])
    def abrir_porta():
        p = estado["ponte"]
        if not getattr(p, "conectado", False):
            raise HTTPException(503, "broker MQTT desconectado")
        p.abrir_porta()
        return {"pedido": "ABRIR enviado ao porteiro"}

    @app.get("/api/nos", dependencies=[Depends(admin)])
    def nos():
        return estado["banco"].listar_nos()

    return app


app = criar_app()
