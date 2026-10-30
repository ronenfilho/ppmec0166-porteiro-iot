"""X2 (docs/protocolo-experimentos.md): melhor forma de processar o cadastro no servidor.

Cada variante roda num processo próprio (--variante), para o pico de RAM não se misturar:
  P1  PyTorch, int8 emulado, uma foto por vez          P2  P1 com a rede em lote
  P3  PyTorch, float                                    P4  ONNX Runtime, float
  P4L P4 com a rede em lote                             P5  ONNX Runtime, QDQ int8
Mede, sobre o mesmo conjunto aberto do S1 (galeria do servidor x sondas da placa):
  latência por foto separada por etapa (decodificação, detecção, alinhamento, rede), p50 e p95;
  vazão (fotos/s) para gerar a galeria inteira, pico de RAM, fidelidade (cosseno contra a placa, DIR, FPIR e
  concordância de decisões com a galeria da placa).
Sem --variante, roda todas em sequência e grava um JSON com o resumo.

Uso: python x2_bench.py --jsonl placa_mbf_parcial.jsonl --lfw dados/lfw [--max-ident N] [--saida x2.json]
"""
import argparse
import io
import json
import resource
import subprocess
import sys
import time
from collections import defaultdict
from pathlib import Path

import numpy as np
import torch
from PIL import Image

AQUI = Path(__file__).resolve().parent
sys.path.insert(0, str(AQUI.parent / "s1"))
sys.path.insert(0, str(AQUI))
from pipeline_esp import DET, PipelineEsp, _np  # noqa: E402
from s1_avaliacao import avaliar, preparar_jpeg, rosto_central  # noqa: E402

VARIANTES = ["P1", "P2", "P3", "P4", "P4L", "P5"]
LOTE = 32


def construir(v):
    if v in ("P1", "P2"):
        return PipelineEsp(backend="torch")
    if v == "P3":
        from mfn_esp import MFNEsp, ModeloEsp
        return PipelineEsp(modelos=(ModeloEsp(DET / "human_face_detect_msr_s8_v1.espdl", int8=False),
                                    ModeloEsp(DET / "human_face_detect_mnp_s8_v1.espdl", int8=False),
                                    MFNEsp(int8=False)))
    from mfn_esp import MODELO
    from onnx_esp import MFNOnnx, ModeloOnnx
    qdq = v == "P5"
    return PipelineEsp(modelos=(ModeloOnnx(DET / "human_face_detect_msr_s8_v1.espdl", qdq),
                                ModeloOnnx(DET / "human_face_detect_mnp_s8_v1.espdl", qdq), MFNOnnx(MODELO, qdq)))


def dados(args):
    por = defaultdict(list)
    for linha in open(args.jsonl):
        r = json.loads(linha)
        if r.get("emb"):
            import base64
            e = np.frombuffer(base64.b64decode(r["emb"]), "<f4")
            por[r["nome"]].append((r["foto"], e / np.linalg.norm(e)))
    cad = sorted(n for n, v in por.items() if len(v) >= 2)
    if args.max_ident:
        cad = cad[:args.max_ident]
    imp = sorted(n for n, v in por.items() if len(v) == 1)
    return por, cad, imp


