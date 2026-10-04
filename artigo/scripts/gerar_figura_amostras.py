#!/usr/bin/env python3
"""Figura de exemplos qualitativos do artigo (figuras/amostras.pdf), gerada a partir dos dados brutos da avaliação.

Linha 1 (contagem): caixas reais tracejadas e previstas pelo porteiro contínuas, sobre a mesma imagem
enviada ao S3 (<= 640 px). Fonte: docs/resultados/avaliacao/contagem_bruto.json.
Linha 2 (robustez): uma sonda genuína do LFW original e degradada, com a similaridade de cosseno com o
cadastro medida no S3. Fonte: docs/resultados/avaliacao/robustez_bruto.json.

Uso: .venv/bin/python artigo/scripts/gerar_figura_amostras.py
"""

import json
import random
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.patches as patches
import matplotlib.pyplot as plt
from PIL import Image

RAIZ = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(RAIZ / "tools" / "avaliacao"))
from avaliar_robustez import degradacoes  # noqa: E402

DADOS = RAIZ / "dados"
RES = RAIZ / "docs" / "resultados" / "avaliacao"
SAIDA = RAIZ / "artigo" / "figuras" / "amostras.pdf"

CONTAGEM = [  # (base, arquivo, título)
    ("pennfudan", "FudanPed00007.png", "(a) Penn-Fudan"),
    ("coco", "000000247917.jpg", "(b) COCO"),
    ("coco", "000000495146.jpg", "(c) COCO"),
    ("coco", "000000392481.jpg", "(d) COCO (sem pessoas)"),
]
SONDA_LFW = "Christopher_Walken"
DEGRADACOES = [("original", "(e) original"), ("luz_20pct", "(f) brilho 20%"),
               ("desfoque_r4", "(g) desfoque $r$=4"), ("oclusao_boca_mascara", "(h) oclusão boca/nariz")]


def imagem_enviada(base, arquivo):
    p = DADOS / ("PennFudanPed/PNGImages" if base == "pennfudan" else "coco/val2017") / arquivo
    img = Image.open(p).convert("RGB")
    k = min(1.0, 640 / max(img.size))
    return img.resize((round(img.width * k), round(img.height * k)), Image.BILINEAR) if k < 1 else img


def main():
    plt.rcParams.update({"font.size": 7, "font.family": "serif"})
    bruto = {(l["base"], l["arquivo"]): l for l in json.loads((RES / "contagem_bruto.json").read_text())}
    rob = json.loads((RES / "robustez_bruto.json").read_text())

    fig, eixos = plt.subplots(2, 4, figsize=(7.16, 3.7), gridspec_kw={"height_ratios": [1.15, 1]},
                             layout="constrained")
    for ax, (base, arq, titulo) in zip(eixos[0], CONTAGEM):
        l = bruto[(base, arq)]
        ax.imshow(imagem_enviada(base, arq))
        for x1, y1, x2, y2 in l["gt"]:
            ax.add_patch(patches.Rectangle((x1, y1), x2 - x1, y2 - y1, fill=False, ec="red", lw=0.8, ls="--"))
        for x1, y1, x2, y2 in l["pred"]:
            ax.add_patch(patches.Rectangle((x1, y1), x2 - x1, y2 - y1, fill=False, ec="lime", lw=1.3))
        ax.set_title(f"{titulo}\nreais {len(l['gt'])}, previstas {len(l['pred'])}", fontsize=7)

    from avaliar_reconhecimento import indice_lfw
    foto = indice_lfw()[SONDA_LFW][1]  # 2ª foto = sonda genuína (a 1ª foi cadastrada)
    original = Image.open(foto).convert("RGB")
    funcs = degradacoes(random.Random(0))
    for ax, (chave, titulo) in zip(eixos[1], DEGRADACOES):
        r = next(x for x in rob[chave] if x["tipo"] == "genuina" and x["verdade"] == SONDA_LFW)
        ax.imshow(funcs[chave](original))
        if not r["detectou"]:
            txt = "rosto não detectado"
        else:
            txt = f"similaridade {r['sim']:.2f} " + ("(reconhecido)" if r["sim"] >= 0.5 else "(recusado)")
        ax.set_title(f"{titulo}\n{txt}".replace(".", ","), fontsize=7)
    for ax in eixos.ravel():
        ax.set_xticks([])
        ax.set_yticks([])
    SAIDA.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(SAIDA, dpi=200)
    print("figura em", SAIDA)


if __name__ == "__main__":
    main()
