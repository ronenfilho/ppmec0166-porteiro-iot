"""Pipeline de reconhecimento facial da placa, reproduzido no PC passo a passo.

Segue o código do ESP-DL 3.3 usado no firmware (managed_components): detector MSR (160x120) + MNP (48x48),
redimensionamento e warp por vizinho mais próximo, alinhamento de similaridade (Umeyama) com o gabarito
112x112 e MobileFaceNet int8. Entrada em BGR (rgb_swap=true), como no ImagePreprocessor do ESP-DL.

Executores (backend):
- "onnx" (padrão no servidor): ONNX Runtime com os modelos/*.onnx exportados por x2/exportar_onnx.py. Só precisa de
  numpy, pillow, flatbuffers e onnxruntime. É a variante P4 do X2 (docs/protocolo-experimentos.md).
- "torch": o executor int8 do mfn_esp.py (variante P1), que precisa do PyTorch.
"""
from pathlib import Path

import numpy as np

DET = Path(__file__).resolve().parents[1] / "modelos"
MFN = DET / "human_face_feat_mfn_s8_v1.espdl"

# gabarito do ESP-DL, na ordem do detector MNP: olho esq., canto esq. da boca, nariz, olho dir., canto dir. da boca
GABARITO_ESP = np.array([[38.2946, 51.6963], [41.5493, 92.3655], [56.0252, 71.7366],
                         [73.5318, 51.5014], [70.7299, 92.2041]], np.float32)
MSR_ESTAGIOS = [(8, 8, 9, 9, [(16, 16), (32, 32)]), (16, 16, 9, 9, [(64, 64), (128, 128)])]
MNP_ANCORA = (48, 48)


def _quant_entrada(img_bgr, media, desvio, exp):
    v = (img_bgr.astype(np.float32) - media) / desvio
    q = np.clip(np.round(v * 2.0 ** -exp), -128, 127) * 2.0 ** exp
    return q[None].astype(np.float32)


def _np(t):
    """Saída do executor como array numpy (o executor em PyTorch devolve tensores)."""
    return t.numpy() if hasattr(t, "numpy") else np.asarray(t)


def _redim(img, dst_w, dst_h, area=None):
    """ImageTransformer sem matriz: vizinho mais próximo com x = floor(i * src/dst)."""
    x0, y0, x1, y1 = area if area else (0, 0, img.shape[1], img.shape[0])
    sw, sh = x1 - x0, y1 - y0
    ix, iy = sw / dst_w, sh / dst_h
    xs = np.minimum((np.arange(dst_w) * ix).astype(int) + x0, x1 - 1)
    ys = np.minimum((np.arange(dst_h) * iy).astype(int) + y0, y1 - 1)
    return img[ys][:, xs], ix, iy


def _nms(caixas, limiar, top_k=10):
    caixas = sorted(caixas, key=lambda c: -c["score"])
    out = []
    for c in caixas:
        if len(out) >= top_k:
            break
        ok = True
        for k in out:
            a, b = k["box"], c["box"]
            iw = min(a[2], b[2]) - max(a[0], b[0]) + 1
            ih = min(a[3], b[3]) - max(a[1], b[1]) + 1
            if iw > 0 and ih > 0:
                aa = (a[2] - a[0] + 1) * (a[3] - a[1] + 1)
                ab = (b[2] - b[0] + 1) * (b[3] - b[1] + 1)
                if iw * ih / (aa + ab - iw * ih) > limiar:
                    ok = False
                    break
        if ok:
            out.append(c)
    return out


def umeyama(src, dst):
    """Similaridade que leva src em dst (mínimos quadrados), como dl::math::get_similarity_transform."""
    src, dst = np.asarray(src, np.float64), np.asarray(dst, np.float64)
    ms, md = src.mean(0), dst.mean(0)
    s0, d0 = src - ms, dst - md
    A = d0.T @ s0 / len(src)
    U, S, Vt = np.linalg.svd(A)
    d = np.ones(2)
    if np.linalg.det(A) < 0:
        d[1] = -1
    R = U @ np.diag(d) @ Vt
    escala = (S * d).sum() / s0.var(0).sum()
    T = np.zeros((2, 3))
    T[:, :2] = escala * R
    T[:, 2] = md - escala * R @ ms
    return T


