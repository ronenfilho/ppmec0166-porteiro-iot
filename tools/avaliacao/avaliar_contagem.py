#!/usr/bin/env python3
"""Avaliação da contagem de pessoas (marco 6) com bases públicas, rodando contra o porteiro na LAN.

Bases:
  - Penn-Fudan Pedestrian (170 imagens, pedestres em vias urbanas): todas.
  - COCO val2017: amostra fixa (semente) de imagens com pessoas + imagens sem pessoa (falsos positivos).

Cada imagem passa pelo mesmo preparo da página (<= 640 px, JPEG q85) e vai para POST /api/consulta.
Métricas: erro de contagem (MAE, viés, acerto exato, acerto ±1) e detecção (precisão/recall/F1 com IoU >= 0,5),
com recall por faixa de altura da pessoa na imagem enviada. Não altera a base de rostos do porteiro.

Uso: .venv/bin/python tools/avaliacao/avaliar_contagem.py http://IP_DO_S3 [--coco 200 --coco-vazias 30]
"""

import argparse
import json
import random
import re
import time
import urllib.request
from collections import defaultdict

from comum import DADOS, Porteiro, mediana, p95, preparar_jpeg, salvar_json

FAIXAS = [(0, 50), (50, 100), (100, 200), (200, 10_000)]  # altura da pessoa (px) na imagem enviada
ALTURA_MIN_VISIVEL = 50  # recorte "pessoas visíveis": abaixo disso o detector PICO não é projetado para atuar


def iou(a, b):
    ix = max(0, min(a[2], b[2]) - max(a[0], b[0]))
    iy = max(0, min(a[3], b[3]) - max(a[1], b[1]))
    inter = ix * iy
    uni = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter
    return inter / uni if uni > 0 else 0.0


def casar(gt, pred, limiar=0.5):
    """Casamento guloso por IoU (pred em ordem de score). Retorna lista de índices de GT casados."""
    usados, casados = set(), []
    for p in pred:
        melhor, j_melhor = limiar, None
        for j, g in enumerate(gt):
            if j not in usados and iou(p, g) >= melhor:
                melhor, j_melhor = iou(p, g), j
        if j_melhor is not None:
            usados.add(j_melhor)
            casados.append(j_melhor)
    return usados


def carregar_pennfudan():
    base = DADOS / "PennFudanPed"
    itens = []
    for ann in sorted((base / "Annotation").glob("*.txt")):
        txt = ann.read_text(errors="ignore")
        caixas = list(dict.fromkeys(re.findall(
            r'Bounding box for object \d+ "[^"]*" \(Xmin, Ymin\) - \(Xmax, Ymax\) : \((\d+), (\d+)\) - \((\d+), (\d+)\)',
            txt)))
        caixas = [tuple(map(int, c)) for c in caixas]
        img = base / "PNGImages" / (ann.stem + ".png")
        itens.append({"base": "pennfudan", "arquivo": img.name, "caminho": img, "gt": caixas})
    return itens


def carregar_coco(n_com, n_vazias, semente):
    ann = json.loads((DADOS / "coco" / "instances_val2017.json").read_text())
    pessoas = defaultdict(list)
    crowd = set()
    for a in ann["annotations"]:
        if a["category_id"] == 1:
            if a["iscrowd"]:
                crowd.add(a["image_id"])
            else:
                x, y, w, h = a["bbox"]
                pessoas[a["image_id"]].append((x, y, x + w, y + h))
    imgs = {i["id"]: i for i in ann["images"]}
    rnd = random.Random(semente)
    com = sorted(i for i in pessoas if i not in crowd)  # sem anotações "crowd" (contagem indefinida)
    sem = sorted(i for i in imgs if i not in pessoas and i not in crowd)
    escolha = rnd.sample(com, n_com) + rnd.sample(sem, n_vazias)
    destino = DADOS / "coco" / "val2017"
    destino.mkdir(parents=True, exist_ok=True)
    itens = []
    for iid in escolha:
        info = imgs[iid]
        caminho = destino / info["file_name"]
        if not caminho.exists():
            urllib.request.urlretrieve(info["coco_url"], caminho)
        itens.append({"base": "coco", "arquivo": info["file_name"], "caminho": caminho, "gt": pessoas.get(iid, [])})
    return itens


