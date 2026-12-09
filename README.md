

https://github.com/user-attachments/assets/6da9e2ee-3b5a-4db3-8934-0170562ceed5

# Porteiro IoT — Edge AI no ESP32-S3

- **Autor:** Ronen Rodrigues Silva Filho
- **Instituição:** Universidade de Brasília (UnB) — Pós-graduação, PPMEC
- **Disciplina:** PPMEC0166 - Tópicos Avançados em Sistemas Mecatrônicos 3 (Princípios de Internet das Coisas)
- **Professor:** Jones Yudi Mori Alves da Silva

## Vídeo

<video src="https://github.com/ronenfilho/ppmec0166-porteiro-iot/raw/main/docs/video/porteiro-iot-video.mp4" poster="docs/video/capa-video.jpg" controls width="100%"></video>

[![Assistir ao vídeo narrado (4 min 58 s)](docs/video/capa-video.jpg)](docs/video/porteiro-iot-video.mp4)

Vídeo narrado do projeto: problema, arquitetura, os quatro cenários da demonstração, segurança e limitações. Se o player acima não aparecer, clique na imagem para abrir o vídeo.

## Objetivo

Porteiro de sala de aula: restringe a entrada de alunos aos horários das turmas (professores carregam a lista do SIGAA; feriados da BrasilAPI fecham a sala, com exceções). Sistema IoT de três nós LoRa e um servidor on-premise, em que toda a inferência de visão roda **no microcontrolador**:

1. O usuário tira uma foto com o celular numa página servida pelo próprio **ESP32-S3**. A página reduz a imagem para 640 px no navegador antes de enviar.
2. O S3 executa localmente, com [ESP-DL](https://github.com/espressif/esp-dl):
   - **contagem de pessoas** (detector de pedestres);
   - **reconhecimento facial**: detecção de rosto, embedding com MobileFaceNet e comparação por cosseno com a base cadastrada, que guarda só embeddings e nunca fotos.
3. O resultado volta para a página. Se alguém foi reconhecido, o S3 manda o comando **ABRIR por LoRa** (915 MHz, AES-128-GCM com contador contra repetição e prova de recência; ver [docs/seguranca.md](docs/seguranca.md)) ao **nó da porta**, um ESP32 DevKit com o shield LoRa e o atuador (servo como trava, relé, LED RGB e buzzer), que também lê tags RFID. Um **nó da barreira** (ESP32-C3 com laser e LDR no batente) mede a passagem e avisa a porta e o S3 pelo LoRa; a porta tranca 1 s depois da passagem. O evento vai por **MQTT** ao servidor central, que guarda o cadastro, as turmas, o histórico e o dashboard.
4. A regra de acesso (horário da turma, exceções, feriados) é decidida no S3, com a política publicada pela central e os feriados que o próprio S3 consulta na BrasilAPI.

A decisão e a base biométrica ficam no nó fixo; o celular atua apenas como câmera remota.

## Estrutura

| Pasta | Conteúdo |
|---|---|
| [firmware/s3-porteiro](firmware/s3-porteiro/) | Firmware do ESP32-S3 N16R8 (inferência, webserver, MQTT, gateway LoRa) |
| [firmware/no-porta](firmware/no-porta/) | Firmware do nó da porta (ESP32 DevKit + shield LoRa, atuador, RFID, decisões de borda) |
| [firmware/no-barreira](firmware/no-barreira/) | Firmware do nó da barreira (ESP32-C3 + laser e LDR + shield LoRa) |
| [firmware/teste-barreira](firmware/teste-barreira/) | Teste de bancada da barreira, sem rádio |
| [firmware/componentes/porteiro_lora](firmware/componentes/porteiro_lora/) | Driver do SX1276 e enlace LoRa autenticado, compartilhados pelos três firmwares |
| [tools/falhas](tools/falhas/) | Testes da matriz de falhas nas placas e no servidor reais |
| [servidor/](servidor/) | Servidor central (cadastro, banco, broker MQTT, dashboard) |
| [docs/](docs/) | Arquitetura, decisões e roteiro |

## Documentação de entrega

| Documento | Conteúdo |
|---|---|
| [docs/proposta.md](docs/proposta.md) | Problema, usuários e contexto, requisitos do enunciado, componentes e justificativas, limitações |
| [docs/arquitetura.md](docs/arquitetura.md) | Diagrama de blocos, fluxos de dados, responsabilidades por nó e decisões locais |
| [docs/protocolos.md](docs/protocolos.md) | Enlace LoRa, tópicos MQTT e ACL, APIs do S3 e da central, API de feriados |
| [docs/materiais.md](docs/materiais.md) | Lista de materiais, pinagem, alimentação e configurações |
| [docs/sala-de-aula.md](docs/sala-de-aula.md) | Especificação e contratos da sala de aula (regra de acesso, política, MQTT e LoRa) |
| [docs/seguranca.md](docs/seguranca.md) | Modelo de ameaça, proteções LoRa e MQTT, testes e riscos remanescentes |
| [docs/falhas.md](docs/falhas.md) | Matriz de falhas com o comportamento esperado e o medido nas placas e no servidor |
| [docs/roteiro-demo.md](docs/roteiro-demo.md) | Roteiro da apresentação de 15 min e dos quatro cenários da demonstração |
| [docs/video/porteiro-iot-video.mp4](docs/video/porteiro-iot-video.mp4) | Vídeo narrado do projeto (4 min 58 s, 1080p): problema, arquitetura, os quatro cenários da demonstração, segurança e limitações |

## Hardware

- ESP32-S3-1 **N16R8** (16 MB flash, 8 MB PSRAM octal)
- ESP32 DevKit V1 (WROOM-32) + shield LilyGO T-Higrow LoRa (SX1276, 915 MHz) + módulos do kit de sensores (servo SG90, relé, LED RGB, buzzer, leitor RFID RC522)
- ESP32-C3 SuperMini + shield T-Higrow LoRa por fios + laser KY-008 e LDR KY-018 (barreira)
- Segundo shield T-Higrow LoRa ligado ao S3 por fios (pinagem em [firmware/s3-porteiro/main/lora_porta.hpp](firmware/s3-porteiro/main/lora_porta.hpp))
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
