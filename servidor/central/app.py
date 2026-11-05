"""Servidor central do porteiro: API e painel (cadastro, sala de aula), banco e ponte MQTT.

Rodar: uvicorn central.app:app --host 127.0.0.1 --port 8090   (variáveis de ambiente em config.py)
Login HTTP Basic por usuário da tabela `usuarios`:
- coordenação (perfil admin): o admin do .env (CENTRAL_ADMIN_USUARIO / CENTRAL_ADMIN_SENHA) e quem ela criar;
  gerencia professores, pessoas, tags, dispositivos e a URL de feriados, e vê tudo;
- professor: só vê e altera as próprias turmas (horários, alunos do SIGAA, exceções).
Sem login: /api/saude e a API simulada de feriados (GET /api/simulada/feriados/{ano}).
"""
import hashlib
import json
import logging
import re
import secrets
from contextlib import asynccontextmanager
from datetime import date, datetime, timedelta
from pathlib import Path

import numpy as np
from fastapi import Depends, FastAPI, File, Form, HTTPException, Response, UploadFile
from fastapi.responses import FileResponse
from fastapi.security import HTTPBasic, HTTPBasicCredentials
from pydantic import BaseModel

from . import politica as pol_
from . import senhas
from .banco import Banco
from .config import FERIADOS_BRASILAPI, Config
from .fotos import Fotos, reencodar
from .sigaa import CsvInvalido, ler_csv
from .simulada import corpo as corpo_simulada

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(levelname)s %(message)s")
log = logging.getLogger("central.app")
ESTATICO = Path(__file__).parent / "estatico"
MAX_FOTO = 8 * 1024 * 1024
MAX_CSV = 1024 * 1024
HORA = re.compile(r"^([01]\d|2[0-3]):[0-5]\d$")
LOGIN = re.compile(r"^[a-z0-9._-]{3,32}$")
UID = re.compile(r"^[0-9A-F]{4,20}$")


class Tag(BaseModel):
    uid: str


class PessoaEdicao(BaseModel):
    nome: str | None = None
    matricula: str | None = None   # "" remove o vínculo


class UsuarioNovo(BaseModel):
    login: str
    nome: str
    perfil: str = "professor"
    senha: str
    email: str | None = None
    pessoa_id: int | None = None


class UsuarioEdicao(BaseModel):
    nome: str | None = None
    email: str | None = None
    perfil: str | None = None
    senha: str | None = None
    pessoa_id: int | None = None
    desvincular_pessoa: bool = False
    ativo: bool | None = None


class Vinculo(BaseModel):
    pessoa_id: int
    matricula: str | None = None   # só vale se a pessoa ainda não tiver matrícula


class TrocaSenha(BaseModel):
    atual: str
    nova: str


class Horario(BaseModel):
    dia: int
    inicio: str
    fim: str


class TurmaNova(BaseModel):
    codigo: str
    nome: str
    professor_id: int | None = None
    tolerancia_antes: int = 15
    tolerancia_depois: int = 15
    horarios: list[Horario] = []


class TurmaEdicao(BaseModel):
    codigo: str | None = None
    nome: str | None = None
    professor_id: int | None = None
    tolerancia_antes: int | None = None
    tolerancia_depois: int | None = None


class Excecao(BaseModel):
    data: str
    inicio: str
    fim: str
    tipo: str
    motivo: str | None = None


class Contexto(BaseModel):
    feriados_url: str


class FeriadoSimulado(BaseModel):
    data: str
    nome: str = "Feriado simulado"
    tipo: str = "national"


def _data(s):
    try:
        return date.fromisoformat(s).isoformat()
    except (TypeError, ValueError):
        raise HTTPException(422, "data inválida (use AAAA-MM-DD)")


def _intervalo(inicio, fim):
    if not HORA.match(inicio or "") or not HORA.match(fim or ""):
        raise HTTPException(422, "horário inválido (use HH:MM, 24 h)")
    if inicio >= fim:
        raise HTTPException(422, "o início precisa ser antes do fim")