def resumir(linhas):
    def bloco(ls, filtro_altura):
        if not ls:
            return None
        erros, exato, um, tp, fp, fn = [], 0, 0, 0, 0, 0
        rec_faixa = defaultdict(lambda: [0, 0])  # faixa -> [casados, total]
        for l in ls:
            gt = [g for g in l["gt"] if g[3] - g[1] >= filtro_altura]
            pred = l["pred"]
            # predições casadas com GT abaixo do filtro não contam como FP
            todos_gt = l["gt"]
            casados_todos = casar(todos_gt, pred)
            casados_visiveis = {j for j in casados_todos if todos_gt[j][3] - todos_gt[j][1] >= filtro_altura}
            n_pred_validas = len(pred) - (len(casados_todos) - len(casados_visiveis))
            tp += len(casados_visiveis)
            fp += n_pred_validas - len(casados_visiveis)
            fn += len(gt) - len(casados_visiveis)
            e = n_pred_validas - len(gt)
            erros.append(e)
            exato += e == 0
            um += abs(e) <= 1
            for j, g in enumerate(todos_gt):
                h = g[3] - g[1]
                if h < filtro_altura:
                    continue
                for lo, hi in FAIXAS:
                    if lo <= h < hi:
                        rec_faixa[f"{lo}-{hi if hi < 10_000 else '+'}"][1] += 1
                        rec_faixa[f"{lo}-{hi if hi < 10_000 else '+'}"][0] += j in casados_visiveis
        prec = tp / (tp + fp) if tp + fp else float("nan")
        rec = tp / (tp + fn) if tp + fn else float("nan")
        return {
            "imagens": len(ls),
            "pessoas_gt": sum(1 for l in ls for g in l["gt"] if g[3] - g[1] >= filtro_altura),
            "mae": sum(abs(e) for e in erros) / len(erros),
            "vies_medio": sum(erros) / len(erros),
            "acerto_exato": exato / len(ls),
            "acerto_mais_menos_1": um / len(ls),
            "precisao": prec,
            "recall": rec,
            "f1": 2 * prec * rec / (prec + rec) if prec + rec else float("nan"),
            "recall_por_altura_px": {k: (v[0] / v[1] if v[1] else None, v[1]) for k, v in sorted(rec_faixa.items())},
        }

    out = {}
    for base in sorted({l["base"] for l in linhas}):
        ls = [l for l in linhas if l["base"] == base]
        out[base] = {
            "todas_as_pessoas": bloco(ls, 0),
            f"pessoas_com_altura_ge_{ALTURA_MIN_VISIVEL}px": bloco(ls, ALTURA_MIN_VISIVEL),
            "latencia_pessoas_ms": {"mediana": mediana([l["t_pessoas"] for l in ls]),
                                    "p95": p95([l["t_pessoas"] for l in ls])},
            "latencia_requisicao_ms": {"mediana": mediana([l["t_req"] for l in ls]),
                                       "p95": p95([l["t_req"] for l in ls])},
        }
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("--coco", type=int, default=200, help="imagens COCO com pessoas")
    ap.add_argument("--coco-vazias", type=int, default=30, help="imagens COCO sem pessoas (falsos positivos)")
    ap.add_argument("--semente", type=int, default=2026)
    ap.add_argument("--sufixo", default="", help="sufixo dos arquivos de resultado (ex: _4mb)")
    a = ap.parse_args()
    s3 = Porteiro(a.base)
    print("status:", s3.status())

    itens = carregar_pennfudan() + carregar_coco(a.coco, a.coco_vazias, a.semente)
    print(f"{len(itens)} imagens")
    linhas = []
    t_ini = time.time()
    for i, it in enumerate(itens, 1):
        jpeg, k, (w, h) = preparar_jpeg(it["caminho"])
        gt = [tuple(round(v * k) for v in g) for g in it["gt"]]
        st, j, ms = s3.consultar(jpeg)
        if st != 200:
            print(f"  [{i}] {it['arquivo']}: HTTP {st} {j}")
            continue
        pred = [tuple(p["box"]) for p in sorted(j["pessoas"], key=lambda p: -p["score"])]
        linhas.append({"base": it["base"], "arquivo": it["arquivo"], "largura": w, "altura": h, "gt": gt,
                       "pred": pred, "scores": [p["score"] for p in j["pessoas"]],
                       "t_pessoas": j["tempos_ms"]["pessoas"], "t_req": ms, "bytes": len(jpeg)})
        if i % 25 == 0:
            print(f"  {i}/{len(itens)} ({time.time() - t_ini:.0f} s)")

    resumo = resumir(linhas)
    salvar_json(f"contagem_bruto{a.sufixo}.json", linhas)
    p = salvar_json(f"contagem_resumo{a.sufixo}.json", resumo)
    print(json.dumps(resumo, ensure_ascii=False, indent=1))
    print("resumo em", p)


if __name__ == "__main__":
    main()
