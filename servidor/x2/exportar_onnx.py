"""Gera modelos/*.onnx (grafo float, variante P4 do X2) a partir dos .espdl, para o servidor rodar sem PyTorch.

Roda na máquina de desenvolvimento (precisa de torch e onnx). Uso: python exportar_onnx.py
"""
import sys
from pathlib import Path

import onnx

AQUI = Path(__file__).resolve().parent
sys.path.insert(0, str(AQUI))
from onnx_esp import exportar  # noqa: E402

for espdl in sorted((AQUI.parent / "modelos").glob("*.espdl")):
    m, *_ = exportar(espdl, qdq=False)
    onnx.save(m, espdl.with_suffix(".onnx"))
    print(espdl.with_suffix(".onnx").name, espdl.with_suffix(".onnx").stat().st_size // 1024, "KB")
