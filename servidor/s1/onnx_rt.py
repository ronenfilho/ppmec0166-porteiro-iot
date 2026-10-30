"""Executor de produção do servidor: ONNX Runtime sobre os modelos/*.onnx (variante P4 do X2), sem PyTorch.

Os .onnx são gerados uma vez a partir dos .espdl por x2/exportar_onnx.py (que precisa do PyTorch, só na máquina de
desenvolvimento). Os expoentes de entrada continuam vindo do próprio .espdl, lido só com flatbuffers.
Mesma interface do ModeloEsp (saidas, expoente), com arrays numpy NHWC.
"""
from pathlib import Path

import numpy as np
import onnxruntime as ort

from ler_espdl import carregar, grafo


class ModeloOnnxRT:
    def __init__(self, espdl, threads=0):
        espdl = Path(espdl)
        onnx = espdl.with_suffix(".onnx")
        if not onnx.exists():
            raise FileNotFoundError(f"{onnx} não existe: gere com x2/exportar_onnx.py")
        _, _, self.exps, self.ent, self.sai = grafo(carregar(espdl))
        so = ort.SessionOptions()
        if threads:
            so.intra_op_num_threads = threads
        self.sess = ort.InferenceSession(str(onnx), so, providers=["CPUExecutionProvider"])

    def expoente(self, nome):
        return self.exps[nome][0]

    def saidas(self, x):
        r = self.sess.run(self.sai, {self.ent[0]: np.ascontiguousarray(np.asarray(x, np.float32).transpose(0, 3, 1, 2))})
        return {k: v.transpose(0, 2, 3, 1) for k, v in zip(self.sai, r)}

    def __call__(self, x):
        """Para a MobileFaceNet: (N, 112, 112, 3) -> (N, 512) sem normalizar."""
        return self.saidas(x)[self.sai[0]].reshape(len(x), -1)
