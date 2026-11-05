"""Banco SQLite do servidor central (esquema da §4 do backlog da entrega + sala de aula, docs/sala-de-aula.md).

As fotos ficam fora do banco, em arquivos cifrados (fotos.py); aqui só o caminho e o hash.
A exclusão de uma pessoa apaga fotos, embeddings e tags e anonimiza os eventos (pessoa_id nulo), sem apagar o histórico.

Sala de aula (nov/2026): usuários (coordenação e professores), turmas, horários, alunos (vinculados a `pessoas` pela
matrícula), exceções, feriados (cache do que o S3 consultou), feriados da API simulada, leituras da barreira de laser da porta e
`contexto` (chave/valor: versão da política, URL de feriados, estado da última consulta de feriados).
A migração só acrescenta tabelas e colunas: um banco antigo abre sem perder nada.
"""
import json
import sqlite3
import threading
import time
from pathlib import Path

ESQUEMA = """
PRAGMA foreign_keys = ON;
CREATE TABLE IF NOT EXISTS pessoas (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    nome TEXT NOT NULL,
    ativo INTEGER NOT NULL DEFAULT 1,
    consentimento_em REAL NOT NULL,
    criado_em REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS fotos (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    pessoa_id INTEGER NOT NULL REFERENCES pessoas(id) ON DELETE CASCADE,
    arquivo TEXT NOT NULL,
    sha256 TEXT NOT NULL,
    criado_em REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS embeddings (
    pessoa_id INTEGER NOT NULL REFERENCES pessoas(id) ON DELETE CASCADE,
    foto_id INTEGER NOT NULL REFERENCES fotos(id) ON DELETE CASCADE,
    vetor BLOB NOT NULL,              -- 512 float32 little-endian, L2-normalizado
    versao_modelo TEXT NOT NULL,
    origem TEXT NOT NULL CHECK (origem IN ('servidor', 's3')),
    PRIMARY KEY (pessoa_id, foto_id)
);
CREATE TABLE IF NOT EXISTS tags_rfid (
    uid TEXT PRIMARY KEY,
    pessoa_id INTEGER NOT NULL REFERENCES pessoas(id) ON DELETE CASCADE,
    ativa INTEGER NOT NULL DEFAULT 1,
    criado_em REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS nos (
    id TEXT PRIMARY KEY,
    tipo TEXT NOT NULL,
    ultimo_contato REAL,
    online INTEGER,
    versao_firmware TEXT,
    status TEXT
);
CREATE TABLE IF NOT EXISTS eventos (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    ts REAL NOT NULL,
    no_id TEXT,
    metodo TEXT NOT NULL CHECK (metodo IN ('face', 'rfid')),
    pessoa_id INTEGER REFERENCES pessoas(id) ON DELETE SET NULL,
    resultado TEXT NOT NULL CHECK (resultado IN ('liberado', 'negado')),
    similaridade REAL,
    num_pessoas INTEGER,
    latencia_ms REAL
);
CREATE INDEX IF NOT EXISTS eventos_ts ON eventos(ts);

-- sala de aula (nov/2026) -------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS usuarios (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    login TEXT NOT NULL UNIQUE,
    nome TEXT NOT NULL,
    email TEXT,
    perfil TEXT NOT NULL CHECK (perfil IN ('admin', 'professor')),
    senha_hash TEXT,                  -- NULL só no admin do .env (CENTRAL_ADMIN_SENHA)
    pessoa_id INTEGER REFERENCES pessoas(id) ON DELETE SET NULL,  -- rosto/tag do usuário: entra em `livres`
    ativo INTEGER NOT NULL DEFAULT 1,
    criado_em REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS turmas (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    codigo TEXT NOT NULL UNIQUE,      -- código SIGAA, ex. "PPMEC0166 - T03"
    nome TEXT NOT NULL,
    professor_id INTEGER NOT NULL REFERENCES usuarios(id),
    tolerancia_antes INTEGER NOT NULL DEFAULT 15,
    tolerancia_depois INTEGER NOT NULL DEFAULT 15,
    criado_em REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS horarios (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    turma_id INTEGER NOT NULL REFERENCES turmas(id) ON DELETE CASCADE,
    dia INTEGER NOT NULL CHECK (dia BETWEEN 0 AND 6),   -- 0 = domingo
    inicio TEXT NOT NULL,             -- HH:MM, fuso de Brasília
    fim TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS alunos (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    turma_id INTEGER NOT NULL REFERENCES turmas(id) ON DELETE CASCADE,
    matricula TEXT NOT NULL,          -- vínculo com pessoas.matricula
    nome TEXT NOT NULL,
    email TEXT,
    atualizado_em REAL NOT NULL,
    UNIQUE (turma_id, matricula)
);
CREATE TABLE IF NOT EXISTS excecoes (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    turma_id INTEGER NOT NULL REFERENCES turmas(id) ON DELETE CASCADE,
    data TEXT NOT NULL,               -- AAAA-MM-DD
    inicio TEXT NOT NULL,
    fim TEXT NOT NULL,
    tipo TEXT NOT NULL CHECK (tipo IN ('liberar', 'bloquear')),
    motivo TEXT,
    criado_por TEXT,
    criado_em REAL NOT NULL
);
CREATE TABLE IF NOT EXISTS feriados (
    data TEXT PRIMARY KEY,            -- cache do que o S3 publicou em porteiro/contexto/feriados
    nome TEXT NOT NULL,
    ano INTEGER NOT NULL,
    url TEXT,
    consultado_em REAL
);
CREATE TABLE IF NOT EXISTS feriados_simulados (
    data TEXT PRIMARY KEY,            -- API simulada (mesmo formato da BrasilAPI), editada pela coordenação
    nome TEXT NOT NULL,
    tipo TEXT NOT NULL DEFAULT 'national'
);
CREATE TABLE IF NOT EXISTS leituras_sensor (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    ts REAL NOT NULL,
    distancia_cm INTEGER,             -- NULL = sem leitura (0xFFFF no enlace)
    presenca INTEGER,
    aproximacoes INTEGER,
    passagens INTEGER,
    modo INTEGER
);
CREATE INDEX IF NOT EXISTS leituras_sensor_ts ON leituras_sensor(ts);
CREATE TABLE IF NOT EXISTS contexto (
    chave TEXT PRIMARY KEY,
    valor TEXT
);
"""

