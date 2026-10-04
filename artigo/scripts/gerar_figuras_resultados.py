#!/usr/bin/env python3
"""Gera as figuras da seção de Resultados (artigo/figuras/res-*.pdf).

Lê somente docs/resultados/avaliacao/*.json (bateria com partição de 1 MB) e,
se existirem, os arquivos com sufixo _4mb (bateria com partição de 4 MB).
Também imprime no terminal os números derivados citados no texto
(custo por cadastro, PSRAM por cadastro etc.), para conferência.

Uso (a partir da raiz do repositório):
    .venv/bin/python artigo/scripts/gerar_figuras_resultados.py
    .venv/bin/python artigo/scripts/gerar_figuras_resultados.py --sufixo-extra _4mb
"""
import argparse
import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
from matplotlib.ticker import FuncFormatter  # noqa: E402

RAIZ = Path(__file__).resolve().parents[2]
DADOS = RAIZ / "docs" / "resultados" / "avaliacao"
SAIDA = RAIZ / "artigo" / "figuras"

LARGURA = 3.4  # polegadas: uma coluna IEEE

plt.rcParams.update({
    "font.family": "serif",
    "font.serif": ["Times New Roman", "Times", "Nimbus Roman", "DejaVu Serif"],
    "mathtext.fontset": "stix",
    "font.size": 8,
    "axes.labelsize": 8,
    "axes.titlesize": 8,
    "legend.fontsize": 7,
    "xtick.labelsize": 7,
    "ytick.labelsize": 7,
    "axes.linewidth": 0.6,
    "lines.linewidth": 1.1,
    "lines.markersize": 3.5,
    "grid.linewidth": 0.4,
    "grid.alpha": 0.5,
    "pdf.fonttype": 42,
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.02,
})


def virgula(fmt):
    """Formatador de eixo com vírgula decimal (pt-BR)."""
    return FuncFormatter(lambda v, _: (fmt % v).replace(".", ","))


def carregar(nome, sufixo=""):
    caminho = DADOS / f"{nome}{sufixo}.json"
    if not caminho.exists():
        return None
    with open(caminho, encoding="utf-8") as f:
        return json.load(f)


def curva(ponto):
    return {round(c["limiar"], 2): (c["DIR"], c["FPIR"]) for c in ponto["curva"]}


# --------------------------------------------------------------------------
# Figura 1: DIR e FPIR x limiar para alguns tamanhos de base (LFW)
# --------------------------------------------------------------------------
def fig_curva_lfw(rec, rec_extra):
    # Com a bateria de 4 MB (firmware final, N até 1.200), todas as curvas vêm dela;
    # sem ela, usa a bateria de 1 MB (N até 400).
    fonte = rec_extra if rec_extra else rec
    pontos = {p["N"]: p for p in fonte["pontos"]}
    ns = [n for n in (10, 100, 400) if n in pontos]
    maior = max(pontos)
    if maior > 400:
        ns.append(maior)
    selecao = [(n, pontos[n]) for n in ns]

    estilos = [("o", "0.6"), ("s", "0.4"), ("^", "0.2"), ("D", "0.0")]
    fig, ax = plt.subplots(figsize=(LARGURA, 2.25))
    for (n, p), (marc, cor) in zip(selecao, estilos):
        c = curva(p)
        ts = sorted(t for t in c if 0.15 <= t <= 0.75)
        ax.plot(ts, [c[t][0] for t in ts], marker=marc, color=cor, ls="-")
        ax.plot(ts, [c[t][1] for t in ts], marker=marc, color=cor, ls="--",
                mfc="white")
    for t, rot in ((0.40, "0,40"), (0.50, "0,50")):
        ax.axvline(t, color="0.6", lw=0.6, ls=":")
        ax.text(t, 1.03, f"t={rot}", ha="center", va="bottom", fontsize=6.5)
    ax.set_xlabel("Limiar de similaridade $t$")
    ax.set_ylabel("Taxa")
    ax.set_ylim(-0.03, 1.03)
    ax.set_xlim(0.14, 0.76)
    ax.xaxis.set_major_formatter(virgula("%.1f"))
    ax.yaxis.set_major_formatter(virgula("%.1f"))
    ax.grid(True)
    from matplotlib.lines import Line2D
    alcas = [Line2D([], [], color=cor, marker=marc, ls="none",
                    label=f"N={n:,}".replace(",", "."))
             for (n, _), (marc, cor) in zip(selecao, estilos)]
    alcas += [Line2D([], [], color="k", ls="-", label="DIR"),
              Line2D([], [], color="k", ls="--", label="FPIR")]
    ax.legend(handles=alcas, ncol=len(alcas), loc="lower center",
              bbox_to_anchor=(0.5, 1.07), frameon=False, handlelength=1.6,
              columnspacing=0.6, handletextpad=0.2)
    fig.savefig(SAIDA / "res-curva-lfw.pdf")
    plt.close(fig)


