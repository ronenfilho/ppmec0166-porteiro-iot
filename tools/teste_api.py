#!/usr/bin/env python3
"""Teste ponta a ponta da API do porteiro (marco 3), rodando de um computador na mesma rede do ESP32-S3.

Uso:
    python3 tools/teste_api.py http://IP_DO_S3 --token TOKEN_ADMIN

Usa só a biblioteca padrão. As fotos de teste são as mesmas embutidas no firmware (firmware/s3-porteiro/faces/).
Apaga a base no início e no fim. Sai com código 1 se alguma verificação falhar.
"""

import argparse
import json
import statistics
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

FACES = Path(__file__).resolve().parent.parent / "firmware" / "s3-porteiro" / "faces"
falhas = 0


def req(base, metodo, caminho, corpo=None, token=None):
    headers = {"Content-Type": "image/jpeg"} if corpo is not None else {}
    if token:
        headers["X-Admin-Token"] = token
    r = urllib.request.Request(base + caminho, data=corpo, method=metodo, headers=headers)
    t0 = time.perf_counter()
    try:
        with urllib.request.urlopen(r, timeout=30) as resp:
            status, txt = resp.status, resp.read()
    except urllib.error.HTTPError as e:
        status, txt = e.code, e.read()
    ms = (time.perf_counter() - t0) * 1000
    return status, (json.loads(txt) if txt else None), ms


def verifica(nome, cond, detalhe=""):
    global falhas
    print(f"  [{'ok' if cond else 'FALHOU'}] {nome}" + (f" — {detalhe}" if detalhe else ""))
    if not cond:
        falhas += 1


def foto(nome):
    return (FACES / nome).read_bytes()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base", help="ex: http://192.168.0.50")
    ap.add_argument("--token", required=True)
    ap.add_argument("--repeticoes", type=int, default=10)
    a = ap.parse_args()
    base, tok = a.base.rstrip("/"), a.token

    print("1. status e página")
    s, j, _ = req(base, "GET", "/api/status")
    verifica("GET /api/status 200", s == 200, json.dumps(j))
    with urllib.request.urlopen(base + "/", timeout=10) as resp:
        verifica("GET / serve a página", b"Porteiro IoT" in resp.read())

    print("2. segurança e validação")
    s, j, _ = req(base, "POST", "/api/cadastro?nome=X", foto("musk1.jpg"), token="errado")
    verifica("cadastro sem token correto -> 401", s == 401)
    s, j, _ = req(base, "POST", "/api/consulta", b"\xff" * (300 * 1024))
    verifica("upload > limite -> 413", s == 413)
    s, j, _ = req(base, "POST", "/api/consulta", b"nao sou um jpeg")
    verifica("corpo que não é JPEG -> 422", s == 422, str(j))

    print("3. cadastro")
    s, _, _ = req(base, "DELETE", "/api/cadastros?todos=1", token=tok)
    verifica("limpar base -> 204", s == 204)
    ids = {}
    for arq, nome in [("bill1.jpg", "Bill"), ("bill2.jpg", "Bill"), ("musk1.jpg", "Elon")]:
        s, j, ms = req(base, "POST", "/api/cadastro?nome=" + nome, foto(arq), token=tok)
        verifica(f"cadastrar {arq} como {nome} -> 201", s == 201, f"{j} em {ms:.0f} ms")
        if s == 201:
            ids[arq] = j["id"]
    s, j, _ = req(base, "POST", "/api/cadastro?nome=Rua", foto("pedestrian.jpg"), token=tok)
    verifica("cadastro de foto sem rosto frontal -> 422", s == 422, str(j))
    s, j, _ = req(base, "GET", "/api/cadastros")
    verifica("lista com 3 cadastros", s == 200 and len(j) == 3, str(j))

    print("4. consulta")
    s, j, _ = req(base, "POST", "/api/consulta", foto("musk2.jpg"))
    rosto = (j or {}).get("rostos", [{}])[0] if j and j.get("rostos") else {}
    verifica("musk2 reconhecido como Elon", s == 200 and rosto.get("nome") == "Elon",
             f"sim={rosto.get('similaridade')}, id={rosto.get('id')}")
    s, j, _ = req(base, "POST", "/api/consulta", foto("pedestrian.jpg"))
    verifica("cena de rua: 3 pessoas, 0 rostos", s == 200 and j["num_pessoas"] == 3 and j["num_rostos"] == 0,
             f"pessoas={j and j['num_pessoas']}, rostos={j and j['num_rostos']}")
    s, j, _ = req(base, "POST", "/api/consulta?limiar=0.95", foto("musk2.jpg"))
    verifica("limiar 0.95 -> musk2 não reconhecido", s == 200 and not j["rostos"][0]["reconhecido"],
             f"sim={j['rostos'][0]['similaridade']:.3f}")

    print("5. exclusão (contorno do bug de id do esp-dl)")
    s, _, _ = req(base, "DELETE", f"/api/cadastros?id={ids.get('bill1.jpg')}", token=tok)
    verifica("excluir o 1º cadastro (Bill) -> 204", s == 204)
    s, j, _ = req(base, "POST", "/api/consulta", foto("musk2.jpg"))
    rosto = j["rostos"][0] if j and j.get("rostos") else {}
    verifica("após excluir id 1, musk2 continua sendo Elon (id certo)",
             rosto.get("nome") == "Elon" and rosto.get("id") == ids.get("musk1.jpg"),
             f"id={rosto.get('id')}, nome={rosto.get('nome')}")
    s, _, _ = req(base, "DELETE", "/api/cadastros?id=999", token=tok)
    verifica("excluir id inexistente -> 404", s == 404)

    print(f"6. latência ({a.repeticoes} repetições cada)")
    for arq in ["musk2.jpg", "pedestrian.jpg"]:
        rede, esp = [], []
        for _ in range(a.repeticoes):
            s, j, ms = req(base, "POST", "/api/consulta", foto(arq))
            rede.append(ms)
            esp.append(j["tempos_ms"]["inferencia_total"])
        print(f"  {arq}: inferência no S3 mediana {statistics.median(esp):.1f} ms | "
              f"requisição completa (rede+S3) mediana {statistics.median(rede):.1f} ms, máx {max(rede):.1f} ms")
    print(f"  memória: {j['memoria_kb']}")

    req(base, "DELETE", "/api/cadastros?todos=1", token=tok)
    print(f"\n{'TUDO OK' if falhas == 0 else f'{falhas} FALHA(S)'}")
    sys.exit(1 if falhas else 0)


if __name__ == "__main__":
    main()
