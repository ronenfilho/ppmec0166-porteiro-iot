# Porteiro IoT — Edge AI no ESP32-S3

- **Autor:** Ronen Rodrigues Silva Filho
- **Instituição:** Universidade de Brasília (UnB) — Pós-graduação, PPMEC
- **Disciplina:** PPMEC0166 - Tópicos Avançados em Sistemas Mecatrônicos 3 (Princípios de Internet das Coisas)
- **Professor:** Jones Yudi Mori Alves da Silva

## Objetivo

Sistema IoT de dois nós em que toda a inferência de visão roda **no microcontrolador**:

1. O usuário tira uma foto com o celular numa página servida pelo próprio **ESP32-S3**. A página reduz a imagem para 640 px no navegador antes de enviar.
2. O S3 executa localmente, com [ESP-DL](https://github.com/espressif/esp-dl):
   - **contagem de pessoas** (detector de pedestres);
   - **reconhecimento facial**: detecção de rosto, embedding com MobileFaceNet e comparação por cosseno com a base cadastrada, que guarda só embeddings e nunca fotos.
3. O resultado volta para a página e é publicado via **MQTT** para um **ESP32 (WROOM)** atuador: LCD 16x2, LED RGB, buzzer e relé simulando uma fechadura.

A decisão e a base biométrica ficam no nó fixo; o celular atua apenas como câmera remota.

## Estrutura

| Pasta | Conteúdo |
|---|---|
| [firmware/s3-porteiro](firmware/s3-porteiro/) | Firmware do ESP32-S3 N16R8 (inferência, webserver, MQTT) |
| `firmware/wroom-atuador` | Firmware do nó atuador (a criar) |
| [docs/](docs/) | Arquitetura, decisões e roteiro |

## Hardware

- ESP32-S3-1 **N16R8** (16 MB flash, 8 MB PSRAM octal)
- ESP32-WROOM-32 DevKitC + LCD 16x2 I2C + módulos do kit de sensores (relé, LED RGB, buzzer)
- Celular (câmera e interface)

## Ambiente

- ESP-IDF **v5.5.1**
- ESP-DL **3.3.13** (via Component Manager, versões travadas em `dependencies.lock`)

```
tools/gerar_certificado.sh          # certificado do HTTPS (uma vez; a chave privada fica fora do git)
cd firmware/s3-porteiro
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

A página fica em `http://porteiro.local` e `https://porteiro.local` (ou `192.168.4.1` na rede própria `porteiro-iot`).
A aba **Porteiro** (vídeo ao vivo, tela verde ao reconhecer) exige o endereço **https**, porque os navegadores só liberam
a câmera ao vivo em página segura. Na primeira vez, aceite o aviso do certificado autoassinado.

## Status

Ver [docs/roteiro.md](docs/roteiro.md).