# --------------------------------------------------------------------------
# Figura 2: tempo de reconhecimento por rosto e PSRAM livre x N
# --------------------------------------------------------------------------
# Guarda de reserva de PSRAM do firmware final (maior bloco livre), marco6-avaliacao.md §7.
GUARDA_PSRAM_KB = 1536


def ajustes(rotulo, pts):
    n = np.array([p["N"] for p in pts])
    t = np.array([p["reconhecer_por_rosto_ms"]["mediana"] for p in pts])
    m = np.array([p["memoria_kb"]["psram_livre"] for p in pts], dtype=float)
    ri = [p["memoria_kb"]["interna_livre"] for p in pts]
    a, b = np.polyfit(n, t, 1)
    print(f"[latencia-n] {rotulo}: reconhecer = {b:.2f} ms + {a*1000:.1f} us x N "
          f"(N={n.min()}..{n.max()}; {t.min():.1f}..{t.max():.1f} ms)")
    sel = n >= 25  # N=10 inclui alocação inicial da base
    am, _ = np.polyfit(n[sel], m[sel], 1)
    print(f"[latencia-n] {rotulo}: PSRAM livre cai {-am:.2f} KB/cadastro (N>=25); "
          f"livre em N={n.max()}: {m[-1]:.0f} KB (maior bloco "
          f"{pts[-1]['memoria_kb']['psram_maior_bloco']} KB); RAM interna {min(ri)}..{max(ri)} KB")
    return n, t, m


def fig_latencia_n(rec, rec_extra):
    fig, ax = plt.subplots(figsize=(LARGURA, 2.3))
    ax2 = ax.twinx()
    # Uma única execução por figura: com a bateria de 4 MB (N até 1.200), só ela é
    # plotada; a de 1 MB só aparece (e só é ajustada no terminal) quando não há outra.
    pts1 = sorted(rec["pontos"], key=lambda p: p["N"])
    n1, t1, m1 = ajustes("partição 1 MB", pts1)
    todos_t = []
    if rec_extra:
        pts4 = sorted(rec_extra["pontos"], key=lambda p: p["N"])
        n4, t4, m4 = ajustes("partição 4 MB", pts4)
        b4 = np.array([p["memoria_kb"]["psram_maior_bloco"] for p in pts4])
        ax.plot(n4, t4, marker="s", color="k", ls="-", label="reconhecer por rosto")
        ax2.plot(n4, m4 / 1024, marker="^", color="0.45", ls="--", mfc="white",
                 label="PSRAM livre")
        ax2.plot(n4, b4 / 1024, marker="v", color="0.45", ls=":", mfc="white",
                 label="maior bloco livre")
        ax2.axhline(GUARDA_PSRAM_KB / 1024, color="0.3", lw=0.7, ls="-.")
        ax2.text(n4.max(), GUARDA_PSRAM_KB / 1024 - 0.08, "guarda 1.536 KB",
                 ha="right", va="top", fontsize=6.5, color="0.3")
        todos_t += list(t4)
    else:
        ax.plot(n1, t1, marker="o", color="k", ls="-", label="reconhecer por rosto")
        todos_t += list(t1)
        ax2.plot(n1, m1 / 1024, marker="^", color="0.45", ls="--", mfc="white",
                 label="PSRAM livre")
    ax.set_xlabel("Cadastros na base (N)")
    ax.set_ylabel("Reconhecer por rosto (ms)")
    ax2.set_ylabel("PSRAM (MB)", color="0.35")
    ax2.tick_params(axis="y", colors="0.35")
    ax.yaxis.set_major_formatter(virgula("%.0f"))
    ax2.yaxis.set_major_formatter(virgula("%.0f"))
    ax.xaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:,.0f}".replace(",", ".")))
    lo, hi = min(todos_t), max(todos_t)
    ax.set_ylim(lo - 0.08 * (hi - lo), hi + 0.08 * (hi - lo))
    ax2.set_ylim(0, 6)
    ax.grid(True)
    h1, l1 = ax.get_legend_handles_labels()
    h2, l2 = ax2.get_legend_handles_labels()
    ax.legend(h1 + h2, l1 + l2, loc="lower center", bbox_to_anchor=(0.5, 1.0),
              ncol=2, frameon=False, handlelength=2.4, columnspacing=1.0)
    fig.savefig(SAIDA / "res-latencia-n.pdf")
    plt.close(fig)


