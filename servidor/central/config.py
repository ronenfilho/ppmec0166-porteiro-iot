"""Configuração do servidor central, lida de variáveis de ambiente (arquivo .env fora do Git, ver README)."""
import os
from dataclasses import dataclass
from pathlib import Path

FERIADOS_BRASILAPI = "https://brasilapi.com.br/api/feriados/v1/{ano}"


def _env(nome, padrao=None):
    v = os.environ.get(nome, padrao)
    if v is None:
        raise RuntimeError(f"variável de ambiente {nome} não definida")
    return v


@dataclass(frozen=True)
class Config:
    dados: Path              # SQLite e fotos cifradas
    chave_fotos: bytes       # chave Fernet (base64) para as fotos em repouso
    admin_usuario: str       # coordenação: continua valendo, com a senha do .env
    admin_senha: str
    mqtt_host: str
    mqtt_porta: int
    mqtt_usuario: str
    mqtt_senha: str
    mqtt_ca: str | None      # CA do broker; vazio = sem TLS (só para o listener local 127.0.0.1:1883)
    limiar: float            # limiar de decisão do porteiro (cosseno), usado no registro dos eventos
    sala: str = "Sala de aula"
    tolerancia_antes: int = 15
    tolerancia_depois: int = 15
    # API simulada de feriados na rede local (o S3 não roda Tailscale): porta HTTP só com GET dos feriados simulados.
    # 0 = desligada. A URL é a que o painel oferece para o S3 (ex. http://192.168.0.81:8095/api/simulada/feriados/{ano})
    simulada_porta: int = 0
    simulada_url: str = ""

    @staticmethod
    def do_ambiente():
        return Config(
            dados=Path(_env("CENTRAL_DADOS", "dados-central")),
            chave_fotos=_env("CENTRAL_CHAVE_FOTOS").encode(),
            admin_usuario=_env("CENTRAL_ADMIN_USUARIO", "admin"),
            admin_senha=_env("CENTRAL_ADMIN_SENHA"),
            mqtt_host=_env("MQTT_HOST", "127.0.0.1"),
            mqtt_porta=int(_env("MQTT_PORTA", "1883")),
            mqtt_usuario=_env("MQTT_USUARIO", "servidor"),
            mqtt_senha=_env("MQTT_SENHA"),
            mqtt_ca=os.environ.get("MQTT_CA") or None,
            limiar=float(_env("CENTRAL_LIMIAR", "0.5")),
            sala=_env("CENTRAL_SALA", "Sala de aula"),
            tolerancia_antes=int(_env("CENTRAL_TOLERANCIA_ANTES", "15")),
            tolerancia_depois=int(_env("CENTRAL_TOLERANCIA_DEPOIS", "15")),
            simulada_porta=int(_env("CENTRAL_SIMULADA_PORTA", "0")),
            simulada_url=_env("CENTRAL_SIMULADA_URL", ""),
        )
