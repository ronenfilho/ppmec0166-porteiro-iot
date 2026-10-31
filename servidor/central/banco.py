"""Banco SQLite do servidor central (esquema da §4 do backlog da entrega).

As fotos ficam fora do banco, em arquivos cifrados (fotos.py); aqui só o caminho e o hash.
A exclusão de uma pessoa apaga fotos, embeddings e tags e anonimiza os eventos (pessoa_id nulo), sem apagar o histórico.
"""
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
    latencia_ms REAL,
    nome_local TEXT  -- reconhecido por um cadastro que só existe no nó (sem pessoa_id): nome informado pelo nó
);
CREATE INDEX IF NOT EXISTS eventos_ts ON eventos(ts);
"""


class Banco:
    def __init__(self, caminho: Path):
        caminho.parent.mkdir(parents=True, exist_ok=True)
        self._con = sqlite3.connect(caminho, check_same_thread=False, isolation_level=None)
        self._con.row_factory = sqlite3.Row
        self._con.execute("PRAGMA journal_mode = WAL")
        self._con.executescript(ESQUEMA)
        colunas = {r[1] for r in self._con.execute("PRAGMA table_info(eventos)")}
        if "nome_local" not in colunas:  # banco criado antes de 31/out/2026
            self._con.execute("ALTER TABLE eventos ADD COLUMN nome_local TEXT")
        self._trava = threading.Lock()  # a API e o cliente MQTT escrevem de threads diferentes

    def _exec(self, sql, args=()):
        with self._trava:
            return self._con.execute(sql, args)

    def _todos(self, sql, args=()):
        with self._trava:
            return [dict(r) for r in self._con.execute(sql, args).fetchall()]

    # --- pessoas -------------------------------------------------------------------------------------------------
    def criar_pessoa(self, nome, arquivo, sha256, vetor: bytes, versao_modelo, origem="servidor"):
        agora = time.time()
        with self._trava:
            cur = self._con.cursor()
            cur.execute("BEGIN")
            try:
                cur.execute("INSERT INTO pessoas (nome, consentimento_em, criado_em) VALUES (?, ?, ?)",
                            (nome, agora, agora))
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
            SELECT p.id, p.nome, p.ativo, p.criado_em, p.consentimento_em,
                   (SELECT origem FROM embeddings e WHERE e.pessoa_id = p.id LIMIT 1) AS origem,
                   (SELECT group_concat(uid) FROM tags_rfid t WHERE t.pessoa_id = p.id AND t.ativa) AS tags,
                   (SELECT max(ts) FROM eventos e WHERE e.pessoa_id = p.id) AS ultimo_acesso
            FROM pessoas p ORDER BY p.id""")

    def pessoa(self, pid):
        r = self._todos("SELECT * FROM pessoas WHERE id = ?", (pid,))
        return r[0] if r else None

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
        r = self._todos("""SELECT p.id, p.nome FROM tags_rfid t JOIN pessoas p ON p.id = t.pessoa_id
                           WHERE t.uid = ? AND t.ativa AND p.ativo""", (uid,))
        return r[0] if r else None

    def tags_autorizadas(self):
        return [r["uid"] for r in self._todos("""SELECT t.uid FROM tags_rfid t JOIN pessoas p ON p.id = t.pessoa_id
                                                WHERE t.ativa AND p.ativo ORDER BY t.uid""")]

    # --- eventos e nós -------------------------------------------------------------------------------------------
    def registrar_evento(self, metodo, resultado, ts=None, no_id=None, pessoa_id=None, similaridade=None,
                         num_pessoas=None, latencia_ms=None, nome_local=None):
        if pessoa_id is not None and not self.pessoa(pessoa_id):
            pessoa_id = None  # pessoa já excluída (ou id local do nó): o evento fica anônimo
            nome_local = None
        if pessoa_id is not None:
            nome_local = None  # o nome vem do cadastro do servidor (e some se a pessoa for excluída)
        return self._exec("""INSERT INTO eventos (ts, no_id, metodo, pessoa_id, resultado, similaridade, num_pessoas,
                             latencia_ms, nome_local) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)""",
                          (ts or time.time(), no_id, metodo, pessoa_id, resultado, similaridade, num_pessoas,
                           latencia_ms, nome_local)).lastrowid

    def listar_eventos(self, limite=100):
        return self._todos("""SELECT e.*, coalesce(p.nome, e.nome_local || ' (só no porteiro)') AS nome
                              FROM eventos e LEFT JOIN pessoas p ON p.id = e.pessoa_id
                              ORDER BY e.ts DESC LIMIT ?""", (limite,))

    def atualizar_no(self, no_id, tipo, online, versao=None, status=None):
        self._exec("""INSERT INTO nos (id, tipo, ultimo_contato, online, versao_firmware, status)
                      VALUES (?, ?, ?, ?, ?, ?)
                      ON CONFLICT(id) DO UPDATE SET tipo = excluded.tipo, ultimo_contato = excluded.ultimo_contato,
                        online = excluded.online, versao_firmware = coalesce(excluded.versao_firmware, versao_firmware),
                        status = excluded.status""", (no_id, tipo, time.time(), int(online), versao, status))

    def listar_nos(self):
        return self._todos("SELECT * FROM nos ORDER BY id")
