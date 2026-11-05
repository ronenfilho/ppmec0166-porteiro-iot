"""Ponte MQTT do servidor central (contrato da §9 do backlog da entrega + docs/sala-de-aula.md).

Publica:
  porteiro/cadastros/<id>     retido, {id, nome, versao_modelo, emb}; emb = 512 float32 LE em base64; vazio = exclusão
  porteiro/politica           retido, política da sala (turmas, horários, pessoas, exceções, livres, tags), `versao`
                              crescente a cada mudança no banco. O S3 decide rosto E RFID com ela
  porteiro/contexto/config    retido, {"feriados_url": ".../{ano}"}: de onde o S3 consulta os feriados
  porteiro/porta/comando      "ABRIR" só pelo botão do painel; o S3 repassa por LoRa ao nó da porta
Assina:
  porteiro/eventos            {ts, metodo: face|rfid, pessoa_id, uid, similaridade, resultado, motivo, turma_id,
                              feriados_ok, num_pessoas, latencia_ms, no, nome}; nome só é guardado quando não há
                              pessoa_id (cadastro que existe apenas no nó)
  porteiro/contexto/feriados  retido, publicado pelo S3 depois de consultar a API: {ano, url, ok, consultado_em, feriados}
  porteiro/porta/sensor       barreira de laser (nó ESP32-C3), repassada pelo S3 a cada mudança e a cada 30 s:
                              {ts (ou null sem relógio), estado: livre|cortado|falha, luz_mv, contraste_mv, cortes,
                              ultimo_ms, uptime_s, rssi_dbm}.
  porteiro/+/status           {online, versao, ...} e LWT; porteiro/porta/status é o nó da porta, publicado pelo S3,
                              com `modo` e `passagens` (passagens pela porta aberta, contadas pela porta)
  porteiro/cadastros/novo     cadastro feito na página de um nó: {nome, emb, foto, id_local, consentimento, no}.
                              O servidor grava (origem "s3"), atribui o id global e republica o retido com origem_no e
                              id_local, para o nó só mapear o id em vez de cadastrar de novo
  porteiro/cadastros/+        só para limpar retidos órfãos (cadastro que não existe mais no banco)

Desde nov/2026 a central NÃO decide RFID: não assina porteiro/rfid/leitura e não publica porteiro/rfid/decisao nem
porteiro/rfid/autorizadas (o retido antigo é apagado ao conectar).
"""
import base64
import json
import logging
import ssl
import time

import paho.mqtt.client as mqtt

from .config import FERIADOS_BRASILAPI
from .fotos import reencodar
from .politica import LIMITE_BYTES, montar_politica, serializar

log = logging.getLogger("central.mqtt")
TIPOS_NO = {"porteiro-s3": "s3", "porta": "porta-lora", "gateway": "gateway", "atuador": "c3", "porta-c3": "c3"}
VERSAO_S3 = "mfn_s8_v1/esp-dl-3.3.13/s3"  # embedding calculado na própria placa
SEM_LEITURA = 0xFFFF
ESTADOS_BARREIRA = ("livre", "cortado", "falha")


def payload_cadastro(pid, nome, vetor: bytes, versao, **extra):
    return json.dumps({"id": pid, "nome": nome, "versao_modelo": versao,
                       "emb": base64.b64encode(vetor).decode()} | extra, ensure_ascii=False)


def _ts(v):
    """Epoch do nó; sem relógio (SNTP) o S3 pode mandar uptime ou 0: aí vale a hora da central."""
    try:
        v = float(v)
    except (TypeError, ValueError):
        return time.time()
    return v if v > 1.6e9 else time.time()


def _int(v):
    try:
        return None if v is None else int(v)
    except (TypeError, ValueError):
        return None