# --------------------------------------------------------------------------
# Figura 3: recall por faixa de altura da pessoa (Penn-Fudan x COCO)
# --------------------------------------------------------------------------
def fig_recall_altura(cont):
    faixas = [("0-50", "<50"), ("50-100", "50–100"), ("100-200", "100–200"),
              ("200-+", r"$\geq$200")]
    bases = [("pennfudan", "Penn-Fudan", "0.25", ""),
             ("coco", "COCO val2017", "white", "////")]
    x = np.arange(len(faixas))
    w = 0.38
    fig, ax = plt.subplots(figsize=(LARGURA, 1.95))
    for i, (chave, rotulo, cor, hatch) in enumerate(bases):
        rpa = cont[chave]["todas_as_pessoas"]["recall_por_altura_px"]
        r = [rpa[f][0] for f, _ in faixas]
        q = [rpa[f][1] for f, _ in faixas]
        pos = x + (i - 0.5) * w
        ax.bar(pos, r, w, color=cor, hatch=hatch, edgecolor="k", lw=0.6,
               label=rotulo)
        for xi, ri in zip(pos, r):
            ax.text(xi, ri + 0.02, f"{ri*100:.0f}%", ha="center",
                    va="bottom", fontsize=6.5)
    ax.set_xticks(x)
    ax.set_xticklabels([r for _, r in faixas])
    ax.set_xlabel("Altura da pessoa na imagem enviada (px)")
    ax.set_ylabel("Recall")
    ax.set_ylim(0, 1.05)
    ax.yaxis.set_major_formatter(virgula("%.1f"))
    ax.grid(True, axis="y")
    ax.set_axisbelow(True)
    ax.legend(loc="upper left", frameon=False)
    fig.savefig(SAIDA / "res-recall-altura.pdf")
    plt.close(fig)


def comparar_contagem(sufixo):
    """Confere se a repetição da contagem (outro firmware) mudou as previsões."""
    a, b = carregar("contagem_bruto"), carregar("contagem_bruto", sufixo)
    if a is None or b is None:
        return
    iguais = sum(x["arquivo"] == y["arquivo"] and x["pred"] == y["pred"]
                 for x, y in zip(a, b))
    print(f"[contagem] {sufixo}: {iguais}/{len(a)} imagens com previsões idênticas "
          f"à bateria de 1 MB")
    rb = carregar("contagem_resumo", sufixo)
    for base in ("pennfudan", "coco"):
        lp, lr = rb[base]["latencia_pessoas_ms"], rb[base]["latencia_requisicao_ms"]
        print(f"[contagem] {sufixo} {base}: detector mediana {lp['mediana']:.1f} / p95 "
              f"{lp['p95']:.1f} ms; requisição mediana {lr['mediana']:.0f} / p95 {lr['p95']:.0f} ms")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--sufixo-extra", default="_4mb",
                    help="sufixo da bateria adicional (padrão: _4mb); ignorada se ausente")
    args = ap.parse_args()
    SAIDA.mkdir(parents=True, exist_ok=True)

    rec = carregar("reconhecimento_resumo")
    cont = carregar("contagem_resumo")
    rec_extra = carregar("reconhecimento_resumo", args.sufixo_extra)
    print(f"[dados] reconhecimento{args.sufixo_extra}: "
          f"{'incluída' if rec_extra else 'ausente (só 1 MB)'}")
    print(f"[capacidade] 1 MB: {rec['cadastros_feitos']} cadastros; recusas "
          f"{rec['recusas_cadastro']} {rec['recusas_por_motivo']}")
    if rec_extra:
        print(f"[capacidade] {args.sufixo_extra}: {rec_extra.get('cadastros_feitos')} "
              f"cadastros; recusas {rec_extra.get('recusas_cadastro')} "
              f"{rec_extra.get('recusas_por_motivo')}")

    fig_curva_lfw(rec, rec_extra)
    fig_latencia_n(rec, rec_extra)
    fig_recall_altura(cont)
    comparar_contagem(args.sufixo_extra)
    print(f"[ok] figuras em {SAIDA}")


if __name__ == "__main__":
    main()
