"""Utilitários compartilhados pela avaliação (marco 6): cliente HTTP da API do porteiro e preparo das imagens."""

import io
import json
import time
import urllib.error
import urllib.request
from pathlib import Path

from PIL import Image, ImageOps

RAIZ = Path(__file__).resolve().parents[2]
DADOS = RAIZ / "dados"
RESULTADOS = RAIZ / "docs" / "resultados" / "avaliacao"

LADO_MAX = 640       # igual à página do celular (web/index.html)
QUALIDADE_JPEG = 85  # idem (toBlob 0.85)


class Porteiro:
    def __init__(self, base, token=None, timeout=60):
        self.base = base.rstrip("/")
        self.token = token
        self.timeout = timeout

    def _req(self, metodo, caminho, corpo=None, admin=False):
        headers = {"Content-Type": "image/jpeg"} if corpo is not None else {}
        if admin:
            headers["X-Admin-Token"] = self.token
        r = urllib.request.Request(self.base + caminho, data=corpo, method=metodo, headers=headers)
        t0 = time.perf_counter()
        try:
            with urllib.request.urlopen(r, timeout=self.timeout) as resp:
                status, txt = resp.status, resp.read()
        except urllib.error.HTTPError as e:
            status, txt = e.code, e.read()
        ms = (time.perf_counter() - t0) * 1000
        return status, (json.loads(txt) if txt else None), ms

    def status(self):
        return self._req("GET", "/api/status")[1]

    def consultar(self, jpeg, limiar=None):
        q = f"?limiar={limiar}" if limiar is not None else ""
        return self._req("POST", "/api/consulta" + q, jpeg)

    def cadastrar(self, jpeg, nome):
        return self._req("POST", "/api/cadastro?nome=" + urllib.request.quote(nome), jpeg, admin=True)

    def listar(self):
        return self._req("GET", "/api/cadastros")[1]

    def excluir_todos(self):
        return self._req("DELETE", "/api/cadastros?todos=1", admin=True)[0]


def preparar_jpeg(caminho_ou_img):
    """Reproduz o que a página faz no celular: aplica EXIF, reduz para <= 640 px no maior lado e gera JPEG q85.
    Retorna (bytes_jpeg, fator_de_escala, (largura, altura))."""
    img = caminho_ou_img if isinstance(caminho_ou_img, Image.Image) else Image.open(caminho_ou_img)
    img = ImageOps.exif_transpose(img).convert("RGB")
    k = min(1.0, LADO_MAX / max(img.size))
    if k < 1.0:
        img = img.resize((round(img.width * k), round(img.height * k)), Image.BILINEAR)
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=QUALIDADE_JPEG)
    return buf.getvalue(), k, img.size


def salvar_json(nome, obj):
    RESULTADOS.mkdir(parents=True, exist_ok=True)
    p = RESULTADOS / nome
    p.write_text(json.dumps(obj, ensure_ascii=False, indent=1))
    return p


def mediana(v):
    v = sorted(v)
    return v[len(v) // 2] if v else float("nan")


def p95(v):
    v = sorted(v)
    return v[min(len(v) - 1, int(round(0.95 * len(v))) - 1)] if v else float("nan")
