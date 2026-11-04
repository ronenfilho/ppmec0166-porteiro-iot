"""Leitura da lista de participantes de uma turma exportada do SIGAA (o SIGAA não tem API pública).

Aceita o CSV como o SIGAA (ou uma planilha salva como CSV) costuma gerar:
- separador `;` ou `,`;
- codificação UTF-8 (com ou sem BOM) ou Latin-1;
- linhas de título antes do cabeçalho (o cabeçalho é a primeira linha que tem uma coluna de matrícula);
- colunas pelo nome: "Matrícula"/"Matricula", "Nome"/"Discente", "E-mail"/"Email". Outras colunas são ignoradas.
"""
import csv
import io
import re
import unicodedata


class CsvInvalido(ValueError):
    pass


def _norm(s):
    s = unicodedata.normalize("NFKD", str(s or "")).encode("ascii", "ignore").decode().lower().strip()
    return re.sub(r"[^a-z0-9]+", " ", s).strip()


def _coluna(cab, nomes):
    for i, c in enumerate(cab):
        n = _norm(c)
        if any(n == x or n.startswith(x + " ") for x in nomes):
            return i
    return None


def decodificar(dados: bytes) -> str:
    try:
        return dados.decode("utf-8-sig")
    except UnicodeDecodeError:
        return dados.decode("latin-1")


def ler_csv(dados: bytes):
    """Devolve (alunos, ignorados). alunos: [{matricula, nome, email, linha}]; ignorados: [{linha, motivo}]."""
    texto = decodificar(dados)
    linhas = texto.splitlines()
    amostra = next((l for l in linhas if "matr" in _norm(l)), linhas[0] if linhas else "")
    sep = ";" if amostra.count(";") >= amostra.count(",") else ","
    leitor = list(csv.reader(io.StringIO(texto), delimiter=sep))
    inicio = None
    for i, row in enumerate(leitor):
        if _coluna(row, ["matricula"]) is not None:
            inicio = i
            break
    if inicio is None:
        raise CsvInvalido("não encontrei a coluna \"Matrícula\" no cabeçalho do arquivo")
    cab = leitor[inicio]
    c_mat = _coluna(cab, ["matricula"])
    c_nome = _coluna(cab, ["nome", "discente", "nome do discente", "aluno"])
    c_email = _coluna(cab, ["e mail", "email"])
    if c_nome is None:
        raise CsvInvalido("não encontrei a coluna \"Nome\" (ou \"Discente\") no cabeçalho do arquivo")
    alunos, ignorados, vistos = [], [], set()
    for n, row in enumerate(leitor[inicio + 1:], start=inicio + 2):
        if not any(c.strip() for c in row):
            continue  # linha vazia
        cel = lambda i: row[i].strip() if i is not None and i < len(row) else ""  # noqa: E731
        matricula = re.sub(r"[\s./-]", "", cel(c_mat))
        nome = re.sub(r"\s+", " ", cel(c_nome))
        email = cel(c_email) or None
        if not matricula:
            ignorados.append({"linha": n, "motivo": "sem matrícula"})
        elif not re.fullmatch(r"[0-9A-Za-z]{3,20}", matricula):
            ignorados.append({"linha": n, "motivo": f"matrícula inválida: {cel(c_mat)}"})
        elif not nome:
            ignorados.append({"linha": n, "motivo": "sem nome"})
        elif matricula in vistos:
            ignorados.append({"linha": n, "motivo": f"matrícula repetida: {matricula}"})
        else:
            if email and "@" not in email:
                email = None
            vistos.add(matricula)
            alunos.append({"matricula": matricula, "nome": nome, "email": email, "linha": n})
    return alunos, ignorados
