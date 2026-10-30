"""Fotos de cadastro cifradas em repouso (Fernet: AES-128-CBC + HMAC), por serem dado biométrico sensível.

A foto guardada é a já reencodada como a página do celular (lado maior <= 640 px, JPEG q85), que é o que o porteiro
recebe. Ela permite regerar todos os embeddings se o modelo ou o quantizador mudar (campo versao_modelo).
"""
import hashlib
import io
import uuid
from pathlib import Path

from cryptography.fernet import Fernet
from PIL import Image, ImageOps


def reencodar(dados: bytes) -> bytes:
    img = ImageOps.exif_transpose(Image.open(io.BytesIO(dados))).convert("RGB")
    k = min(1.0, 640 / max(img.size))
    if k < 1.0:
        img = img.resize((round(img.width * k), round(img.height * k)), Image.BILINEAR)
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=85)
    return buf.getvalue()


class Fotos:
    def __init__(self, pasta: Path, chave: bytes):
        self.pasta = pasta
        self.pasta.mkdir(parents=True, exist_ok=True)
        self._f = Fernet(chave)

    def guardar(self, jpeg: bytes):
        """Devolve (nome do arquivo, sha256 do JPEG em claro)."""
        nome = uuid.uuid4().hex + ".jpg.enc"
        (self.pasta / nome).write_bytes(self._f.encrypt(jpeg))
        return nome, hashlib.sha256(jpeg).hexdigest()

    def ler(self, nome: str) -> bytes:
        return self._f.decrypt((self.pasta / nome).read_bytes())

    def apagar(self, nome: str):
        (self.pasta / nome).unlink(missing_ok=True)
