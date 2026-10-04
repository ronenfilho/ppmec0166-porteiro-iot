#!/usr/bin/env python3
"""Avaliação do reconhecimento facial e da capacidade da base (marco 6) com o LFW, contra o porteiro na LAN.

Protocolo (identificação em conjunto aberto, o cenário real do porteiro):
  - Galeria: identidades do LFW com >= 2 fotos. Cadastra-se a 1ª foto de cada uma, em ordem aleatória fixa,
    crescendo a base até --max-cadastros ou até o porteiro recusar (flash cheia ou reserva de PSRAM atingida).
    Esgotadas as 1.680 identidades com >= 2 fotos, a base é completada com identidades de foto única (que não
    servem de sonda genuína nem coincidem com as impostoras), só para medir capacidade e escala da busca.
  - Sondas genuínas: 2ª foto de identidades já cadastradas (amostra de até --sondas por ponto de medição).
  - Sondas impostoras: fotos de identidades com 1 única foto no LFW (nunca cadastradas), conjunto fixo.
  - Em cada ponto de medição (N cadastros), todas as sondas vão para POST /api/consulta. O porteiro devolve o
    id do mais próximo e a similaridade mesmo abaixo do limiar, então a varredura de limiar é feita aqui:
      DIR(t)  = fração de genuínas com top-1 correto e similaridade >= t   (taxa de identificação)
      FPIR(t) = fração de impostoras com similaridade >= t                (falso aceite)
    e também rank-1 em conjunto fechado e latência do reconhecimento x N.

APAGA a base de rostos do porteiro no início e no fim: exige --limpar-base.

Uso: .venv/bin/python tools/avaliacao/avaliar_reconhecimento.py http://IP --token TOKEN --limpar-base
"""

import argparse
import json
import random
import sys
import time

from comum import DADOS, Porteiro, mediana, p95, preparar_jpeg, salvar_json

PONTOS = [10, 25, 50, 100, 200, 300, 400, 500, 600, 800, 1000, 1200, 1400, 1600, 1800, 2000, 2500]
LIMIARES = [round(0.05 * i, 2) for i in range(0, 20)]


def indice_lfw():
    pessoas = {}
    for d in sorted((DADOS / "lfw").iterdir()):
        if d.is_dir():
            fotos = sorted(d.glob("*.jpg"))
            if fotos:
                pessoas[d.name] = fotos
    return pessoas


def rosto_central(j, w, h):
    """O LFW centraliza o rosto da identidade; outros rostos (fundo) são ignorados."""
    if not j or not j.get("rostos"):
        return None
    cx, cy = w / 2, h / 2
    return min(j["rostos"], key=lambda f: ((f["box"][0] + f["box"][2]) / 2 - cx) ** 2 +
                                          ((f["box"][1] + f["box"][3]) / 2 - cy) ** 2)


def medir(s3, sondas_gen, sondas_imp, id2nome):
    linhas = []
    for tipo, sondas in (("genuina", sondas_gen), ("impostora", sondas_imp)):
        for nome, foto in sondas:
            jpeg, _, (w, h) = preparar_jpeg(foto)
            st, j, ms = s3.consultar(jpeg)
            f = rosto_central(j, w, h) if st == 200 else None
            linhas.append({
                "tipo": tipo, "verdade": nome, "foto": foto.name,
                "detectou": f is not None,
                "top1": id2nome.get(f["id"]) if f else None,
                "sim": f["similaridade"] if f else None,
                "t_reconhecer": j["tempos_ms"]["reconhecer"] if st == 200 else None,
                "n_rostos": j["num_rostos"] if st == 200 else None,
                "t_req": ms,
            })
    return linhas


