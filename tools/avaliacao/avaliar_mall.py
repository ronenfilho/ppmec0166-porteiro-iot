#!/usr/bin/env python3
"""Contagem de pessoas em multidão (Mall dataset) contra o porteiro na LAN — caso-limite de densidade.

Mall (Chen et al., BMVC 2012): shopping, câmera fixa elevada, 640x480, 2.000 frames consecutivos com 13–53 pessoas,
anotadas por um PONTO na cabeça (sem caixa). Por isso:
  - contagem: previstas × anotadas (MAE, viés, erro relativo), por faixa de densidade;
  - casamento individual: uma caixa prevista "acerta" uma cabeça se o ponto estiver dentro da caixa, no terço
    superior (onde fica a cabeça de uma pessoa em pé); casamento guloso 1:1 por score -> precisão e recall.
Frames consecutivos são muito correlacionados: usa-se 1 a cada --passo (padrão 4 -> 500 frames).
Não altera a base de rostos do porteiro.

Uso: .venv/bin/python tools/avaliacao/avaliar_mall.py http://IP_DO_S3 [--passo 4]
"""

import argparse
import json
import time

import scipy.io as sio

from comum import DADOS, Porteiro, mediana, p95, preparar_jpeg, salvar_json

FAIXAS = [(0, 25), (25, 35), (35, 45), (45, 100)]  # pessoas por frame


def casar_cabecas(pred, cabecas):
    usados, acertos = set(), 0
    for (x1, y1, x2, y2) in pred:
        topo = y1 + (y2 - y1) / 3
        for j, (hx, hy) in enumerate(cabecas):
            if j not in usados and x1 <= hx <= x2 and y1 <= hy <= topo:
                usados.add(j)
                acertos += 1
                break
    return acertos


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("--passo", type=int, default=4)
    ap.add_argument("--sufixo", default="")
    a = ap.parse_args()
    s3 = Porteiro(a.base)
    raiz = DADOS / "mall" / "mall_dataset"
    gt = sio.loadmat(raiz / "mall_gt.mat")
    contagens = gt["count"].ravel()
    cabecas = [gt["frame"][0][i]["loc"][0][0] for i in range(len(contagens))]

    linhas, t0 = [], time.time()
    idx = list(range(0, len(contagens), a.passo))
    for k, i in enumerate(idx, 1):
        jpeg, _, _ = preparar_jpeg(raiz / "frames" / f"seq_{i + 1:06d}.jpg")
        st, j, ms = s3.consultar(jpeg)
        if st != 200:
            print(f"  frame {i + 1}: HTTP {st}")
            continue
        pred = [tuple(p["box"]) for p in sorted(j["pessoas"], key=lambda p: -p["score"])]
        heads = [(float(x), float(y)) for x, y in cabecas[i]]
        linhas.append({"frame": i + 1, "gt": int(contagens[i]), "pred": len(pred), "acertos": casar_cabecas(pred, heads),
                       "caixas": pred, "t_pessoas": j["tempos_ms"]["pessoas"], "t_req": ms})
        if k % 100 == 0:
            print(f"  {k}/{len(idx)} ({time.time() - t0:.0f} s)")

    def bloco(ls):
        n_gt, n_pred, ac = sum(l["gt"] for l in ls), sum(l["pred"] for l in ls), sum(l["acertos"] for l in ls)
        err = [l["pred"] - l["gt"] for l in ls]
        return {"frames": len(ls), "pessoas_gt": n_gt, "pessoas_previstas": n_pred,
                "mae": sum(abs(e) for e in err) / len(ls), "vies_medio": sum(err) / len(ls),
                "erro_relativo_medio": sum(abs(l["pred"] - l["gt"]) / l["gt"] for l in ls) / len(ls),
                "precisao_cabeca": ac / n_pred if n_pred else float("nan"), "recall_cabeca": ac / n_gt,
                "previstas_por_frame_mediana": mediana([l["pred"] for l in ls]),
                "gt_por_frame_mediana": mediana([l["gt"] for l in ls])}

    resumo = {"base": "Mall", "passo": a.passo, "geral": bloco(linhas),
              "por_densidade": {f"{lo}-{hi}": bloco([l for l in linhas if lo <= l["gt"] < hi])
                                for lo, hi in FAIXAS if any(lo <= l["gt"] < hi for l in linhas)},
              "latencia_pessoas_ms": {"mediana": mediana([l["t_pessoas"] for l in linhas]),
                                      "p95": p95([l["t_pessoas"] for l in linhas])},
              "latencia_requisicao_ms": {"mediana": mediana([l["t_req"] for l in linhas]),
                                         "p95": p95([l["t_req"] for l in linhas])}}
    salvar_json(f"mall_bruto{a.sufixo}.json", linhas)
    p = salvar_json(f"mall_resumo{a.sufixo}.json", resumo)
    print(json.dumps(resumo, ensure_ascii=False, indent=1))
    print("resumo em", p)


if __name__ == "__main__":
    main()