class Ponte:
    def __init__(self, cfg, banco, fotos=None):
        self.cfg, self.banco, self.fotos = cfg, banco, fotos
        self.conectado = False
        c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="servidor-central")
        c.username_pw_set(cfg.mqtt_usuario, cfg.mqtt_senha)
        if cfg.mqtt_ca:
            c.tls_set(ca_certs=cfg.mqtt_ca, tls_version=ssl.PROTOCOL_TLSv1_2)
        c.will_set("porteiro/servidor/status", json.dumps({"online": False}), qos=1, retain=True)
        c.on_connect = self._ao_conectar
        c.on_disconnect = self._ao_desconectar
        c.message_callback_add("porteiro/eventos", self._evento)
        c.message_callback_add("porteiro/contexto/feriados", self._feriados)
        c.message_callback_add("porteiro/porta/sensor", self._sensor)
        c.message_callback_add("porteiro/+/status", self._status)
        c.message_callback_add("porteiro/cadastros/novo", self._novo)
        c.message_callback_add("porteiro/cadastros/+", self._retido)
        c.reconnect_delay_set(1, 30)
        self.c = c

    def iniciar(self):
        self.c.connect_async(self.cfg.mqtt_host, self.cfg.mqtt_porta, keepalive=30)
        self.c.loop_start()

    def parar(self):
        self.c.publish("porteiro/servidor/status", json.dumps({"online": False}), qos=1, retain=True)
        self.c.loop_stop()
        self.c.disconnect()

    # --- publicação ----------------------------------------------------------------------------------------------
    def publicar_cadastro(self, pid, nome, vetor, versao, **extra):
        self.c.publish(f"porteiro/cadastros/{pid}", payload_cadastro(pid, nome, vetor, versao, **extra), qos=1,
                       retain=True)

    def remover_cadastro(self, pid):
        self.c.publish(f"porteiro/cadastros/{pid}", b"", qos=1, retain=True)

    def abrir_porta(self):
        """Abertura manual pelo painel: o S3 repassa o ABRIR por LoRa ao nó da porta."""
        self.c.publish("porteiro/porta/comando", "ABRIR", qos=1)

    def montar_politica(self, versao):
        return montar_politica(self.banco, versao, self.cfg.sala,
                               {"antes": self.cfg.tolerancia_antes, "depois": self.cfg.tolerancia_depois})

    def publicar_politica(self, nova=True):
        """nova=True (mudança no banco) incrementa a versão; ao reconectar republica a versão atual."""
        versao = self.banco.ler_contexto("politica_versao", 0)
        if nova or not versao:
            versao = self.banco.proxima_versao_politica()
        pol = self.montar_politica(versao)
        texto = serializar(pol)
        if len(texto.encode()) > LIMITE_BYTES:
            log.error("política v%d com %d bytes passa do limite do S3 (%d)", versao, len(texto.encode()), LIMITE_BYTES)
        self.c.publish("porteiro/politica", texto, qos=1, retain=True)
        self.banco.gravar_contexto("politica_publicada", {"versao": versao, "em": time.time(),
                                                          "bytes": len(texto.encode())})
        return pol

    def publicar_contexto(self):
        url = self.banco.ler_contexto("feriados_url", FERIADOS_BRASILAPI)
        self.c.publish("porteiro/contexto/config", json.dumps({"feriados_url": url}, ensure_ascii=False), qos=1,
                       retain=True)

    def republicar_tudo(self):
        """Ao conectar: o banco é a fonte da verdade; republica cadastros, política e contexto."""
        for r in self.banco.embeddings_ativos():
            self.publicar_cadastro(r["id"], r["nome"], r["vetor"], r["versao_modelo"])
        self.c.publish("porteiro/rfid/autorizadas", b"", qos=1, retain=True)  # retido do contrato antigo
        self.publicar_politica(nova=False)
        self.publicar_contexto()

    # --- callbacks -----------------------------------------------------------------------------------------------
    def _ao_conectar(self, c, _ud, _flags, rc, _props):
        if rc.is_failure:
            log.error("conexão MQTT recusada: %s", rc)
            return
        self.conectado = True
        log.info("conectado ao broker %s:%s", self.cfg.mqtt_host, self.cfg.mqtt_porta)
        c.subscribe([("porteiro/eventos", 1), ("porteiro/contexto/feriados", 1), ("porteiro/porta/sensor", 0),
                     ("porteiro/+/status", 1), ("porteiro/cadastros/+", 1)])
        c.publish("porteiro/servidor/status", json.dumps({"online": True}), qos=1, retain=True)
        self.republicar_tudo()

    def _ao_desconectar(self, _c, _ud, _flags, rc, _props):
        self.conectado = False
        log.warning("desconectado do broker: %s", rc)

    def _retido(self, _c, _ud, msg):
        if not msg.retain or not msg.payload:
            return
        try:
            pid = int(msg.topic.rsplit("/", 1)[1])
        except ValueError:
            return
        if not self.banco.pessoa(pid):
            log.info("limpando retido órfão %s", msg.topic)
            self.c.publish(msg.topic, b"", qos=1, retain=True)

    def _novo(self, _c, _ud, msg):
        """Cadastro feito na página do S3 (fluxo 2 do backlog): o banco do servidor continua sendo a fonte da verdade."""
        try:
            d = json.loads(msg.payload)
            nome, no, id_local = str(d["nome"]).strip(), d.get("no", "porteiro-s3"), int(d["id_local"])
            if not d.get("consentimento"):
                log.warning("cadastro de %s recusado: sem consentimento", no)
                return
            vetor = base64.b64decode(d["emb"])
            if len(vetor) != 512 * 4 or not nome:
                log.warning("cadastro de %s inválido", no)
                return
            jpeg = reencodar(base64.b64decode(d["foto"]))
            arquivo, sha = self.fotos.guardar(jpeg)
            pid = self.banco.criar_pessoa(nome, arquivo, sha, vetor, VERSAO_S3, origem="s3")
            log.info("cadastro do nó %s (local %d) gravado como id %d: %s", no, id_local, pid, nome)
            self.publicar_cadastro(pid, nome, vetor, VERSAO_S3, origem_no=no, id_local=id_local)
        except Exception:
            log.exception("cadastro novo inválido (%d bytes)", len(msg.payload))

    def _evento(self, _c, _ud, msg):
        """Acesso decidido pelo S3 (rosto ou tag). A central só registra; não abre a porta."""
        try:
            d = json.loads(msg.payload)
            metodo = d.get("metodo") if d.get("metodo") in ("face", "rfid") else "face"
            pid = _int(d.get("pessoa_id"))
            uid = str(d["uid"]).strip().upper() if d.get("uid") else None
            if metodo == "rfid" and pid is None and uid:
                dono = self.banco.dono_da_tag(uid)
                pid = dono["id"] if dono else None
            resultado = d.get("resultado") if d.get("resultado") in ("liberado", "negado") else \
                ("liberado" if pid is not None else "negado")
            fok = d.get("feriados_ok")
            self.banco.registrar_evento(
                metodo, resultado, ts=_ts(d.get("ts")), no_id=d.get("no", "porteiro-s3"), pessoa_id=pid,
                similaridade=d.get("similaridade"), num_pessoas=d.get("num_pessoas"), latencia_ms=d.get("latencia_ms"),
                nome_local=d.get("nome") if pid is None and metodo == "face" else None,
                motivo=str(d["motivo"])[:40] if d.get("motivo") else None, turma_id=_int(d.get("turma_id")), uid=uid,
                feriados_ok=None if fok is None else bool(fok))
        except Exception:
            log.exception("evento inválido: %r", msg.payload[:200])

    def _feriados(self, _c, _ud, msg):
        """O S3 consultou a API de feriados (requisito: o ESP32 consome o serviço web); a central guarda o cache."""
        if not msg.payload:
            return
        try:
            d = json.loads(msg.payload)
            ano, ok = int(d["ano"]), bool(d.get("ok"))
            consultado = float(d.get("consultado_em") or time.time())
            lista = [f for f in d.get("feriados") or [] if isinstance(f, dict) and len(str(f.get("date", ""))) == 10]
            if ok:
                self.banco.guardar_feriados(ano, d.get("url"), consultado, lista)
            self.banco.gravar_contexto("feriados_status", {"ano": ano, "url": d.get("url"), "ok": ok,
                                                           "consultado_em": consultado, "quantidade": len(lista),
                                                           "recebido_em": time.time()})
            log.info("feriados %d do S3: ok=%s, %d datas, %s", ano, ok, len(lista), d.get("url"))
        except Exception:
            log.exception("feriados inválidos: %r", msg.payload[:200])

    def _sensor(self, _c, _ud, msg):
        try:
            d = json.loads(msg.payload)
            dist = _int(d.get("distancia_cm"))
            if dist is not None and (dist >= SEM_LEITURA or dist < 0):
                dist = None
            pres = d.get("presenca")
            estado = d.get("estado") if d.get("estado") in ESTADOS_BARREIRA else None
            self.banco.registrar_leitura(
                _ts(d.get("ts")), dist, None if pres is None else int(bool(pres)), _int(d.get("aproximacoes")),
                _int(d.get("passagens")), _int(d.get("modo")), estado=estado, luz_mv=_int(d.get("luz_mv")),
                contraste_mv=_int(d.get("contraste_mv")), cortes=_int(d.get("cortes")),
                ultimo_ms=_int(d.get("ultimo_ms")), rssi_dbm=_int(d.get("rssi_dbm")))
        except Exception:
            log.exception("leitura do sensor inválida: %r", msg.payload[:200])

    def _status(self, _c, _ud, msg):
        no = msg.topic.split("/")[1]
        if no in ("servidor", "contexto"):
            return
        try:
            d = json.loads(msg.payload) if msg.payload else {"online": False}
        except ValueError:
            d = {"online": msg.payload.decode(errors="replace") == "online"}
        if not isinstance(d, dict):
            d = {"online": False}
        for campo in ("passagens", "modo"):  # contadores da porta: inteiros ou nulos, nunca texto
            if campo in d:
                d[campo] = _int(d[campo])
        self.banco.atualizar_no(no, TIPOS_NO.get(no, "outro"), bool(d.get("online")), d.get("versao"),
                                json.dumps(d, ensure_ascii=False))
