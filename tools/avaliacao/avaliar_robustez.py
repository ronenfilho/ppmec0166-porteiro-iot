#!/usr/bin/env python3
"""Robustez do reconhecimento a degradações de captura (marco 6), com o LFW, contra o porteiro na LAN.

Galeria fixa de identidades do LFW (1ª foto, sem degradação: o cadastro é feito em boas condições).
Sondas genuínas (2ª foto) e impostoras (identidades de foto única) passam por cada degradação antes do
preparo padrão da página (<= 640 px, JPEG q85). Mede-se, por degradação: taxa de detecção de rosto,
rank-1, DIR e FPIR nos limiares 0,40 e 0,50 (ver avaliar_reconhecimento.py para as definições).

Degradações simulam o que acontece numa porta real: pouca luz, desfoque de movimento/foco, compressão
forte, rosto pequeno/baixa resolução, inclinação da cabeça, oclusão parcial (máscara/óculos escuros).

APAGA a base de rostos do porteiro no início e no fim: exige --limpar-base (faça backup antes).

Uso: .venv/bin/python tools/avaliacao/avaliar_robustez.py http://IP --token TOKEN --limpar-base
"""

import argparse
import json
import random
import sys

from PIL import Image, ImageDraw, ImageEnhance, ImageFilter
import io

from avaliar_reconhecimento import indice_lfw, rosto_central
from comum import Porteiro, preparar_jpeg, salvar_json


def jpeg_q(img, q):
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=q)
    return Image.open(io.BytesIO(buf.getvalue())).convert("RGB")


def reduzir(img, lado):
    k = lado / max(img.size)
    return img.resize((max(1, round(img.width * k)), max(1, round(img.height * k))), Image.BILINEAR)


def ocluir(img, y0, y1):
    """Faixa preta horizontal entre as frações y0..y1 da altura (o LFW centraliza o rosto)."""
    im = img.copy()
    w, h = im.size
    ImageDraw.Draw(im).rectangle([w * 0.25, h * y0, w * 0.75, h * y1], fill=(0, 0, 0))
    return im


def ruido(img, sigma, rnd):
    import numpy as np
    a = np.asarray(img).astype("float32")
    a += np.random.default_rng(rnd.randrange(1 << 30)).normal(0, sigma, a.shape)
    return Image.fromarray(a.clip(0, 255).astype("uint8"))


def degradacoes(rnd):
    return {
        "original": lambda im: im,
        "luz_40pct": lambda im: ImageEnhance.Brightness(im).enhance(0.4),
        "luz_20pct": lambda im: ImageEnhance.Brightness(im).enhance(0.2),
        "contraste_50pct": lambda im: ImageEnhance.Contrast(im).enhance(0.5),
        "desfoque_r2": lambda im: im.filter(ImageFilter.GaussianBlur(2)),
        "desfoque_r4": lambda im: im.filter(ImageFilter.GaussianBlur(4)),
        "jpeg_q20": lambda im: jpeg_q(im, 20),
        "jpeg_q10": lambda im: jpeg_q(im, 10),
        "ruido_s15": lambda im: ruido(im, 15, rnd),
        "lado_160px": lambda im: reduzir(im, 160),
        "lado_120px": lambda im: reduzir(im, 120),
        "lado_80px": lambda im: reduzir(im, 80),
        "rotacao_15": lambda im: im.rotate(15, resample=Image.BILINEAR, fillcolor=(128, 128, 128)),
        "rotacao_30": lambda im: im.rotate(30, resample=Image.BILINEAR, fillcolor=(128, 128, 128)),
        "oclusao_olhos": lambda im: ocluir(im, 0.36, 0.50),
        "oclusao_boca_mascara": lambda im: ocluir(im, 0.55, 0.85),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("--token", required=True)
    ap.add_argument("--limpar-base", action="store_true")
    ap.add_argument("--galeria", type=int, default=100)
    ap.add_argument("--impostoras", type=int, default=100)
    ap.add_argument("--semente", type=int, default=2026)
    ap.add_argument("--sufixo", default="")
    a = ap.parse_args()
    if not a.limpar_base:
        sys.exit("Este teste APAGA a base de rostos do porteiro. Rode de novo com --limpar-base para confirmar.")

    s3 = Porteiro(a.base, a.token)
    rnd = random.Random(a.semente)
    pessoas = indice_lfw()
    multi = [n for n, f in pessoas.items() if len(f) >= 2]
    unicas = [n for n, f in pessoas.items() if len(f) == 1]
    rnd.shuffle(multi)
    impostoras = rnd.sample(unicas, a.impostoras)

    assert s3.excluir_todos() == 204, "falha ao limpar a base"
    id2nome, galeria = {}, []
    for nome in multi:
        if len(galeria) >= a.galeria:
            break
        st, j, _ = s3.cadastrar(preparar_jpeg(pessoas[nome][0])[0], nome)
        if st == 201:
            id2nome[j["id"]] = nome
            galeria.append(nome)
    print(f"galeria: {len(galeria)} identidades cadastradas")

    resultados, bruto = {}, {}
    for nome_deg, f in degradacoes(rnd).items():
        linhas = []
        for tipo, nomes, idx in (("genuina", galeria, 1), ("impostora", impostoras, 0)):
            for n in nomes:
                img = Image.open(pessoas[n][idx]).convert("RGB")
                jpeg, _, (w, h) = preparar_jpeg(f(img))
                st, j, _ = s3.consultar(jpeg)
                r = rosto_central(j, w, h) if st == 200 else None
                linhas.append({"tipo": tipo, "verdade": n, "detectou": r is not None,
                               "top1": id2nome.get(r["id"]) if r else None, "sim": r["similaridade"] if r else None})
        gen = [l for l in linhas if l["tipo"] == "genuina"]
        imp = [l for l in linhas if l["tipo"] == "impostora"]

        def dir_(t):
            return sum(1 for l in gen if l["detectou"] and l["top1"] == l["verdade"] and l["sim"] >= t) / len(gen)

        def fpir(t):
            return sum(1 for l in imp if l["detectou"] and l["sim"] >= t) / len(imp)

        m = {
            "deteccao_genuinas": sum(l["detectou"] for l in gen) / len(gen),
            "deteccao_impostoras": sum(l["detectou"] for l in imp) / len(imp),
            "rank1": sum(1 for l in gen if l["detectou"] and l["top1"] == l["verdade"]) / len(gen),
            "DIR@0.40": dir_(0.40), "FPIR@0.40": fpir(0.40),
            "DIR@0.50": dir_(0.50), "FPIR@0.50": fpir(0.50),
        }
        resultados[nome_deg], bruto[nome_deg] = m, linhas
        print(f"  {nome_deg:22s} det={m['deteccao_genuinas']:.2f} rank1={m['rank1']:.2f} "
              f"DIR@.5={m['DIR@0.50']:.2f} FPIR@.5={m['FPIR@0.50']:.2f} DIR@.4={m['DIR@0.40']:.2f} FPIR@.4={m['FPIR@0.40']:.2f}")

    s3.excluir_todos()
    salvar_json(f"robustez_bruto{a.sufixo}.json", bruto)
    p = salvar_json(f"robustez_resumo{a.sufixo}.json",
                    {"galeria": len(galeria), "impostoras": len(impostoras), "degradacoes": resultados})
    print("resumo em", p, "— base do porteiro limpa ao final")


if __name__ == "__main__":
    main()