# colunas acrescentadas depois da criação das tabelas: (tabela, coluna, definição)
MIGRACOES = [
    ("eventos", "nome_local", "TEXT"),   # 31/out/2026: cadastro que só existe no nó
    ("eventos", "motivo", "TEXT"),       # nov/2026: livre, horario, excecao, feriado, aula_cancelada, ...
    ("eventos", "turma_id", "INTEGER REFERENCES turmas(id) ON DELETE SET NULL"),
    ("eventos", "uid", "TEXT"),
    ("eventos", "feriados_ok", "INTEGER"),
    ("pessoas", "matricula", "TEXT"),
    # 04/nov/2026: barreira de laser (KY-008 + KY-018); as colunas anteriores da tabela continuam
    ("leituras_sensor", "estado", "TEXT"),          # livre, cortado ou falha
    ("leituras_sensor", "luz_mv", "INTEGER"),
    ("leituras_sensor", "contraste_mv", "INTEGER"),
    ("leituras_sensor", "cortes", "INTEGER"),       # acumulado desde o boot da barreira
    ("leituras_sensor", "ultimo_ms", "INTEGER"),    # duração do último corte
    ("leituras_sensor", "rssi_dbm", "INTEGER"),     # sinal da barreira no S3
]


class Banco:
    def __init__(self, caminho: Path):
        caminho.parent.mkdir(parents=True, exist_ok=True)
        self._con = sqlite3.connect(caminho, check_same_thread=False, isolation_level=None)
        self._con.row_factory = sqlite3.Row
        self._con.execute("PRAGMA journal_mode = WAL")
        self._con.executescript(ESQUEMA)
        for tabela, coluna, ddl in MIGRACOES:
            if coluna not in {r[1] for r in self._con.execute(f"PRAGMA table_info({tabela})")}:
                self._con.execute(f"ALTER TABLE {tabela} ADD COLUMN {coluna} {ddl}")
        self._con.execute("CREATE UNIQUE INDEX IF NOT EXISTS pessoas_matricula ON pessoas(matricula) "
                          "WHERE matricula IS NOT NULL")
        self._con.execute("CREATE INDEX IF NOT EXISTS eventos_turma ON eventos(turma_id)")
        self._trava = threading.RLock()  # a API e o cliente MQTT escrevem de threads diferentes

    def _exec(self, sql, args=()):
        with self._trava:
            return self._con.execute(sql, args)

    def _todos(self, sql, args=()):
        with self._trava:
            return [dict(r) for r in self._con.execute(sql, args).fetchall()]

    def _um(self, sql, args=()):
        r = self._todos(sql, args)
        return r[0] if r else None

    # --- pessoas -------------------------------------------------------------------------------------------------
    def criar_pessoa(self, nome, arquivo, sha256, vetor: bytes, versao_modelo, origem="servidor", matricula=None):
        agora = time.time()
        with self._trava:
            cur = self._con.cursor()
            cur.execute("BEGIN")
            try:
                cur.execute("INSERT INTO pessoas (nome, consentimento_em, criado_em, matricula) VALUES (?, ?, ?, ?)",
                            (nome, agora, agora, matricula or None))
                pid = cur.lastrowid
                cur.execute("INSERT INTO fotos (pessoa_id, arquivo, sha256, criado_em) VALUES (?, ?, ?, ?)",
                            (pid, arquivo, sha256, agora))
                fid = cur.lastrowid
                cur.execute("INSERT INTO embeddings VALUES (?, ?, ?, ?, ?)", (pid, fid, vetor, versao_modelo, origem))
                cur.execute("COMMIT")
            except Exception:
                cur.execute("ROLLBACK")
                raise
        return pid

    def listar_pessoas(self):
        return self._todos("""
            SELECT p.id, p.nome, p.matricula, p.ativo, p.criado_em, p.consentimento_em,
                   (SELECT origem FROM embeddings e WHERE e.pessoa_id = p.id LIMIT 1) AS origem,
                   (SELECT group_concat(uid) FROM tags_rfid t WHERE t.pessoa_id = p.id AND t.ativa) AS tags,
                   (SELECT max(ts) FROM eventos e WHERE e.pessoa_id = p.id) AS ultimo_acesso,
                   (SELECT group_concat(DISTINCT tu.codigo) FROM alunos a JOIN turmas tu ON tu.id = a.turma_id
                     WHERE a.matricula = p.matricula) AS turmas,
                   (SELECT u.login FROM usuarios u WHERE u.pessoa_id = p.id LIMIT 1) AS usuario
            FROM pessoas p ORDER BY p.id""")

    def pessoa(self, pid):
        return self._um("SELECT * FROM pessoas WHERE id = ?", (pid,))

    def pessoa_por_matricula(self, matricula):
        return self._um("SELECT * FROM pessoas WHERE matricula = ?", (matricula,))

    def atualizar_pessoa(self, pid, nome=None, matricula=None):
        """matricula "" remove o vínculo; None não mexe."""
        if nome is not None:
            self._exec("UPDATE pessoas SET nome = ? WHERE id = ?", (nome, pid))
        if matricula is not None:
            self._exec("UPDATE pessoas SET matricula = ? WHERE id = ?", (matricula or None, pid))

    def arquivos_da_pessoa(self, pid):
        return [r["arquivo"] for r in self._todos("SELECT arquivo FROM fotos WHERE pessoa_id = ?", (pid,))]

    def excluir_pessoa(self, pid):
        with self._trava:
            cur = self._con.cursor()
            cur.execute("BEGIN")
            cur.execute("UPDATE eventos SET pessoa_id = NULL WHERE pessoa_id = ?", (pid,))
            cur.execute("DELETE FROM pessoas WHERE id = ?", (pid,))  # cascata: fotos, embeddings, tags
            n = cur.rowcount
            cur.execute("COMMIT")
        return n > 0

    def embeddings_ativos(self):
        """(pessoa_id, nome, vetor, versao_modelo) de cada pessoa ativa: é o que vai retido para os nós."""
        return self._todos("""
            SELECT p.id, p.nome, e.vetor, e.versao_modelo FROM pessoas p
            JOIN embeddings e ON e.pessoa_id = p.id
            WHERE p.ativo ORDER BY p.id, e.foto_id""")

    # --- tags RFID -----------------------------------------------------------------------------------------------
    def associar_tag(self, uid, pid):
        self._exec("INSERT OR REPLACE INTO tags_rfid (uid, pessoa_id, ativa, criado_em) VALUES (?, ?, 1, ?)",
                   (uid, pid, time.time()))

    def remover_tag(self, uid):
        return self._exec("DELETE FROM tags_rfid WHERE uid = ?", (uid,)).rowcount > 0

    def dono_da_tag(self, uid):
        return self._um("""SELECT p.id, p.nome FROM tags_rfid t JOIN pessoas p ON p.id = t.pessoa_id
                           WHERE t.uid = ? AND t.ativa AND p.ativo""", (uid,))

    def tags_ativas(self):
        """{uid: pessoa_id} das tags ativas de pessoas ativas (vai na política: o S3 decide o RFID)."""
        return {r["uid"]: r["pessoa_id"] for r in self._todos(
            """SELECT t.uid, t.pessoa_id FROM tags_rfid t JOIN pessoas p ON p.id = t.pessoa_id
               WHERE t.ativa AND p.ativo ORDER BY t.uid""")}

    # --- usuários ------------------------------------------------------------------------------------------------
    def garantir_admin_env(self, login):
        """O admin do .env vira a coordenação: uma linha sem hash (a senha continua sendo a do .env)."""
        if not self.usuario_por_login(login):
            self._exec("""INSERT INTO usuarios (login, nome, perfil, senha_hash, criado_em)
                          VALUES (?, 'Coordenação', 'admin', NULL, ?)""", (login, time.time()))

    def usuario_por_login(self, login):
        return self._um("SELECT * FROM usuarios WHERE login = ?", (login,))

    def usuario(self, uid):
        return self._um("SELECT * FROM usuarios WHERE id = ?", (uid,))

    def listar_usuarios(self):
        return self._todos("""SELECT u.id, u.login, u.nome, u.email, u.perfil, u.pessoa_id, u.ativo, u.criado_em,
                                     p.nome AS pessoa_nome, u.senha_hash IS NULL AS senha_do_env,
                                     (SELECT count(*) FROM turmas t WHERE t.professor_id = u.id) AS turmas
                              FROM usuarios u LEFT JOIN pessoas p ON p.id = u.pessoa_id ORDER BY u.perfil, u.nome""")

    def criar_usuario(self, login, nome, perfil, senha_hash, email=None, pessoa_id=None):
        return self._exec("""INSERT INTO usuarios (login, nome, email, perfil, senha_hash, pessoa_id, criado_em)
                             VALUES (?, ?, ?, ?, ?, ?, ?)""",
                          (login, nome, email, perfil, senha_hash, pessoa_id, time.time())).lastrowid

    def atualizar_usuario(self, uid, **campos):
        permitidos = {"nome", "email", "perfil", "senha_hash", "pessoa_id", "ativo"}
        campos = {k: v for k, v in campos.items() if k in permitidos}
        if campos:
            sets = ", ".join(f"{k} = ?" for k in campos)
            self._exec(f"UPDATE usuarios SET {sets} WHERE id = ?", (*campos.values(), uid))

    def excluir_usuario(self, uid):
        return self._exec("DELETE FROM usuarios WHERE id = ?", (uid,)).rowcount > 0

    def livres(self):
        """Ids de pessoas vinculadas a usuários ativos (professores e coordenação): entram a qualquer hora."""
        return [r["pessoa_id"] for r in self._todos(
            """SELECT DISTINCT u.pessoa_id FROM usuarios u JOIN pessoas p ON p.id = u.pessoa_id
               WHERE u.ativo AND p.ativo ORDER BY u.pessoa_id""")]

    # --- turmas e horários ---------------------------------------------------------------------------------------
    def criar_turma(self, codigo, nome, professor_id, antes=15, depois=15):
        return self._exec("""INSERT INTO turmas (codigo, nome, professor_id, tolerancia_antes, tolerancia_depois,
                             criado_em) VALUES (?, ?, ?, ?, ?, ?)""",
                          (codigo, nome, professor_id, antes, depois, time.time())).lastrowid

    def turma(self, tid):
        return self._um("""SELECT t.*, u.nome AS professor FROM turmas t JOIN usuarios u ON u.id = t.professor_id
                           WHERE t.id = ?""", (tid,))

    def turma_por_codigo(self, codigo):
        return self._um("SELECT * FROM turmas WHERE codigo = ?", (codigo,))

    def atualizar_turma(self, tid, **campos):
        permitidos = {"codigo", "nome", "professor_id", "tolerancia_antes", "tolerancia_depois"}
        campos = {k: v for k, v in campos.items() if k in permitidos and v is not None}
        if campos:
            sets = ", ".join(f"{k} = ?" for k in campos)
            self._exec(f"UPDATE turmas SET {sets} WHERE id = ?", (*campos.values(), tid))

    def excluir_turma(self, tid):
        with self._trava:
            self._con.execute("UPDATE eventos SET turma_id = NULL WHERE turma_id = ?", (tid,))
            return self._con.execute("DELETE FROM turmas WHERE id = ?", (tid,)).rowcount > 0

    def listar_turmas(self, professor_id=None):
        filtro, args = ("WHERE t.professor_id = ?", (professor_id,)) if professor_id is not None else ("", ())
        turmas = self._todos(f"""
            SELECT t.*, u.nome AS professor,
                   (SELECT count(*) FROM alunos a WHERE a.turma_id = t.id) AS alunos,
                   (SELECT count(*) FROM alunos a JOIN pessoas p ON p.matricula = a.matricula
                     WHERE a.turma_id = t.id AND p.ativo) AS alunos_com_cadastro
            FROM turmas t JOIN usuarios u ON u.id = t.professor_id {filtro} ORDER BY t.codigo""", args)
        for t in turmas:
            t["horarios"] = self.horarios(t["id"])
        return turmas

    def horarios(self, tid):
        return self._todos("SELECT dia, inicio, fim FROM horarios WHERE turma_id = ? ORDER BY dia, inicio", (tid,))

    def definir_horarios(self, tid, horarios):
        with self._trava:
            cur = self._con.cursor()
            cur.execute("BEGIN")
            cur.execute("DELETE FROM horarios WHERE turma_id = ?", (tid,))
            cur.executemany("INSERT INTO horarios (turma_id, dia, inicio, fim) VALUES (?, ?, ?, ?)",
                            [(tid, h["dia"], h["inicio"], h["fim"]) for h in horarios])
            cur.execute("COMMIT")

    # --- alunos --------------------------------------------------------------------------------------------------
    def alunos(self, tid):
        return self._todos("""
            SELECT a.matricula, a.nome, a.email, a.atualizado_em, p.id AS pessoa_id,
                   coalesce(p.ativo, 0) AS tem_rosto,
                   EXISTS (SELECT 1 FROM tags_rfid t WHERE t.pessoa_id = p.id AND t.ativa) AS tem_tag
            FROM alunos a LEFT JOIN pessoas p ON p.matricula = a.matricula
            WHERE a.turma_id = ? ORDER BY a.nome""", (tid,))

    def importar_alunos(self, tid, linhas, substituir=False):
        """Upsert por matrícula. linhas: [{matricula, nome, email}]. Devolve (novos, atualizados, iguais, ausentes);
        com substituir=True, os ausentes do arquivo saem da turma."""
        agora = time.time()
        novos, atualizados, iguais = [], [], []
        with self._trava:
            cur = self._con.cursor()
            cur.execute("BEGIN")
            try:
                atuais = {r["matricula"]: dict(r) for r in cur.execute(
                    "SELECT matricula, nome, email FROM alunos WHERE turma_id = ?", (tid,))}
                for a in linhas:
                    antes = atuais.get(a["matricula"])
                    if antes is None:
                        cur.execute("""INSERT INTO alunos (turma_id, matricula, nome, email, atualizado_em)
                                       VALUES (?, ?, ?, ?, ?)""", (tid, a["matricula"], a["nome"], a["email"], agora))
                        novos.append(a["matricula"])
                    elif antes["nome"] != a["nome"] or (a["email"] and antes["email"] != a["email"]):
                        cur.execute("""UPDATE alunos SET nome = ?, email = coalesce(?, email), atualizado_em = ?
                                       WHERE turma_id = ? AND matricula = ?""",
                                    (a["nome"], a["email"], agora, tid, a["matricula"]))
                        atualizados.append(a["matricula"])
                    else:
                        iguais.append(a["matricula"])
                no_arquivo = {a["matricula"] for a in linhas}
                ausentes = [m for m in atuais if m not in no_arquivo]
                if substituir and ausentes:
                    cur.executemany("DELETE FROM alunos WHERE turma_id = ? AND matricula = ?",
                                    [(tid, m) for m in ausentes])
                cur.execute("COMMIT")
            except Exception:
                cur.execute("ROLLBACK")
                raise
        return novos, atualizados, iguais, ausentes

    def adicionar_aluno(self, tid, matricula, nome, email=None):
        """Vínculo avulso (sem CSV). Devolve False se a matrícula já estava na turma (não mexe nela)."""
        return self._exec("""INSERT OR IGNORE INTO alunos (turma_id, matricula, nome, email, atualizado_em)
                             VALUES (?, ?, ?, ?, ?)""", (tid, matricula, nome, email, time.time())).rowcount > 0

    def remover_aluno(self, tid, matricula):
        return self._exec("DELETE FROM alunos WHERE turma_id = ? AND matricula = ?", (tid, matricula)).rowcount > 0

    def pessoas_da_turma(self, tid):
        return [r["id"] for r in self._todos("""SELECT DISTINCT p.id FROM alunos a JOIN pessoas p ON p.matricula = a.matricula
                                               WHERE a.turma_id = ? AND p.ativo ORDER BY p.id""", (tid,))]

    # --- exceções ------------------------------------------------------------------------------------------------
    def criar_excecao(self, tid, data, inicio, fim, tipo, motivo=None, criado_por=None):
        return self._exec("""INSERT INTO excecoes (turma_id, data, inicio, fim, tipo, motivo, criado_por, criado_em)
                             VALUES (?, ?, ?, ?, ?, ?, ?, ?)""",
                          (tid, data, inicio, fim, tipo, motivo, criado_por, time.time())).lastrowid

    def excecao(self, eid):
        return self._um("SELECT * FROM excecoes WHERE id = ?", (eid,))

    def excluir_excecao(self, eid):
        return self._exec("DELETE FROM excecoes WHERE id = ?", (eid,)).rowcount > 0

    def listar_excecoes(self, turmas=None, desde=None):
        """turmas: lista de ids (None = todas); desde: 'AAAA-MM-DD' (None = todas as datas)."""
        cond, args = [], []
        if turmas is not None:
            if not turmas:
                return []
            cond.append(f"e.turma_id IN ({','.join('?' * len(turmas))})")
            args += list(turmas)
        if desde:
            cond.append("e.data >= ?")
            args.append(desde)
        onde = ("WHERE " + " AND ".join(cond)) if cond else ""
        return self._todos(f"""SELECT e.*, t.codigo AS turma_codigo FROM excecoes e JOIN turmas t ON t.id = e.turma_id
                               {onde} ORDER BY e.data, e.inicio""", args)

    # --- feriados ------------------------------------------------------------------------------------------------
    def guardar_feriados(self, ano, url, consultado_em, feriados):
        """Substitui o cache do ano pelo que o S3 consultou."""
        with self._trava:
            cur = self._con.cursor()
            cur.execute("BEGIN")
            cur.execute("DELETE FROM feriados WHERE ano = ?", (ano,))
            cur.executemany("INSERT OR REPLACE INTO feriados (data, nome, ano, url, consultado_em) VALUES (?, ?, ?, ?, ?)",
                            [(f["date"], f.get("name") or "Feriado", ano, url, consultado_em) for f in feriados])
            cur.execute("COMMIT")

    def listar_feriados(self, desde=None):
        if desde:
            return self._todos("SELECT * FROM feriados WHERE data >= ? ORDER BY data", (desde,))
        return self._todos("SELECT * FROM feriados ORDER BY data")

    def datas_feriado(self):
        return {r["data"] for r in self._todos("SELECT data FROM feriados")}

    def feriados_simulados(self, ano=None):
        if ano is None:
            return self._todos("SELECT data, nome, tipo FROM feriados_simulados ORDER BY data")
        return self._todos("SELECT data, nome, tipo FROM feriados_simulados WHERE data LIKE ? ORDER BY data",
                           (f"{int(ano):04d}-%",))

    def definir_feriado_simulado(self, data, nome, tipo="national"):
        self._exec("INSERT OR REPLACE INTO feriados_simulados (data, nome, tipo) VALUES (?, ?, ?)", (data, nome, tipo))

    def remover_feriado_simulado(self, data):
        return self._exec("DELETE FROM feriados_simulados WHERE data = ?", (data,)).rowcount > 0

    def copiar_feriados_para_simulada(self):
        """Semeia a simulada com o que o porteiro consultou na API real (ponto de partida da demonstração)."""
        return self._exec("""INSERT OR IGNORE INTO feriados_simulados (data, nome, tipo)
                             SELECT data, nome, 'national' FROM feriados""").rowcount

    # --- sensor da porta -----------------------------------------------------------------------------------------
    def registrar_leitura(self, ts, distancia_cm=None, presenca=None, aproximacoes=None, passagens=None, modo=None,
                          estado=None, luz_mv=None, contraste_mv=None, cortes=None, ultimo_ms=None, rssi_dbm=None):
        """Leitura da barreira de laser (estado, contraste, cortes...).

        Com `estado`, `presenca` = feixe cortado e `aproximacoes` = cortes, para o que ainda lê as colunas antigas."""
        if estado is not None:
            presenca = int(estado == "cortado")
        if cortes is not None:
            aproximacoes = cortes
        return self._exec("""INSERT INTO leituras_sensor (ts, distancia_cm, presenca, aproximacoes, passagens, modo,
                                    estado, luz_mv, contraste_mv, cortes, ultimo_ms, rssi_dbm)
                             VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)""",
                          (ts, distancia_cm, presenca, aproximacoes, passagens, modo,
                           estado, luz_mv, contraste_mv, cortes, ultimo_ms, rssi_dbm)).lastrowid

    def listar_leituras(self, limite=100):
        return self._todos("SELECT * FROM leituras_sensor ORDER BY ts DESC, id DESC LIMIT ?", (limite,))

    # --- contexto (chave/valor) ----------------------------------------------------------------------------------
    def ler_contexto(self, chave, padrao=None):
        r = self._um("SELECT valor FROM contexto WHERE chave = ?", (chave,))
        return json.loads(r["valor"]) if r else padrao

    def gravar_contexto(self, chave, valor):
        self._exec("INSERT OR REPLACE INTO contexto (chave, valor) VALUES (?, ?)",
                   (chave, json.dumps(valor, ensure_ascii=False)))

    def proxima_versao_politica(self):
        with self._trava:
            v = int(self.ler_contexto("politica_versao", 0)) + 1
            self.gravar_contexto("politica_versao", v)
            return v

    # --- eventos e nós -------------------------------------------------------------------------------------------
    def registrar_evento(self, metodo, resultado, ts=None, no_id=None, pessoa_id=None, similaridade=None,
                         num_pessoas=None, latencia_ms=None, nome_local=None, motivo=None, turma_id=None, uid=None,
                         feriados_ok=None):
        if pessoa_id is not None and not self.pessoa(pessoa_id):
            pessoa_id = None  # pessoa já excluída (ou id local do nó): o evento fica anônimo
            nome_local = None
        if pessoa_id is not None:
            nome_local = None  # o nome vem do cadastro do servidor (e some se a pessoa for excluída)
        if turma_id is not None and not self._um("SELECT id FROM turmas WHERE id = ?", (turma_id,)):
            turma_id = None
        return self._exec("""INSERT INTO eventos (ts, no_id, metodo, pessoa_id, resultado, similaridade, num_pessoas,
                             latencia_ms, nome_local, motivo, turma_id, uid, feriados_ok)
                             VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)""",
                          (ts or time.time(), no_id, metodo, pessoa_id, resultado, similaridade, num_pessoas,
                           latencia_ms, nome_local, motivo, turma_id, uid,
                           None if feriados_ok is None else int(bool(feriados_ok)))).lastrowid

    def listar_eventos(self, limite=100, turmas=None):
        onde, args = "", []
        if turmas is not None:
            if not turmas:
                return []
            onde = f"WHERE e.turma_id IN ({','.join('?' * len(turmas))})"
            args = list(turmas)
        return self._todos(f"""SELECT e.*, coalesce(p.nome, e.nome_local || ' (só no porteiro)') AS nome,
                                      t.codigo AS turma_codigo
                               FROM eventos e LEFT JOIN pessoas p ON p.id = e.pessoa_id
                               LEFT JOIN turmas t ON t.id = e.turma_id
                               {onde} ORDER BY e.ts DESC, e.id DESC LIMIT ?""", (*args, limite))

    def atualizar_no(self, no_id, tipo, online, versao=None, status=None):
        self._exec("""INSERT INTO nos (id, tipo, ultimo_contato, online, versao_firmware, status)
                      VALUES (?, ?, ?, ?, ?, ?)
                      ON CONFLICT(id) DO UPDATE SET tipo = excluded.tipo, ultimo_contato = excluded.ultimo_contato,
                        online = excluded.online, versao_firmware = coalesce(excluded.versao_firmware, versao_firmware),
                        status = excluded.status""", (no_id, tipo, time.time(), int(online), versao, status))

    def listar_nos(self):
        return self._todos("SELECT * FROM nos ORDER BY id")
