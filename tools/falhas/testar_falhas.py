"""Matriz de falhas do porteiro IoT, medida nas placas e no servidor reais (docs/falhas.md).

Roda no Mac, com o S3 e o nó da porta na USB e o servidor (.111) acessível por SSH; o C3 da barreira fica na USB
do servidor. Cada cenário: provoca a falha, observa o S3 (/api/status), a central (banco) e, quando preciso, o log da
porta; desfaz a falha e mede a recuperação. Resultado em docs/resultados/falhas/falhas_<data>.json.

  SUDO_PASSWORD=... python testar_falhas.py [cenario ...]   (sem argumentos: todos)
"""
import json
import os
import re
import subprocess
import sys
import threading
import time
from datetime import datetime

import serial

SERVIDOR = os.environ.get("PORTEIRO_SERVIDOR", "usuario@servidor")  # destino SSH/SCP do servidor de testes
PORTA_USB = "/dev/cu.usbserial-0001"
S3_USB = "/dev/cu.usbmodem21101"
ESPTOOL = [sys.executable, "-m", "esptool"]
BRASILAPI = "https://brasilapi.com.br/api/feriados/v1/{ano}"
AQUI = os.path.dirname(os.path.abspath(__file__))
SAIDA = os.path.join(AQUI, "../../docs/resultados/falhas")

T0 = time.time()
registro = []


def log(cen, msg, **dados):
    t = round(time.time() - T0, 1)
    registro.append({"t": t, "cenario": cen, "msg": msg, **dados})
    extra = " ".join(f"{k}={v}" for k, v in dados.items())
    print(f"{t:7.1f}s [{cen}] {msg} {extra}", flush=True)


def srv(*args, entrada=None):
    r = subprocess.run(["ssh", "-o", "BatchMode=yes", SERVIDOR, "python3", "/tmp/falhas_srv.py", *args],
                       input=entrada, capture_output=True, text=True, timeout=60)
    try:
        return json.loads(r.stdout.strip().splitlines()[-1])
    except Exception:
        return {"erro": (r.stdout + r.stderr)[-300:]}


def s3():
    return srv("status")


def resumo(st):
    if "erro" in st:
        return {"s3": "sem resposta"}
    l = st["lora"]
    return {"modo": st["modo"], "politica": st["politica"]["origem"], "feriados_ok": st["feriados"]["ok"],
            "consulta_ok": st["feriados"]["ultima_consulta_ok"], "porta_online": l["porta"]["online"],
            "porta_modo": l["porta"]["modo_aplicado"], "barreira": l["barreira"]["estado"],
            "barreira_rx": l["barreira"]["recebidos"], "lora_rx": l["recebidos"], "uptime_s": st["uptime_s"]}


def esperar(cen, descricao, cond, limite_s, passo=2.0):
    """Repete cond() até ser verdadeira; devolve o tempo em s (ou None se estourar)."""
    t = time.time()
    while time.time() - t < limite_s:
        v = cond()
        if v:
            dt = round(time.time() - t, 1)
            log(cen, f"{descricao}: em {dt} s", valor=v if not isinstance(v, bool) else None)
            return dt
        time.sleep(passo)
    log(cen, f"{descricao}: NAO aconteceu em {limite_s} s")
    return None


class LogPorta:
    """Lê o log do nó da porta em segundo plano (abrir a serial reinicia o DevKit uma vez)."""

    def __init__(self):
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = PORTA_USB, 115200, 0.1
        self.s.dtr = False
        self.s.rts = False
        self.s.open()
        self.linhas, self.fim = [], False
        threading.Thread(target=self._ler, daemon=True).start()

    def _ler(self):
        buf = ""
        while not self.fim:
            buf += self.s.read(4096).decode("utf-8", "replace")
            while "\n" in buf:
                l, buf = buf.split("\n", 1)
                self.linhas.append((time.time(), l.strip()))

    def achar(self, padrao, desde):
        return next((l for t, l in self.linhas if t >= desde and re.search(padrao, l)), None)

    def segurar_reset(self, sim):
        self.s.rts = sim  # RTS -> EN no DevKit: placa parada enquanto for True

    def fechar(self):
        self.fim = True
        time.sleep(0.2)
        self.s.close()