def rodar(v, args):
    por, cad, imp = dados(args)
    t_ini = time.perf_counter()
    pl = construir(v)
    t_carga = time.perf_counter() - t_ini
    lote = v in ("P2", "P4L")
    etapas = defaultdict(list)
    G, G_esp, ids = [], [], []
    pend = []  # (k, e_esp, entrada) para o modo em lote

    def fechar_lote():
        if not pend:
            return
        t = time.perf_counter()
        E = pl.embeddings_lote([p[2] for p in pend])
        dt = (time.perf_counter() - t) / len(pend)
        for (k, e_esp, _), e in zip(pend, E):
            G.append(e)
            G_esp.append(e_esp)
            ids.append(k)
            etapas["rede"].append(dt)
        pend.clear()

    t_gal = time.perf_counter()
    for k, nome in enumerate(cad):
        foto, e_esp = sorted(por[nome])[0]
        jpg = preparar_jpeg(Path(args.lfw) / foto)
        t0 = time.perf_counter()
        rgb = np.asarray(Image.open(io.BytesIO(jpg)).convert("RGB"))
        t1 = time.perf_counter()
        rostos = pl.detectar(rgb)
        t2 = time.perf_counter()
        etapas["decodificacao"].append(t1 - t0)
        etapas["deteccao"].append(t2 - t1)
        if not rostos:
            continue
        f = rosto_central(rostos, rgb.shape[1], rgb.shape[0])
        x = pl.entrada_mfn(rgb, f["kp"])
        t3 = time.perf_counter()
        etapas["alinhamento"].append(t3 - t2)
        if lote:
            pend.append((k, e_esp, x))
            if len(pend) == LOTE:
                fechar_lote()
        else:
            e = _np(pl.mfn(x))[0]
            etapas["rede"].append(time.perf_counter() - t3)
            G.append(e / np.linalg.norm(e))
            G_esp.append(e_esp)
            ids.append(k)
    fechar_lote()
    t_gal = time.perf_counter() - t_gal
    G, G_esp, ids = np.stack(G), np.stack(G_esp), np.array(ids)

    ok = set(ids.tolist())
    Q, iq = [], []
    for k, nome in enumerate(cad):
        if k in ok:
            for _, e in sorted(por[nome])[1:]:
                Q.append(e)
                iq.append(k)
    for nome in imp:
        Q.append(por[nome][0][1])
        iq.append(-1)
    Q, iq = np.stack(Q), np.array(iq)
    d_s, f_s, dec_s, _ = avaliar(G, ids, Q, iq, 0.5)
    d_e, f_e, dec_e, _ = avaliar(G_esp, ids, Q, iq, 0.5)
    cos = (G * G_esp).sum(1)
    total = np.array(etapas["decodificacao"][:len(etapas["rede"])]) + np.array(etapas["deteccao"][:len(etapas["rede"])]) \
        + np.array(etapas["alinhamento"][:len(etapas["rede"])]) + np.array(etapas["rede"])
    ms = lambda a: dict(p50=1000 * float(np.median(a)), p95=1000 * float(np.percentile(a, 95)))  # noqa: E731
    return dict(
        variante=v, cadastros=int(len(ids)), carga_modelos_s=t_carga,
        latencia_ms={k: ms(a) for k, a in etapas.items()} | {"total": ms(total)},
        vazao_fotos_s=len(cad) / t_gal, galeria_inteira_s=t_gal,
        pico_ram_mb=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024,
        threads=torch.get_num_threads(),
        cos_placa=dict(mediana=float(np.median(cos)), p05=float(np.percentile(cos, 5))),
        DIR=d_s, FPIR=f_s, DIR_placa=d_e, FPIR_placa=f_e,
        decisoes_iguais=float((dec_s == dec_e).mean()),
        decisoes_iguais_genuinas=float((dec_s == dec_e)[iq >= 0].mean()))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jsonl", required=True)
    ap.add_argument("--lfw", required=True)
    ap.add_argument("--max-ident", type=int, default=0)
    ap.add_argument("--variante", choices=VARIANTES)
    ap.add_argument("--saida", default="x2_resultado.json")
    args = ap.parse_args()
    if args.variante:
        print("@X2 " + json.dumps(rodar(args.variante, args)), flush=True)
        return
    res = []
    for v in VARIANTES:
        cmd = [sys.executable, __file__, "--jsonl", args.jsonl, "--lfw", args.lfw, "--max-ident", str(args.max_ident),
               "--variante", v]
        out = subprocess.run(cmd, capture_output=True, text=True)
        linha = [l for l in out.stdout.splitlines() if l.startswith("@X2 ")]
        r = json.loads(linha[0][4:]) if linha else dict(variante=v, erro=out.stderr[-2000:])
        res.append(r)
        print(json.dumps(r, ensure_ascii=False), flush=True)
        Path(args.saida).write_text(json.dumps(res, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
