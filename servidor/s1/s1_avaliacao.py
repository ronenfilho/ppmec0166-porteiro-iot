"""S1 (backlog-entrega.md): o embedding gerado no servidor é compatível com o da placa?

O servidor roda o pipeline da placa reproduzido em pipeline_esp.py (MSR + MNP + alinhamento + MobileFaceNet int8,
lidos dos próprios .espdl do firmware). A referência são os embeddings que a placa gerou em 22/out para o LFW
(placa_mbf_parcial.jsonl, JPEG reencodado como na página do celular).

Teste funcional, que é o uso real do cadastro web: a galeria vem do servidor e as consultas vêm da placa.
- Identidades com >= 2 fotos: a 1ª foto (ordem alfabética) vira cadastro; as demais são consultas genuínas.
- Identidades com 1 foto: consultas impostoras (não cadastradas).
- Linha de base: a mesma galeria, mas com o embedding que a própria placa gerou para a foto do cadastro.
Métricas no limiar do porteiro (0,50): DIR, FPIR e concordância das decisões (mesmo id aceito ou mesma recusa).
Também o cosseno servidor x placa por foto de cadastro.

Uso: python s1_avaliacao.py --jsonl placa_mbf_parcial.jsonl --lfw dados/lfw [--max-ident N] [--saida s1.json]
"""
import argparse
import base64
import io
import json
import time
from collections import defaultdict
from pathlib import Path

import numpy as np
from PIL import Image, ImageOps

from pipeline_esp import PipelineEsp


def preparar_jpeg(caminho):
    """Mesmo reencode do extrator da placa: RGB, lado maior <= 640 px, JPEG q85."""
    img = ImageOps.exif_transpose(Image.open(caminho)).convert("RGB")
    k = min(1.0, 640 / max(img.size))
    if k < 1.0:
        img = img.resize((round(img.width * k), round(img.height * k)), Image.BILINEAR)
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=85)
    return buf.getvalue()


def rosto_central(rostos, w, h):
    return min(rostos, key=lambda f: np.hypot((f["box"][0] + f["box"][2]) / 2 - w / 2,
                                              (f["box"][1] + f["box"][3]) / 2 - h / 2))


def avaliar(G, ids_g, Q, ids_q, t):
    S = Q @ G.T
    j = S.argmax(1)
    s = S[np.arange(len(Q)), j]
    gen = ids_q >= 0
    aceito = s >= t
    dir_ = float(np.mean(aceito[gen] & (ids_g[j[gen]] == ids_q[gen])))
    fpir = float(np.mean(aceito[~gen]))
    decisao = np.where(aceito, ids_g[j], -1)
    return dir_, fpir, decisao, s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jsonl", required=True)
    ap.add_argument("--lfw", required=True)
    ap.add_argument("--max-ident", type=int, default=0)
    ap.add_argument("--limiar", type=float, default=0.5)
    ap.add_argument("--saida", default="s1_resultado.json")
    args = ap.parse_args()

    por = defaultdict(list)
    for linha in open(args.jsonl):
        r = json.loads(linha)
        if r.get("emb"):
            e = np.frombuffer(base64.b64decode(r["emb"]), "<f4")
            por[r["nome"]].append((r["foto"], e / np.linalg.norm(e)))
    cad = sorted(n for n, v in por.items() if len(v) >= 2)
    if args.max_ident:
        cad = cad[:args.max_ident]
    imp = sorted(n for n, v in por.items() if len(v) == 1)

    pl = PipelineEsp()
    G_srv, G_esp, ids_g, cos_cad, sem_rosto, tempos = [], [], [], [], [], []
    for k, nome in enumerate(cad):
        fotos = sorted(por[nome])
        foto, e_esp = fotos[0]
        rgb = np.asarray(Image.open(io.BytesIO(preparar_jpeg(Path(args.lfw) / foto))).convert("RGB"))
        t0 = time.perf_counter()
        rostos = pl(rgb)
        tempos.append(time.perf_counter() - t0)
        if not rostos:
            sem_rosto.append(foto)
            continue
        e_srv = rosto_central(rostos, rgb.shape[1], rgb.shape[0])["emb"]
        G_srv.append(e_srv)
        G_esp.append(e_esp)
        ids_g.append(k)
        cos_cad.append(float(e_srv @ e_esp))
    G_srv, G_esp, ids_g = np.stack(G_srv), np.stack(G_esp), np.array(ids_g)
    ok = set(ids_g.tolist())

    Q, ids_q = [], []
    for k, nome in enumerate(cad):
        if k in ok:
            for _, e in sorted(por[nome])[1:]:
                Q.append(e)
                ids_q.append(k)
    for nome in imp:
        Q.append(por[nome][0][1])
        ids_q.append(-1)
    Q, ids_q = np.stack(Q), np.array(ids_q)

    d_srv, f_srv, dec_srv, s_srv = avaliar(G_srv, ids_g, Q, ids_q, args.limiar)
    d_esp, f_esp, dec_esp, s_esp = avaliar(G_esp, ids_g, Q, ids_q, args.limiar)
    c = np.array(cos_cad)
    res = dict(
        cadastros=int(len(ids_g)), sem_rosto=len(sem_rosto), consultas_genuinas=int((ids_q >= 0).sum()),
        consultas_impostoras=int((ids_q < 0).sum()), limiar=args.limiar,
        cos_cadastro=dict(mediana=float(np.median(c)), p05=float(np.percentile(c, 5)), minimo=float(c.min()),
                          frac_ge_095=float((c >= 0.95).mean()), frac_ge_090=float((c >= 0.90).mean())),
        galeria_servidor=dict(DIR=d_srv, FPIR=f_srv),
        galeria_placa=dict(DIR=d_esp, FPIR=f_esp),
        concordancia_decisoes=float((dec_srv == dec_esp).mean()),
        concordancia_genuinas=float((dec_srv == dec_esp)[ids_q >= 0].mean()),
        concordancia_impostoras=float((dec_srv == dec_esp)[ids_q < 0].mean()),
        dif_score_top1=dict(mediana=float(np.median(s_srv - s_esp)), p95_abs=float(np.percentile(np.abs(s_srv - s_esp), 95))),
        tempo_por_foto_s=float(np.median(tempos)),
    )
    print(json.dumps(res, indent=2, ensure_ascii=False))
    Path(args.saida).write_text(json.dumps(res, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
