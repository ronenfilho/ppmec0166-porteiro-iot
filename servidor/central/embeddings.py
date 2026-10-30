"""Geração do embedding no servidor (modo B): o pipeline da placa reproduzido com ONNX Runtime (variante P4 do X2).

Mesma regra do cadastro no porteiro: a foto precisa ter exatamente um rosto.
"""
import io
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "s1"))
from pipeline_esp import PipelineEsp  # noqa: E402

# identifica o modelo e o pipeline que geraram o vetor; o nó recusa cadastros de outra versão
VERSAO_MODELO = "mfn_s8_v1/esp-dl-3.3.13/onnx-p4"


class SemRosto(ValueError):
    pass


class VariosRostos(ValueError):
    pass


class Extrator:
    def __init__(self):
        self._pl = PipelineEsp(backend="onnx")

    def extrair(self, jpeg: bytes) -> np.ndarray:
        rgb = np.asarray(Image.open(io.BytesIO(jpeg)).convert("RGB"))
        rostos = self._pl(rgb)
        if not rostos:
            raise SemRosto("nenhum rosto na foto")
        if len(rostos) > 1:
            raise VariosRostos(f"{len(rostos)} rostos na foto; envie uma foto com uma pessoa só")
        return rostos[0]["emb"].astype("<f4")
