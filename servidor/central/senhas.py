"""Hash de senha dos usuários (professores e coordenação) com scrypt da biblioteca padrão e sal aleatório.

Formato guardado: scrypt$<n>$<r>$<p>$<sal b64>$<hash b64>.
"""
import base64
import hashlib
import secrets

N, R, P, TAM = 2 ** 14, 8, 1, 32


def gerar_hash(senha: str) -> str:
    sal = secrets.token_bytes(16)
    h = hashlib.scrypt(senha.encode(), salt=sal, n=N, r=R, p=P, dklen=TAM)
    return f"scrypt${N}${R}${P}${base64.b64encode(sal).decode()}${base64.b64encode(h).decode()}"


def conferir(senha: str, guardado: str | None) -> bool:
    try:
        alg, n, r, p, sal, h = guardado.split("$")
        if alg != "scrypt":
            return False
        calc = hashlib.scrypt(senha.encode(), salt=base64.b64decode(sal), n=int(n), r=int(r), p=int(p),
                              dklen=len(base64.b64decode(h)))
        return secrets.compare_digest(calc, base64.b64decode(h))
    except (AttributeError, ValueError):
        return False