def esptool_s3(*args):
    r = subprocess.run(ESPTOOL + ["--chip", "esp32s3", "-p", S3_USB, *args, "chip_id"], capture_output=True, text=True)
    return r.returncode == 0


# ---------------------------------------------------------------- cenários
def broker():
    cen = "broker"
    antes = resumo(s3())
    log(cen, "antes", **antes)
    log(cen, "parando o broker (porteiro-mosquitto)", **srv("docker", "stop", "porteiro-mosquitto"))
    time.sleep(45)
    st = resumo(s3())
    log(cen, "45 s sem broker: o S3 segue com a política da flash, LoRa e barreira", **st)
    nos = srv("nos")
    log(cen, "central sem broker", nos=nos)
    rx = st.get("barreira_rx", 0)
    t = time.time()
    log(cen, "subindo o broker", **srv("docker", "start", "porteiro-mosquitto"))
    esperar(cen, "S3 de volta na central (status visto há < 10 s)",
            lambda: srv("nos").get("porteiro-s3", {}).get("visto_ha_s", 999) < 10, 90)
    esperar(cen, "leitura da barreira gravada de novo na central", lambda: srv("leituras", str(time.time() - t + 1)) or None, 60)
    log(cen, "depois", **resumo(s3()), barreira_rx_durante=rx - antes.get("barreira_rx", 0))


def central():
    cen = "central"
    log(cen, "antes", **resumo(s3()))
    log(cen, "parando a central (porteiro-central)", **srv("docker", "stop", "porteiro-central"))
    t_parou = time.time()
    time.sleep(40)
    log(cen, "40 s sem central: o S3 e a porta seguem", **resumo(s3()))
    log(cen, "subindo a central", **srv("docker", "start", "porteiro-central"))
    t = time.time()
    esperar(cen, "central gravando leituras de novo", lambda: srv("leituras", str(time.time() - t + 1)) or None, 90)
    perdidas = srv("leituras", str(time.time() - t_parou))
    log(cen, "leituras gravadas desde a parada (as do período parado não ficam no broker: tópico não retido)",
        n=len(perdidas) if isinstance(perdidas, list) else perdidas)


def api_fora():
    cen = "api_fora"
    log(cen, "antes", **resumo(s3()))
    log(cen, "URL de feriados trocada por uma inexistente", **srv("url", "https://brasilapi.com.br/api/feriados/v1/inexistente/{ano}"))
    esperar(cen, "S3 registra a consulta com falha", lambda: resumo(s3()).get("consulta_ok") is False, 90)
    st = resumo(s3())
    log(cen, "com a API fora: lista em cache na NVS continua valendo", **st)
    log(cen, "URL restaurada (BrasilAPI)", **srv("url", BRASILAPI))
    esperar(cen, "S3 consulta a BrasilAPI de novo com sucesso", lambda: resumo(s3()).get("consulta_ok") is True, 90)


def api_alterada():
    cen = "api_alterada"
    log(cen, "antes", **resumo(s3()))
    ctx = srv("url")
    simulada = ctx.get("simulada_url")
    log(cen, "hoje marcado como feriado na API simulada", **srv("simulada_hoje", "on"))
    t = time.time()
    log(cen, "S3 apontado para a API simulada da central", **srv("url", simulada))
    esperar(cen, "S3 muda o modo da sala para 0 (fechada, feriado)", lambda: resumo(s3()).get("modo") == 0, 90)
    esperar(cen, "porta aplica o modo 0 (LoRa)", lambda: resumo(s3()).get("porta_modo") == 0, 120)
    log(cen, "tempo total da troca da URL até a porta", s=round(time.time() - t, 1))
    log(cen, "URL de volta para a BrasilAPI e feriado de teste removido", **srv("url", BRASILAPI), **srv("simulada_hoje", "off"))
    esperar(cen, "modo volta a 1", lambda: resumo(s3()).get("modo") == 1, 90)
    esperar(cen, "porta volta ao modo 1", lambda: resumo(s3()).get("porta_modo") == 1, 120)


