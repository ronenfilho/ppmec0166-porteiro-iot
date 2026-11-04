"""API simulada de feriados: o mesmo formato da BrasilAPI (`GET /api/feriados/v1/{ano}` → [{date, name, type}]).

É o "cenário alterado da API": a coordenação marca, por exemplo, amanhã como feriado e troca a `feriados_url` do
porteiro para cá; o ESP32-S3 consulta e passa a tratar o dia como feriado.

Duas formas de acesso:
- `GET /api/simulada/feriados/{ano}` no próprio app (sem login; pela tailnet, como o resto do painel);
- um listener HTTP mínimo na rede local (`CENTRAL_SIMULADA_PORTA`), porque o S3 não roda Tailscale e o uvicorn só ouve
  em 127.0.0.1. Ele responde **só** esse GET, sem nada do painel e sem login. É HTTP sem TLS: aceitável para a
  demonstração (dado público, só leitura), e é a limitação documentada no README.
"""
import json
import logging
import re
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

log = logging.getLogger("central.simulada")
ROTA = re.compile(r"^/api/simulada/feriados/(\d{4})/?$")


def corpo(banco, ano):
    return [{"date": f["data"], "name": f["nome"], "type": f["tipo"]} for f in banco.feriados_simulados(ano)]


class ServidorSimulada:
    def __init__(self, banco, porta, host="0.0.0.0"):
        banco_ = banco

        class Tratador(BaseHTTPRequestHandler):
            server_version = "porteiro-simulada"

            def do_GET(self):
                m = ROTA.match(self.path.split("?", 1)[0])
                if not m:
                    self.send_error(404)
                    return
                dados = json.dumps(corpo(banco_, int(m.group(1))), ensure_ascii=False).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Content-Length", str(len(dados)))
                self.end_headers()
                self.wfile.write(dados)

            def log_message(self, fmt, *args):
                log.info("%s %s", self.address_string(), fmt % args)

        self.srv = ThreadingHTTPServer((host, porta), Tratador)
        self.porta = self.srv.server_address[1]
        self._t = threading.Thread(target=self.srv.serve_forever, daemon=True, name="simulada")

    def iniciar(self):
        self._t.start()
        log.info("API simulada de feriados na porta %d", self.porta)

    def parar(self):
        self.srv.shutdown()
        self.srv.server_close()
