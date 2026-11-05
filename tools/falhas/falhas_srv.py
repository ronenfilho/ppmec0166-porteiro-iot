"""Auxiliar dos testes de falha, roda no servidor (.111). Cada subcomando imprime uma linha JSON.

  status              /api/status do S3 (pela rede local)
  nos                 nós vistos pela central (online, último contato)
  leituras SEGUNDOS   leituras da barreira na central nos últimos N segundos
  url [NOVA]          lê ou troca a feriados_url publicada pela central (cenário alterado / API fora)
  simulada_hoje on|off  marca ou desmarca hoje como feriado na API simulada
  docker stop|start NOME
  c3 desligar|ligar   põe o C3 da barreira em modo de gravação (rádio parado) ou o reinicia (precisa de sudo -S)

Credenciais da coordenação lidas do central.env, sem exibir."""
import base64
import json
import os
import sqlite3
import subprocess
import sys
import time
import urllib.request
from datetime import datetime, timedelta, timezone

BASE = os.path.expanduser("~/Workspace/porteiro-iot")
S3 = "http://192.168.0.90"
CENTRAL = "http://127.0.0.1:8090"
ESPTOOL = os.path.join(BASE, ".venv/bin/esptool")


def env():
    return dict(l.strip().split("=", 1) for l in open(os.path.join(BASE, "central.env")) if "=" in l and l[0] != "#")


def central(metodo, caminho, corpo=None):
    e = env()
    auth = base64.b64encode(f"{e.get('CENTRAL_ADMIN_USUARIO', 'admin')}:{e['CENTRAL_ADMIN_SENHA']}".encode()).decode()
    r = urllib.request.Request(CENTRAL + caminho, method=metodo, data=json.dumps(corpo).encode() if corpo else None,
                               headers={"Authorization": "Basic " + auth, "Content-Type": "application/json"})
    with urllib.request.urlopen(r, timeout=10) as resp:
        return json.loads(resp.read() or b"null")


def banco():
    # cópia de leitura dentro do contêiner não é necessária: o arquivo é montado no host
    return sqlite3.connect(f"file:{BASE}/dados-central/central.sqlite3?mode=ro", uri=True, timeout=5)


def main(a):
    cmd = a[0]
    if cmd == "status":
        try:
            with urllib.request.urlopen(S3 + "/api/status", timeout=4) as r:
                print(r.read().decode())
        except Exception as e:
            print(json.dumps({"erro": str(e)}))
    elif cmd == "nos":
        c = banco()
        print(json.dumps({r[0]: {"online": r[1], "visto_ha_s": round(time.time() - (r[2] or 0), 1)}
                          for r in c.execute("SELECT id, online, ultimo_contato FROM nos")}))
    elif cmd == "leituras":
        c = banco()
        desde = time.time() - float(a[1])
        print(json.dumps([{"ts": r[0], "estado": r[1], "contraste_mv": r[2]} for r in c.execute(
            "SELECT ts, estado, contraste_mv FROM leituras_sensor WHERE ts > ? AND estado IS NOT NULL ORDER BY ts",
            (desde,))]))
    elif cmd == "url":
        if len(a) > 1:
            print(json.dumps(central("PUT", "/api/contexto", {"feriados_url": a[1]})))
        else:
            print(json.dumps(central("GET", "/api/contexto")))
    elif cmd == "simulada_hoje":
        hoje = (datetime.now(timezone.utc) - timedelta(hours=3)).date().isoformat()
        if a[1] == "on":
            print(json.dumps(central("POST", "/api/simulada/feriados", {"data": hoje, "nome": "Feriado de teste"})))
        else:
            print(json.dumps(central("DELETE", f"/api/simulada/feriados/{hoje}")))
    elif cmd == "docker":
        r = subprocess.run(["docker", a[1], a[2]], capture_output=True, text=True)
        print(json.dumps({"ok": r.returncode == 0, "saida": (r.stdout + r.stderr).strip()[-200:]}))
    elif cmd == "c3":
        args = ["sudo", "-S", "-p", "", ESPTOOL, "--chip", "esp32c3", "-p", "/dev/ttyACM0"]
        args += ["--after", "no-reset", "chip-id"] if a[1] == "desligar" else ["chip-id"]
        r = subprocess.run(args, input=sys.stdin.read(), capture_output=True, text=True)
        print(json.dumps({"ok": r.returncode == 0, "saida": r.stdout.strip().splitlines()[-1:] if r.stdout else r.stderr[-200:]}))


if __name__ == "__main__":
    main(sys.argv[1:])