def _tolerancia(v):
    if v is not None and not 0 <= v <= 120:
        raise HTTPException(422, "tolerância entre 0 e 120 minutos")


def _matricula(s):
    m = re.sub(r"[\s./-]", "", s or "")
    if m and not re.fullmatch(r"[0-9A-Za-z]{3,20}", m):
        raise HTTPException(422, "matrícula inválida")
    return m


def criar_app(cfg: Config | None = None, ponte=None, extrator=None):
    estado = {"cache_senhas": {}}

    @asynccontextmanager
    async def ciclo(_app):
        c = cfg or Config.do_ambiente()
        estado["cfg"] = c
        estado["banco"] = Banco(c.dados / "central.sqlite3")
        estado["banco"].garantir_admin_env(c.admin_usuario)
        estado["fotos"] = Fotos(c.dados / "fotos", c.chave_fotos)
        if extrator is None:
            from .embeddings import Extrator
            estado["extrator"] = Extrator()
        else:
            estado["extrator"] = extrator
        simulada = None
        if c.simulada_porta:
            from .simulada import ServidorSimulada
            simulada = ServidorSimulada(estado["banco"], c.simulada_porta)
            simulada.iniciar()
        if ponte is None:
            from .mqtt import Ponte
            estado["ponte"] = Ponte(c, estado["banco"], estado["fotos"])
            estado["ponte"].iniciar()
        else:
            estado["ponte"] = ponte
        yield
        if ponte is None:
            estado["ponte"].parar()
        if simulada:
            simulada.parar()

    app = FastAPI(title="Porteiro IoT: servidor central", lifespan=ciclo)
    basic = HTTPBasic()

    def banco() -> Banco:
        return estado["banco"]

    def mudou():
        """Qualquer mudança que afeta quem entra: publica a política retida com versão nova."""
        estado["ponte"].publicar_politica()

    # --- autenticação --------------------------------------------------------------------------------------------
    def usuario_atual(cred: HTTPBasicCredentials = Depends(basic)):
        c, u = estado["cfg"], banco().usuario_por_login(cred.username)
        ok = False
        if u and u["ativo"]:
            if u["senha_hash"] is None:  # coordenação do .env
                ok = secrets.compare_digest(cred.username.encode(), c.admin_usuario.encode()) and \
                    secrets.compare_digest(cred.password.encode(), c.admin_senha.encode())
            else:
                # o scrypt custa ~50 ms; o painel consulta a cada 5 s, então guarda o acerto enquanto o hash não mudar
                chave = (u["login"], hashlib.sha256(cred.password.encode()).hexdigest())
                ok = estado["cache_senhas"].get(chave) == u["senha_hash"]
                if not ok and senhas.conferir(cred.password, u["senha_hash"]):
                    estado["cache_senhas"][chave] = u["senha_hash"]
                    ok = True
        if not ok:
            raise HTTPException(401, "credenciais inválidas", headers={"WWW-Authenticate": "Basic"})
        return u

    def admin(u=Depends(usuario_atual)):
        if u["perfil"] != "admin":
            raise HTTPException(403, "só a coordenação pode fazer isso")
        return u

    def minhas_turmas(u):
        """None = todas (coordenação); senão os ids das turmas do professor."""
        return None if u["perfil"] == "admin" else [t["id"] for t in banco().listar_turmas(u["id"])]

    def turma_permitida(tid, u):
        t = banco().turma(tid)
        if not t:
            raise HTTPException(404, "turma não encontrada")
        if u["perfil"] != "admin" and t["professor_id"] != u["id"]:
            raise HTTPException(403, "esta turma é de outro professor")
        return t

    def politica_atual():
        c = estado["cfg"]
        return pol_.montar_politica(banco(), banco().ler_contexto("politica_versao", 0), c.sala,
                                    {"antes": c.tolerancia_antes, "depois": c.tolerancia_depois})

    # --- saúde e página ------------------------------------------------------------------------------------------
    @app.get("/api/saude")
    def saude():
        from .embeddings import VERSAO_MODELO
        p = estado["ponte"]
        return {"mqtt": bool(getattr(p, "conectado", False)), "versao_modelo": VERSAO_MODELO,
                "pessoas": len(banco().listar_pessoas()),
                "politica": banco().ler_contexto("politica_publicada")}

    @app.get("/", dependencies=[Depends(usuario_atual)])
    def pagina():
        return FileResponse(ESTATICO / "index.html", headers={"Cache-Control": "no-store"})

    @app.get("/api/eu")
    def eu(u=Depends(usuario_atual)):
        return {k: u[k] for k in ("id", "login", "nome", "email", "perfil", "pessoa_id")} | \
            {"senha_do_env": u["senha_hash"] is None}

    @app.put("/api/eu/senha")
    def trocar_senha(t: TrocaSenha, u=Depends(usuario_atual)):
        if u["senha_hash"] is None:
            raise HTTPException(422, "a senha da coordenação principal fica no arquivo .env do servidor")
        if not senhas.conferir(t.atual, u["senha_hash"]):
            raise HTTPException(422, "senha atual incorreta")
        if len(t.nova) < 8:
            raise HTTPException(422, "a senha nova precisa ter pelo menos 8 caracteres")
        banco().atualizar_usuario(u["id"], senha_hash=senhas.gerar_hash(t.nova))
        return {"ok": True}

    # --- usuários (coordenação) ----------------------------------------------------------------------------------
    @app.get("/api/usuarios", dependencies=[Depends(admin)])
    def listar_usuarios():
        return banco().listar_usuarios()

    def _checar_pessoa(pid):
        if pid is not None and not banco().pessoa(pid):
            raise HTTPException(422, "pessoa não encontrada")

    @app.post("/api/usuarios", dependencies=[Depends(admin)], status_code=201)
    def criar_usuario(n: UsuarioNovo):
        login = n.login.strip().lower()
        if not LOGIN.match(login):
            raise HTTPException(422, "login: 3 a 32 caracteres (letras minúsculas, números, ponto, hífen)")
        if n.perfil not in ("admin", "professor"):
            raise HTTPException(422, "perfil: admin ou professor")
        if not n.nome.strip():
            raise HTTPException(422, "informe o nome")
        if len(n.senha) < 8:
            raise HTTPException(422, "a senha precisa ter pelo menos 8 caracteres")
        if banco().usuario_por_login(login):
            raise HTTPException(409, "já existe um usuário com esse login")
        _checar_pessoa(n.pessoa_id)
        uid = banco().criar_usuario(login, n.nome.strip(), n.perfil, senhas.gerar_hash(n.senha),
                                    (n.email or "").strip() or None, n.pessoa_id)
        if n.pessoa_id is not None:
            mudou()
        return {"id": uid, "login": login}

    @app.put("/api/usuarios/{uid}")
    def editar_usuario(uid: int, e: UsuarioEdicao, quem=Depends(admin)):
        u = banco().usuario(uid)
        if not u:
            raise HTTPException(404, "usuário não encontrado")
        campos = {}
        if e.nome is not None:
            if not e.nome.strip():
                raise HTTPException(422, "informe o nome")
            campos["nome"] = e.nome.strip()
        if e.email is not None:
            campos["email"] = e.email.strip() or None
        if e.perfil is not None:
            if e.perfil not in ("admin", "professor"):
                raise HTTPException(422, "perfil: admin ou professor")
            if u["senha_hash"] is None and e.perfil != "admin":
                raise HTTPException(422, "a coordenação do .env continua admin")
            campos["perfil"] = e.perfil
        if e.senha:
            if u["senha_hash"] is None:
                raise HTTPException(422, "a senha da coordenação principal fica no arquivo .env do servidor")
            if len(e.senha) < 8:
                raise HTTPException(422, "a senha precisa ter pelo menos 8 caracteres")
            campos["senha_hash"] = senhas.gerar_hash(e.senha)
        if e.desvincular_pessoa:
            campos["pessoa_id"] = None
        elif e.pessoa_id is not None:
            _checar_pessoa(e.pessoa_id)
            campos["pessoa_id"] = e.pessoa_id
        if e.ativo is not None:
            if uid == quem["id"] and not e.ativo:
                raise HTTPException(422, "você não pode desativar o próprio usuário")
            campos["ativo"] = int(e.ativo)
        banco().atualizar_usuario(uid, **campos)
        if {"pessoa_id", "ativo", "nome"} & campos.keys():
            mudou()  # livres e o nome do professor estão na política
        return {"id": uid}

    @app.delete("/api/usuarios/{uid}")
    def excluir_usuario(uid: int, quem=Depends(admin)):
        u = banco().usuario(uid)
        if not u:
            raise HTTPException(404, "usuário não encontrado")
        if uid == quem["id"] or u["senha_hash"] is None:
            raise HTTPException(422, "este usuário não pode ser excluído")
        if banco().listar_turmas(uid):
            raise HTTPException(409, "o professor tem turmas: transfira ou exclua as turmas antes")
        banco().excluir_usuario(uid)
        mudou()
        return {"excluido": uid}

    # --- pessoas, fotos e tags (coordenação) ---------------------------------------------------------------------
    @app.get("/api/pessoas", dependencies=[Depends(admin)])
    def listar():
        return banco().listar_pessoas()

    @app.post("/api/pessoas", dependencies=[Depends(admin)], status_code=201)
    def cadastrar(nome: str = Form(...), consentimento: bool = Form(False), foto: UploadFile = File(...),
                  tag: str = Form(""), forcar: bool = Form(False), matricula: str = Form("")):
        from .embeddings import SemRosto, VariosRostos
        from .embeddings import VERSAO_MODELO
        nome = nome.strip()
        if not nome:
            raise HTTPException(422, "informe o nome")
        if not consentimento:
            raise HTTPException(422, "o cadastro exige o consentimento explícito da pessoa (LGPD, dado biométrico)")
        matricula = _matricula(matricula)
        if matricula and banco().pessoa_por_matricula(matricula):
            raise HTTPException(409, "já existe uma pessoa com essa matrícula")
        uid_tag = tag.strip().upper()
        if uid_tag and not UID.match(uid_tag):
            raise HTTPException(422, "UID da tag inválido (hexadecimal)")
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
        # aviso de duplicata: a pessoa parece já estar cadastrada (mesmo limiar do porteiro)
        ativos = banco().embeddings_ativos()
        if ativos and not forcar:
            G = np.stack([np.frombuffer(r["vetor"], "<f4") for r in ativos])
            s = G @ emb
            j = int(s.argmax())
            if s[j] >= estado["cfg"].limiar:
                raise HTTPException(409, {"mensagem": f"parece já cadastrada como '{ativos[j]['nome']}'",
                                          "pessoa_id": ativos[j]["id"], "similaridade": round(float(s[j]), 3)})
        arquivo, sha = estado["fotos"].guardar(jpeg)
        pid = banco().criar_pessoa(nome, arquivo, sha, emb.tobytes(), VERSAO_MODELO, matricula=matricula or None)
        if uid_tag:
            banco().associar_tag(uid_tag, pid)
        estado["ponte"].publicar_cadastro(pid, nome, emb.tobytes(), VERSAO_MODELO)
        mudou()
        return {"id": pid, "nome": nome, "versao_modelo": VERSAO_MODELO, "matricula": matricula or None}

    @app.put("/api/pessoas/{pid}", dependencies=[Depends(admin)])
    def editar_pessoa(pid: int, e: PessoaEdicao):
        p = banco().pessoa(pid)
        if not p:
            raise HTTPException(404, "pessoa não encontrada")
        nome = e.nome.strip() if e.nome is not None else None
        if nome == "":
            raise HTTPException(422, "informe o nome")
        mat = _matricula(e.matricula) if e.matricula is not None else None
        if mat:
            outra = banco().pessoa_por_matricula(mat)
            if outra and outra["id"] != pid:
                raise HTTPException(409, f"a matrícula já é de {outra['nome']} (#{outra['id']})")
        banco().atualizar_pessoa(pid, nome, mat)
        if nome and nome != p["nome"]:
            emb = [r for r in banco().embeddings_ativos() if r["id"] == pid]
            if emb:
                estado["ponte"].publicar_cadastro(pid, nome, emb[0]["vetor"], emb[0]["versao_modelo"])
        mudou()
        return banco().pessoa(pid)

    @app.get("/api/pessoas/{pid}/foto", dependencies=[Depends(admin)])
    def foto(pid: int):
        arqs = banco().arquivos_da_pessoa(pid)
        if not arqs:
            raise HTTPException(404, "sem foto")
        return Response(estado["fotos"].ler(arqs[0]), media_type="image/jpeg",
                        headers={"Cache-Control": "no-store"})

    @app.delete("/api/pessoas/{pid}", dependencies=[Depends(admin)])
    def excluir(pid: int):
        arqs = banco().arquivos_da_pessoa(pid)
        if not banco().excluir_pessoa(pid):
            raise HTTPException(404, "pessoa não encontrada")
        for a in arqs:
            estado["fotos"].apagar(a)
        estado["ponte"].remover_cadastro(pid)
        mudou()
        return {"excluida": pid}

    @app.post("/api/pessoas/{pid}/tags", dependencies=[Depends(admin)], status_code=201)
    def associar_tag(pid: int, t: Tag):
        if not banco().pessoa(pid):
            raise HTTPException(404, "pessoa não encontrada")
        uid = t.uid.strip().upper()
        if not UID.match(uid):
            raise HTTPException(422, "UID da tag inválido (hexadecimal)")
        banco().associar_tag(uid, pid)
        mudou()
        return {"uid": uid, "pessoa_id": pid}

    @app.delete("/api/tags/{uid}", dependencies=[Depends(admin)])
    def remover_tag(uid: str):
        if not banco().remover_tag(uid.upper()):
            raise HTTPException(404, "tag não encontrada")
        mudou()
        return {"removida": uid.upper()}

    # --- turmas --------------------------------------------------------------------------------------------------
    def _horarios(hs):
        for h in hs:
            if not 0 <= h.dia <= 6:
                raise HTTPException(422, "dia da semana de 0 (domingo) a 6 (sábado)")
            _intervalo(h.inicio, h.fim)
        return [h.model_dump() for h in hs]

    @app.get("/api/turmas")
    def listar_turmas(u=Depends(usuario_atual)):
        return banco().listar_turmas(None if u["perfil"] == "admin" else u["id"])

    @app.post("/api/turmas", status_code=201)
    def criar_turma(n: TurmaNova, u=Depends(usuario_atual)):
        codigo, nome = n.codigo.strip(), n.nome.strip()
        if not codigo or not nome:
            raise HTTPException(422, "informe o código SIGAA e o nome da turma")
        _tolerancia(n.tolerancia_antes)
        _tolerancia(n.tolerancia_depois)
        prof = u["id"]
        if n.professor_id is not None and n.professor_id != u["id"]:
            if u["perfil"] != "admin":
                raise HTTPException(403, "o professor só cria turmas para si")
            if not banco().usuario(n.professor_id):
                raise HTTPException(422, "professor não encontrado")
            prof = n.professor_id
        if banco().turma_por_codigo(codigo):
            raise HTTPException(409, "já existe uma turma com esse código")
        hs = _horarios(n.horarios)
        tid = banco().criar_turma(codigo, nome, prof, n.tolerancia_antes, n.tolerancia_depois)
        banco().definir_horarios(tid, hs)
        mudou()
        return banco().turma(tid) | {"horarios": banco().horarios(tid)}

    @app.get("/api/turmas/{tid}")
    def ver_turma(tid: int, u=Depends(usuario_atual)):
        t = turma_permitida(tid, u)
        hoje = datetime.now(pol_.FUSO).date().isoformat()
        return t | {"horarios": banco().horarios(tid), "alunos": banco().alunos(tid),
                    "excecoes": banco().listar_excecoes([tid], hoje)}

    @app.put("/api/turmas/{tid}")
    def editar_turma(tid: int, e: TurmaEdicao, u=Depends(usuario_atual)):
        t = turma_permitida(tid, u)
        _tolerancia(e.tolerancia_antes)
        _tolerancia(e.tolerancia_depois)
        if e.professor_id is not None and e.professor_id != t["professor_id"]:
            if u["perfil"] != "admin":
                raise HTTPException(403, "só a coordenação transfere a turma para outro professor")
            if not banco().usuario(e.professor_id):
                raise HTTPException(422, "professor não encontrado")
        codigo = e.codigo.strip() if e.codigo is not None else None
        if codigo is not None:
            outra = banco().turma_por_codigo(codigo)
            if not codigo or (outra and outra["id"] != tid):
                raise HTTPException(409, "código vazio ou já usado por outra turma")
        banco().atualizar_turma(tid, codigo=codigo, nome=(e.nome.strip() or None) if e.nome is not None else None,
                                professor_id=e.professor_id, tolerancia_antes=e.tolerancia_antes,
                                tolerancia_depois=e.tolerancia_depois)
        mudou()
        return banco().turma(tid)

    @app.delete("/api/turmas/{tid}")
    def excluir_turma(tid: int, u=Depends(usuario_atual)):
        turma_permitida(tid, u)
        banco().excluir_turma(tid)
        mudou()
        return {"excluida": tid}

    @app.put("/api/turmas/{tid}/horarios")
    def definir_horarios(tid: int, hs: list[Horario], u=Depends(usuario_atual)):
        turma_permitida(tid, u)
        banco().definir_horarios(tid, _horarios(hs))
        mudou()
        return banco().horarios(tid)

    @app.get("/api/turmas/{tid}/alunos")
    def alunos(tid: int, u=Depends(usuario_atual)):
        turma_permitida(tid, u)
        return banco().alunos(tid)

    @app.post("/api/turmas/{tid}/alunos/sigaa")
    def importar_sigaa(tid: int, arquivo: UploadFile = File(...), substituir: bool = Form(False),
                       u=Depends(usuario_atual)):
        t = turma_permitida(tid, u)
        dados = arquivo.file.read(MAX_CSV + 1)
        if len(dados) > MAX_CSV:
            raise HTTPException(413, "arquivo maior que 1 MB")
        try:
            lidos, ignorados = ler_csv(dados)
        except CsvInvalido as e:
            raise HTTPException(422, str(e))
        if not lidos:
            raise HTTPException(422, "nenhum aluno válido no arquivo")
        novos, atualizados, iguais, ausentes = banco().importar_alunos(tid, lidos, substituir)
        lista = banco().alunos(tid)
        mudou()
        return {"turma": t["codigo"], "arquivo": arquivo.filename, "lidos": len(lidos), "novos": novos,
                "atualizados": atualizados, "sem_alteracao": len(iguais), "ignorados": ignorados,
                "ausentes_no_arquivo": ausentes, "ausentes_removidos": bool(substituir and ausentes),
                "total_na_turma": len(lista),
                "sem_rosto": [{"matricula": a["matricula"], "nome": a["nome"]} for a in lista if not a["tem_rosto"]],
                "sem_tag": [{"matricula": a["matricula"], "nome": a["nome"]} for a in lista if not a["tem_tag"]]}

    @app.post("/api/turmas/{tid}/alunos", status_code=201)
    def vincular_pessoa(tid: int, v: Vinculo, resposta: Response, quem=Depends(admin)):
        """Coordenação vincula uma pessoa cadastrada à turma, sem CSV. A ligação continua pela matrícula:
        a da pessoa; ou, se ela não tem, a do corpo; ou uma interna estável P<id com 4 dígitos>."""
        t = banco().turma(tid)
        if not t:
            raise HTTPException(404, "turma não encontrada")
        p = banco().pessoa(v.pessoa_id)
        if not p:
            raise HTTPException(404, "pessoa não encontrada")
        pedida = _matricula(v.matricula) if v.matricula is not None else ""
        mat = p["matricula"]
        if mat:
            if pedida and pedida != mat:
                raise HTTPException(409, f"{p['nome']} já tem a matrícula {mat}; para trocar, edite a pessoa")
        else:
            mat = pedida or f"P{p['id']:04d}"
            outra = banco().pessoa_por_matricula(mat)
            if outra and outra["id"] != p["id"]:
                raise HTTPException(409, f"a matrícula {mat} já é de {outra['nome']} (#{outra['id']})")
            banco().atualizar_pessoa(p["id"], matricula=mat)
        novo = banco().adicionar_aluno(tid, mat, p["nome"])
        if novo:
            log.info("%s vinculou a pessoa #%d (%s, matrícula %s) à turma %s", quem["login"], p["id"], p["nome"], mat,
                     t["codigo"])
        else:
            resposta.status_code = 200
        mudou()
        aluno = next(a for a in banco().alunos(tid) if a["matricula"] == mat)
        return {**dict(aluno), "ja_estava": not novo}

    @app.delete("/api/turmas/{tid}/alunos/{matricula}")
    def remover_aluno(tid: int, matricula: str, u=Depends(usuario_atual)):
        turma_permitida(tid, u)
        if not banco().remover_aluno(tid, matricula):
            raise HTTPException(404, "aluno não está na turma")
        mudou()
        return {"removido": matricula}

    # --- exceções ------------------------------------------------------------------------------------------------
    @app.get("/api/excecoes")
    def listar_excecoes(todas: bool = False, u=Depends(usuario_atual)):
        desde = None if todas else datetime.now(pol_.FUSO).date().isoformat()
        return banco().listar_excecoes(minhas_turmas(u), desde)

    @app.post("/api/turmas/{tid}/excecoes", status_code=201)
    def criar_excecao(tid: int, e: Excecao, u=Depends(usuario_atual)):
        turma_permitida(tid, u)
        data = _data(e.data)
        _intervalo(e.inicio, e.fim)
        if e.tipo not in ("liberar", "bloquear"):
            raise HTTPException(422, "tipo: liberar ou bloquear")
        if data < (datetime.now(pol_.FUSO).date() - timedelta(days=1)).isoformat():
            raise HTTPException(422, "a data já passou")
        eid = banco().criar_excecao(tid, data, e.inicio, e.fim, e.tipo, (e.motivo or "").strip()[:200] or None,
                                    u["login"])
        mudou()
        return banco().excecao(eid)

    @app.delete("/api/excecoes/{eid}")
    def excluir_excecao(eid: int, u=Depends(usuario_atual)):
        e = banco().excecao(eid)
        if not e:
            raise HTTPException(404, "exceção não encontrada")
        turma_permitida(e["turma_id"], u)
        banco().excluir_excecao(eid)
        mudou()
        return {"excluida": eid}

    # --- feriados, contexto e API simulada -----------------------------------------------------------------------
    @app.get("/api/feriados", dependencies=[Depends(usuario_atual)])
    def feriados(todos: bool = False):
        hoje = datetime.now(pol_.FUSO).date().isoformat()
        return {"status": banco().ler_contexto("feriados_status"),
                "feriados_url": banco().ler_contexto("feriados_url", FERIADOS_BRASILAPI),
                "feriados": banco().listar_feriados(None if todos else hoje)}

    @app.get("/api/contexto", dependencies=[Depends(usuario_atual)])
    def contexto():
        c = estado["cfg"]
        return {"feriados_url": banco().ler_contexto("feriados_url", FERIADOS_BRASILAPI),
                "brasilapi_url": FERIADOS_BRASILAPI, "simulada_url": c.simulada_url or None,
                "simulada_porta": c.simulada_porta or None,
                "politica": banco().ler_contexto("politica_publicada"),
                "tolerancia_min": {"antes": c.tolerancia_antes, "depois": c.tolerancia_depois}}

    @app.put("/api/contexto", dependencies=[Depends(admin)])
    def definir_contexto(x: Contexto):
        url = x.feriados_url.strip()
        if not re.match(r"^https?://[^\s]+$", url) or "{ano}" not in url or len(url) > 200:
            raise HTTPException(422, "URL inválida: use http(s)://… com {ano} no lugar do ano")
        banco().gravar_contexto("feriados_url", url)
        estado["ponte"].publicar_contexto()
        return {"feriados_url": url}

    @app.get("/api/simulada/feriados/{ano}")
    def simulada_publica(ano: int):
        """Sem login, mesmo formato da BrasilAPI: [{date, name, type}]."""
        return corpo_simulada(banco(), ano)

    @app.get("/api/simulada/feriados", dependencies=[Depends(admin)])
    def simulada_listar():
        return banco().feriados_simulados()

    @app.post("/api/simulada/feriados", dependencies=[Depends(admin)], status_code=201)
    def simulada_definir(f: FeriadoSimulado):
        data = _data(f.data)
        nome = f.nome.strip()[:80] or "Feriado simulado"
        banco().definir_feriado_simulado(data, nome, f.tipo if f.tipo in ("national", "state", "municipal") else "national")
        return {"date": data, "name": nome}

    @app.delete("/api/simulada/feriados/{data}", dependencies=[Depends(admin)])
    def simulada_remover(data: str):
        if not banco().remover_feriado_simulado(_data(data)):
            raise HTTPException(404, "data não está na API simulada")
        return {"removida": data}

    @app.post("/api/simulada/feriados/copiar", dependencies=[Depends(admin)])
    def simulada_copiar():
        return {"copiados": banco().copiar_feriados_para_simulada()}

    # --- política e status da sala -------------------------------------------------------------------------------
    @app.get("/api/politica", dependencies=[Depends(admin)])
    def ver_politica():
        return politica_atual()

    @app.post("/api/politica/publicar", dependencies=[Depends(admin)])
    def republicar_politica():
        p = estado["ponte"].publicar_politica()
        return {"versao": p["versao"] if isinstance(p, dict) else None}

    @app.get("/api/sala/agora")
    def sala_agora(u=Depends(usuario_atual)):
        agora = datetime.now(pol_.FUSO)
        r = pol_.avaliar_sala(politica_atual(), agora, banco().datas_feriado())
        visiveis = minhas_turmas(u)
        if visiveis is not None:
            r["turmas"] = [t for t in r["turmas"] if t["id"] in visiveis]
        nos = {n["id"]: n for n in banco().listar_nos()}
        leit = banco().listar_leituras(1)
        r["porteiro_online"] = bool(nos.get("porteiro-s3", {}).get("online"))
        r["ultima_leitura"] = leit[0] if leit else None
        try:  # modo e passagens vêm do status retido da porta; a leitura da barreira não traz o modo
            ps = json.loads(nos.get("porta", {}).get("status") or "{}")
        except ValueError:
            ps = {}
        r["porta"] = {"modo": ps.get("modo"), "passagens": ps.get("passagens")} if isinstance(ps, dict) else None
        r["feriados_status"] = banco().ler_contexto("feriados_status")
        return r

    # --- eventos, sensor, porta e nós ----------------------------------------------------------------------------
    @app.get("/api/eventos")
    def eventos(limite: int = 100, u=Depends(usuario_atual)):
        return banco().listar_eventos(min(max(limite, 1), 1000), minhas_turmas(u))

    @app.get("/api/sensor", dependencies=[Depends(admin)])
    def sensor(limite: int = 100):
        return banco().listar_leituras(min(max(limite, 1), 2000))

    @app.post("/api/porta/abrir", dependencies=[Depends(admin)])
    def abrir_porta():
        p = estado["ponte"]
        if not getattr(p, "conectado", False):
            raise HTTPException(503, "broker MQTT desconectado")
        p.abrir_porta()
        return {"pedido": "ABRIR enviado ao porteiro"}

    @app.get("/api/nos", dependencies=[Depends(admin)])
    def nos():
        return banco().listar_nos()

    return app


app = criar_app()