def barreira():
    cen = "barreira"
    log(cen, "antes", **resumo(s3()))
    pw = os.environ["SUDO_PASSWORD"] + "\n"
    log(cen, "C3 da barreira parado (modo de gravação)", **srv("c3", "desligar", entrada=pw))
    t = time.time()
    rx0 = resumo(s3()).get("barreira_rx")
    time.sleep(100)
    log(cen, "100 s sem a barreira: o S3 não recebe mais", barreira_rx_novos=resumo(s3()).get("barreira_rx", 0) - rx0)
    log(cen, "C3 reiniciado", **srv("c3", "ligar", entrada=pw))
    esperar(cen, "barreira de volta no S3", lambda: resumo(s3()).get("barreira_rx", 0) > rx0, 60)
    log(cen, "tempo total fora", s=round(time.time() - t, 1))


def porta():
    cen = "porta"
    lp = LogPorta()
    time.sleep(8)
    log(cen, "antes", **resumo(s3()))
    lp.segurar_reset(True)
    t = time.time()
    log(cen, "nó da porta parado (EN em nível baixo pela USB)")
    esperar(cen, "S3 marca a porta offline", lambda: resumo(s3()).get("porta_online") is False, 150, passo=5)
    lp.segurar_reset(False)
    log(cen, "nó da porta solto", fora_s=round(time.time() - t, 1))
    esperar(cen, "porta online de novo no S3", lambda: resumo(s3()).get("porta_online") is True, 90)
    lp.fechar()


def porteiro():
    cen = "porteiro"
    lp = LogPorta()
    time.sleep(8)
    log(cen, "antes", **resumo(s3()))
    t = time.time()
    log(cen, "S3 parado (modo de gravação)", ok=esptool_s3("--after", "no_reset"))
    linha = None
    while time.time() - t < 150 and not linha:
        time.sleep(2)
        linha = lp.achar(r"modo seguro", t)
    log(cen, "porta entra em modo seguro sem o porteiro" if linha else "porta NAO entrou em modo seguro",
        s=round(time.time() - t, 1), linha=linha)
    log(cen, "S3 reiniciado", ok=esptool_s3())
    t2 = time.time()
    esperar(cen, "S3 responde na rede", lambda: "erro" not in s3(), 60)
    esperar(cen, "S3 com relógio, política e modo 1", lambda: resumo(s3()).get("modo") == 1, 60)
    fim = None
    while time.time() - t2 < 120 and not fim:
        time.sleep(2)
        fim = lp.achar(r"fim do modo seguro", t2)
    log(cen, "porta sai do modo seguro" if fim else "porta NAO saiu do modo seguro", s=round(time.time() - t2, 1))
    lp.fechar()


CENARIOS = {"api_fora": api_fora, "api_alterada": api_alterada, "broker": broker, "central": central,
            "barreira": barreira, "porta": porta, "porteiro": porteiro}

if __name__ == "__main__":
    escolhidos = sys.argv[1:] or list(CENARIOS)
    subprocess.run(["scp", "-q", os.path.join(AQUI, "falhas_srv.py"), f"{SERVIDOR}:/tmp/falhas_srv.py"], check=True)
    try:
        for c in escolhidos:
            CENARIOS[c]()
            time.sleep(10)
    finally:
        os.makedirs(SAIDA, exist_ok=True)
        arq = os.path.join(SAIDA, f"falhas_{datetime.now():%Y%m%d_%H%M}.json")
        json.dump(registro, open(arq, "w"), ensure_ascii=False, indent=1)
        print("resultado em", arq)