class PipelineEsp:
    def __init__(self, msr_thr=0.5, mnp_thr=0.5, nms_thr=0.5, modelos=None, backend="onnx"):
        """modelos: (msr, mnp, mfn) já construídos (ex.: variantes do X2); senão, monta pelo backend."""
        nomes = [DET / "human_face_detect_msr_s8_v1.espdl", DET / "human_face_detect_mnp_s8_v1.espdl", MFN]
        if modelos:
            self.msr, self.mnp, self.mfn = modelos
        elif backend == "onnx":
            from onnx_rt import ModeloOnnxRT
            self.msr, self.mnp, self.mfn = (ModeloOnnxRT(n) for n in nomes)
        else:
            from mfn_esp import MFNEsp, ModeloEsp
            self.msr, self.mnp, self.mfn = ModeloEsp(nomes[0]), ModeloEsp(nomes[1]), MFNEsp(nomes[2])
        self.msr_thr, self.mnp_thr, self.nms_thr = msr_thr, mnp_thr, nms_thr

    def detectar(self, rgb):
        H, W = rgb.shape[:2]
        bgr = rgb[:, :, ::-1]
        x, ix, iy = _redim(bgr, 160, 120)
        o = self.msr.saidas(_quant_entrada(x, 0.0, 1.0, self.msr.expoente("input")))
        cand = []
        for k, (sy, sx, oy, ox, ancoras) in enumerate(MSR_ESTAGIOS):
            sc, bx = _np(o[f"score{k}"])[0], _np(o[f"box{k}"])[0]
            limiar = np.log(self.msr_thr / (1 - self.msr_thr))
            h, w = sc.shape[:2]
            for yy in range(h):
                for xx in range(w):
                    for a, (ah, aw) in enumerate(ancoras):
                        if sc[yy, xx, a] > limiar:
                            cy, cx = yy * sy + oy, xx * sx + ox
                            b = bx[yy, xx, 4 * a:4 * a + 4]
                            cand.append(dict(score=float(1 / (1 + np.exp(-sc[yy, xx, a]))), box=[
                                int((cx - (aw >> 1) + aw * b[0]) * ix), int((cy - (ah >> 1) + ah * b[1]) * iy),
                                int((cx + aw - (aw >> 1) + aw * b[2]) * ix), int((cy + ah - (ah >> 1) + ah * b[3]) * iy)]))
        cand = _nms(cand, self.nms_thr)
        rostos = []
        for c in cand:
            b = c["box"]
            cx, cy = (b[0] + b[2]) >> 1, (b[1] + b[3]) >> 1
            lado = max(b[2] - b[0], b[3] - b[1])
            x0, y0 = cx - (lado >> 1), cy - (lado >> 1)
            area = [int(np.clip(v, 0, m - 1)) for v, m in zip((x0, y0, x0 + lado, y0 + lado), (W, H, W, H))]
            crop, ix2, iy2 = _redim(bgr, 48, 48, area)
            o = self.mnp.saidas(_quant_entrada(crop, 0.0, 1.0, self.mnp.expoente("input")))
            sc = _np(o["score"])[0, 0, 0]
            p = 1.0 / np.exp(sc - sc.max()).sum()
            if p <= self.mnp_thr:
                continue
            bx, lm = _np(o["box"])[0, 0, 0], _np(o["landmark"])[0, 0, 0]
            aw, ah = MNP_ANCORA
            caixa = [int(aw * bx[0] * ix2 + area[0]), int(ah * bx[1] * iy2 + area[1]),
                     int((aw * bx[2] + aw) * ix2 + area[0]), int((ah * bx[3] + ah) * iy2 + area[1])]
            kp = [int((aw if i % 2 == 0 else ah) * lm[i] * (ix2 if i % 2 == 0 else iy2) + area[i % 2]) for i in range(10)]
            rostos.append(dict(score=float(p), box=caixa, kp=kp))
        rostos = _nms(rostos, self.nms_thr)
        for r in rostos:
            r["box"] = [int(np.clip(v, 0, (W if i % 2 == 0 else H) - 1)) for i, v in enumerate(r["box"])]
            r["kp"] = [int(np.clip(v, 0, (W if i % 2 == 0 else H) - 1)) for i, v in enumerate(r["kp"])]
        return rostos

    def alinhar(self, rgb, kp):
        """Warp por vizinho mais próximo em ponto fixo (shift 10), fundo preto, saída BGR 112x112."""
        M = umeyama(GABARITO_ESP, np.asarray(kp, np.float32).reshape(5, 2))
        esc = 1 << 10
        j, i = np.meshgrid(np.arange(112), np.arange(112))
        x = (np.rint(M[0, 0] * j * esc).astype(int) + np.rint((M[0, 1] * i + M[0, 2]) * esc).astype(int) + 512) >> 10
        y = (np.rint(M[1, 0] * j * esc).astype(int) + np.rint((M[1, 1] * i + M[1, 2]) * esc).astype(int) + 512) >> 10
        H, W = rgb.shape[:2]
        dentro = (x >= 0) & (x < W) & (y >= 0) & (y < H)
        out = np.zeros((112, 112, 3), np.uint8)
        out[dentro] = rgb[y[dentro], x[dentro]][:, ::-1]
        return out

    def entrada_mfn(self, rgb, kp):
        return _quant_entrada(self.alinhar(rgb, kp), 127.5, 127.5, self.mfn.expoente("input"))

    def embedding(self, rgb, kp):
        e = _np(self.mfn(self.entrada_mfn(rgb, kp)))[0]
        return e / np.linalg.norm(e)

    def embeddings_lote(self, entradas):
        """Rede em lote: entradas = lista de arrays (1, 112, 112, 3) de entrada_mfn."""
        e = _np(self.mfn(np.concatenate(entradas)))
        return e / np.linalg.norm(e, axis=1, keepdims=True)

    def __call__(self, rgb):
        """Devolve a lista de rostos com box, kp e emb (L2-normalizado), como o canal EMB? da placa."""
        rostos = self.detectar(rgb)
        for r in rostos:
            r["emb"] = self.embedding(rgb, r["kp"])
        return rostos
