"""Ponte MQTT do servidor central (contrato da §9 do backlog da entrega).

Publica:
  porteiro/cadastros/<id>     retido, {id, nome, versao_modelo, emb}; emb = 512 float32 LE em base64; vazio = exclusão
  porteiro/rfid/autorizadas   retido, lista de UIDs ativos (cache offline do gateway)
  porteiro/rfid/decisao       {uid, resultado, pessoa_id}
  porteiro/porta/comando      "ABRIR" quando o servidor libera um acesso (RFID); o S3 repassa por LoRa ao nó da porta.
                              O acesso por rosto não passa por aqui: o S3 abre direto pelo rádio ao reconhecer
Assina:
  porteiro/eventos            {ts, metodo:"face", pessoa_id, similaridade, resultado, num_pessoas, latencia_ms, no, nome};
                              nome só é guardado quando não há pessoa_id (cadastro que existe apenas no nó)
  porteiro/rfid/leitura       {ts, uid, no}
  porteiro/+/status           {online, versao, ...} e LWT; porteiro/porta/status é o nó da porta, publicado pelo S3
                              com o que o nó informa pelo rádio (aberta, RSSI, aberturas, último comando)
  porteiro/cadastros/novo     cadastro feito na página de um nó: {nome, emb, foto, id_local, consentimento, no}.
                              O servidor grava (origem "s3"), atribui o id global e republica o retido com origem_no e
                              id_local, para o nó só mapear o id em vez de cadastrar de novo
  porteiro/cadastros/+        só para limpar retidos órfãos (cadastro que não existe mais no banco)
"""
import base64
import json
import logging
import ssl
import time

import paho.mqtt.client as mqtt

from .fotos import reencodar

log = logging.getLogger("central.mqtt")
TIPOS_NO = {"porteiro-s3": "s3", "porta": "porta-lora", "gateway": "gateway", "atuador": "c3", "porta-c3": "c3"}
VERSAO_S3 = "mfn_s8_v1/esp-dl-3.3.13/s3"  # embedding calculado na própria placa


def payload_cadastro(pid, nome, vetor: bytes, versao, **extra):
    return json.dumps({"id": pid, "nome": nome, "versao_modelo": versao,
                       "emb": base64.b64encode(vetor).decode()} | extra, ensure_ascii=False)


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
        c.message_callback_add("porteiro/rfid/leitura", self._rfid)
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

    def publicar_autorizadas(self):
        self.c.publish("porteiro/rfid/autorizadas", json.dumps(self.banco.tags_autorizadas()), qos=1, retain=True)

    def republicar_tudo(self):
        """Ao conectar: o banco é a fonte da verdade; republica todos os cadastros e a lista de tags."""
        for r in self.banco.embeddings_ativos():
            self.publicar_cadastro(r["id"], r["nome"], r["vetor"], r["versao_modelo"])
        self.publicar_autorizadas()

    # --- callbacks -----------------------------------------------------------------------------------------------
    def _ao_conectar(self, c, _ud, _flags, rc, _props):
        if rc.is_failure:
            log.error("conexão MQTT recusada: %s", rc)
            return
        self.conectado = True
        log.info("conectado ao broker %s:%s", self.cfg.mqtt_host, self.cfg.mqtt_porta)
        c.subscribe([("porteiro/eventos", 1), ("porteiro/rfid/leitura", 1), ("porteiro/+/status", 1),
                     ("porteiro/cadastros/+", 1)])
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
        try:
            d = json.loads(msg.payload)
            resultado = d.get("resultado") or ("liberado" if d.get("pessoa_id") is not None else "negado")
            self.banco.registrar_evento("face", resultado, ts=d.get("ts"), no_id=d.get("no", "porteiro-s3"),
                                        pessoa_id=d.get("pessoa_id"), similaridade=d.get("similaridade"),
                                        num_pessoas=d.get("num_pessoas"), latencia_ms=d.get("latencia_ms"),
                                        nome_local=d.get("nome") if d.get("pessoa_id") is None else None)
        except Exception:
            log.exception("evento inválido: %r", msg.payload[:200])

    def _rfid(self, _c, _ud, msg):
        try:
            d = json.loads(msg.payload)
            uid = str(d["uid"]).upper()
            t0 = time.time()
            dono = self.banco.dono_da_tag(uid)
            resultado = "liberado" if dono else "negado"
            self.c.publish("porteiro/rfid/decisao", json.dumps(
                {"uid": uid, "resultado": resultado, "pessoa_id": dono["id"] if dono else None}), qos=1)
            if dono:
                self.c.publish("porteiro/porta/comando", "ABRIR", qos=1)
            self.banco.registrar_evento("rfid", resultado, ts=d.get("ts"), no_id=d.get("no", "gateway"),
                                        pessoa_id=dono["id"] if dono else None,
                                        latencia_ms=(time.time() - t0) * 1000)
        except Exception:
            log.exception("leitura RFID inválida: %r", msg.payload[:200])

    def _status(self, _c, _ud, msg):
        no = msg.topic.split("/")[1]
        if no == "servidor":
            return
        try:
            d = json.loads(msg.payload) if msg.payload else {"online": False}
        except ValueError:
            d = {"online": msg.payload.decode(errors="replace") == "online"}
        self.banco.atualizar_no(no, TIPOS_NO.get(no, "outro"), bool(d.get("online")), d.get("versao"),
                                json.dumps(d, ensure_ascii=False))