def metricas(linhas):
    gen = [l for l in linhas if l["tipo"] == "genuina"]
    imp = [l for l in linhas if l["tipo"] == "impostora"]
    det_gen = [l for l in gen if l["detectou"]]
    det_imp = [l for l in imp if l["detectou"]]
    curva = []
    for t in LIMIARES:
        dir_ = sum(1 for l in gen if l["detectou"] and l["top1"] == l["verdade"] and l["sim"] >= t) / len(gen)
        fpir = sum(1 for l in imp if l["detectou"] and l["sim"] >= t) / len(imp)
        curva.append({"limiar": t, "DIR": dir_, "FPIR": fpir})

    def melhor_dir_com_fpir(maximo):
        ok = [c for c in curva if c["FPIR"] <= maximo]
        return max(ok, key=lambda c: c["DIR"]) if ok else None

    t_rec = [l["t_reconhecer"] / max(1, l["n_rostos"]) for l in linhas if l["t_reconhecer"] and l["n_rostos"]]
    return {
        "sondas_genuinas": len(gen), "sondas_impostoras": len(imp),
        "taxa_deteccao_rosto": (len(det_gen) + len(det_imp)) / len(linhas),
        "rank1_conjunto_fechado": sum(1 for l in det_gen if l["top1"] == l["verdade"]) / len(gen),
        "no_limiar_0_50": next(c for c in curva if c["limiar"] == 0.5),
        "melhor_com_FPIR_le_1pct": melhor_dir_com_fpir(0.01),
        "melhor_com_FPIR_le_5pct": melhor_dir_com_fpir(0.05),
        "curva": curva,
        "reconhecer_por_rosto_ms": {"mediana": mediana(t_rec), "p95": p95(t_rec)},
        "requisicao_ms": {"mediana": mediana([l["t_req"] for l in linhas]), "p95": p95([l["t_req"] for l in linhas])},
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("--token", required=True)
    ap.add_argument("--limpar-base", action="store_true", help="obrigatório: o teste apaga a base de rostos")
    ap.add_argument("--max-cadastros", type=int, default=1000)
    ap.add_argument("--sondas", type=int, default=100, help="sondas genuínas e impostoras por ponto")
    ap.add_argument("--semente", type=int, default=2026)
    ap.add_argument("--sufixo", default="", help="sufixo dos arquivos de resultado (ex: _4mb)")
    a = ap.parse_args()
    if not a.limpar_base:
        sys.exit("Este teste APAGA a base de rostos do porteiro. Rode de novo com --limpar-base para confirmar.")

    s3 = Porteiro(a.base, a.token)
    rnd = random.Random(a.semente)
    pessoas = indice_lfw()
    galeria = [n for n, f in pessoas.items() if len(f) >= 2]
    unicas = [n for n, f in pessoas.items() if len(f) == 1]
    rnd.shuffle(galeria)
    impostoras = [(n, pessoas[n][0]) for n in rnd.sample(unicas, a.sondas)]
    nomes_imp = {n for n, _ in impostoras}
    complemento = [n for n in unicas if n not in nomes_imp]
    rnd.shuffle(complemento)
    com_sonda = set(galeria)
    print(f"LFW: {len(pessoas)} identidades, {len(galeria)} com >= 2 fotos, {len(unicas)} com 1 foto")

    assert s3.excluir_todos() == 204, "falha ao limpar a base"
    id2nome, cadastrados, recusas, pontos = {}, [], [], []
    limite_flash, limite_memoria = None, None
    t_ini = time.time()
    for nome in galeria + complemento:
        if len(cadastrados) >= a.max_cadastros:
            break
        jpeg, _, _ = preparar_jpeg(pessoas[nome][0])
        st, j, ms = s3.cadastrar(jpeg, nome)
        if st == 201:
            id2nome[j["id"]] = nome
            cadastrados.append(nome)
        elif j and "gravar" in j.get("erro", ""):
            limite_flash = len(cadastrados)
            print(f"  flash cheia após {limite_flash} cadastros: {j}")
            break
        elif st == 507:
            limite_memoria = len(cadastrados)
            print(f"  reserva de PSRAM atingida após {limite_memoria} cadastros: {j}")
            break
        else:
            recusas.append({"nome": nome, "status": st, "erro": (j or {}).get("erro")})
            continue
        n = len(cadastrados)
        if n in PONTOS:
            st_status = s3.status()
            elegiveis = [x for x in cadastrados if x in com_sonda]
            gen = [(x, pessoas[x][1]) for x in rnd.sample(elegiveis, min(a.sondas, len(elegiveis)))]
            linhas = medir(s3, gen, impostoras, id2nome)
            m = metricas(linhas)
            m.update({"N": n, "memoria_kb": st_status["memoria_kb"], "tempo_decorrido_s": round(time.time() - t_ini)})
            pontos.append({"resumo": m, "linhas": linhas})
            c = m["no_limiar_0_50"]
            print(f"  N={n:4d}: rank1={m['rank1_conjunto_fechado']:.3f} DIR@0.5={c['DIR']:.3f} "
                  f"FPIR@0.5={c['FPIR']:.3f} reconhecer={m['reconhecer_por_rosto_ms']['mediana']:.0f} ms "
                  f"PSRAM livre={st_status['memoria_kb']['psram_livre']} KB ({time.time() - t_ini:.0f} s)")

    resumo = {
        "protocolo": "LFW, identificação em conjunto aberto; 1 foto por identidade na galeria",
        "cadastros_feitos": len(cadastrados),
        "limite_flash_atingido_em": limite_flash,
        "limite_memoria_atingido_em": limite_memoria,
        "recusas_cadastro": len(recusas),
        "recusas_por_motivo": {m: sum(1 for r in recusas if r["erro"] == m) for m in {r["erro"] for r in recusas}},
        "pontos": [p["resumo"] for p in pontos],
    }
    salvar_json(f"reconhecimento_bruto{a.sufixo}.json", {"pontos": pontos, "recusas": recusas})
    p = salvar_json(f"reconhecimento_resumo{a.sufixo}.json", resumo)
    s3.excluir_todos()
    print(json.dumps({k: v for k, v in resumo.items() if k != "pontos"}, ensure_ascii=False, indent=1))
    print("resumo em", p, "— base do porteiro limpa ao final")


if __name__ == "__main__":
    main()
