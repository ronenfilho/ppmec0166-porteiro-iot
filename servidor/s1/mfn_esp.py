"""Executor no PC dos modelos int8 do ESP-DL (.espdl): MobileFaceNet, MSR e MNP.

Lê pesos int8, vieses int32 e os expoentes de potência de 2 do próprio .espdl. Executa o grafo em NHWC
(Conv com ReLU fundida, PRelu, Add, Concat) re-quantizando cada tensor intermediário no expoente gravado
no modelo, como o ESP faz. O pré-processamento (detector, alinhamento e normalização) fica em pipeline_esp.py.
"""
from pathlib import Path

import numpy as np
import torch
import torch.nn.functional as F

from ler_espdl import carregar, grafo

MODELO = Path(__file__).resolve().parents[1] / "modelos/human_face_feat_mfn_s8_v1.espdl"

# gabarito do ESP-DL, na ordem do detector MNP: olho esq., canto esq. da boca, nariz, olho dir., canto dir. da boca
GABARITO_ESP = np.array([[38.2946, 51.6963], [41.5493, 92.3655], [56.0252, 71.7366],
                         [73.5318, 51.5014], [70.7299, 92.2041]], np.float32)


def filtro_oihw(w, grupo):
    """Desfaz o layout de filtro do ESP-PPQ para o S3 (ResetParamLayoutPattern.reset_conv_filter_layout).

    Os primeiros floor(N/16)*16 canais de saída ficam em blocos (N/16, H, W, C, 16); o resto, em NHWC
    (convolução comum) ou HWN (depthwise). As dimensões gravadas no arquivo são só (H, W, C, N) ou (H, W, N, 1).
    """
    kh, kw, d2, d3 = w.shape
    plano = w.reshape(-1)
    if grupo == 1:
        c, n = d2, d3
    else:
        c, n = 1, d2
    na = n // 16 * 16
    blocos = plano[:na * kh * kw * c].reshape(n // 16, kh, kw, c, 16).permute(0, 4, 1, 2, 3).reshape(na, kh, kw, c)
    resto = plano[na * kh * kw * c:]
    if n > na:
        if grupo == 1:
            resto = resto.reshape(n - na, kh, kw, c)
        else:
            resto = resto.reshape(kh, kw, n - na).permute(2, 0, 1).reshape(n - na, kh, kw, 1)
        blocos = torch.cat([blocos, resto], 0)
    return blocos.permute(0, 3, 1, 2).contiguous()  # NHWC -> OIHW


def quant(x, e, arred=torch.round):
    """Re-quantiza em int8 com expoente e (valor = q * 2^e) e devolve já em float."""
    return torch.clamp(arred(x * 2.0 ** -e), -128, 127) * 2.0 ** e


class ModeloEsp:
    """Executa qualquer .espdl com Conv, PRelu, Add e Concat (MobileFaceNet, MSR e MNP do ESP-DL)."""

    def __init__(self, caminho=MODELO, int8=True):
        self.nos, inits, self.exps, self.ent, self.sai = grafo(carregar(caminho))
        self.int8 = int8
        self.p = {}
        for nome, (a, e) in inits.items():
            v = torch.from_numpy(a.astype(np.float32))
            self.p[nome] = v * 2.0 ** e[0] if e else v

    @torch.no_grad()
    def saidas(self, x):
        """x: tensor float NHWC já normalizado. Devolve {nome da saída: tensor float NHWC}."""
        t = {self.ent[0]: quant(x, self.exps[self.ent[0]][0]) if self.int8 else x}
        for n in self.nos:
            op, a = n["op"], [t.get(e, self.p.get(e)) for e in n["ent"]]
            if op == "Conv":
                g = n["attr"]["group"]
                w = filtro_oihw(a[1], g)
                pt, pl, pb, pr = n["attr"]["pads"][0], n["attr"]["pads"][1], n["attr"]["pads"][2], n["attr"]["pads"][3]
                xin = F.pad(a[0].permute(0, 3, 1, 2), (pl, pr, pt, pb))
                y = F.conv2d(xin, w, a[2] if len(a) > 2 else None, stride=n["attr"]["strides"], groups=g)
                y = y.permute(0, 2, 3, 1)
                if n["attr"].get("activation") == "Relu":
                    y = torch.relu(y)
            elif op == "PRelu":
                al = a[1].reshape(-1)
                y = torch.where(a[0] >= 0, a[0], a[0] * al)
            elif op == "Add":
                y = a[0] + a[1]
            elif op == "Concat":
                y = torch.cat(a, dim=n["attr"]["axis"])
            else:
                raise NotImplementedError(op)
            e = self.exps.get(n["sai"][0])
            t[n["sai"][0]] = quant(y, e[0]) if (self.int8 and e) else y
        return {k: t[k] for k in self.sai}

    def expoente(self, nome):
        return self.exps[nome][0]


class MFNEsp(ModeloEsp):
    def __call__(self, x):
        """x: tensor float (N, 112, 112, 3) já normalizado em [-1, 1]. Devolve (N, 512) sem normalizar."""
        return self.saidas(x)[self.sai[0]].reshape(x.shape[0], -1)
