# Nó da porta (etapa 4)

ESP32 DevKit V1 (WROOM-32) com o shield **LilyGO T-Higrow LoRa** (SX1276, 915 MHz) encaixado e o atuador do kit KY. Recebe do porteiro (ESP32-S3) o comando **ABRIR** pelo rádio, aciona a porta por 3 s e confirma com um **ACK**. A cada ~30 s, e quando a porta fecha, manda um **STATUS**, que o S3 publica no servidor em `porteiro/porta/status`.

## Enlace

Definido em [componentes/porteiro_lora/enlace.h](../componentes/porteiro_lora/enlace.h), o mesmo código nas duas placas:

- **AES-128-GCM** com chave pré-compartilhada (`LORA_CHAVE`): o quadro é cifrado e autenticado, e um quadro forjado ou de outra rede é descartado.
- **Contador por origem** contra repetição. O nó só aciona com um contador maior que o do último ABRIR aceito, que fica gravado na NVS antes de acionar. Um comando capturado e retransmitido depois é recusado, mesmo depois de um reinício.
- **ACK com até 3 envios.** Se o ACK se perder, o S3 retransmite o mesmo quadro e o nó só reconfirma, sem acionar de novo.

Medido em 30/out/2026, com as placas a cerca de 1 m de distância: o ABRIR foi confirmado em **cerca de 128 ms** no primeiro envio, com RSSI de −33 dBm e SNR de 9,5 dB. Foram testadas as três origens: o teste pela página, o comando do servidor por MQTT e um rosto reconhecido no S3.

## Pinos

| Função | GPIO do DevKit | Observação |
|---|---|---|
| LoRa SCK / MISO / MOSI / CS / RST | 14 / 13 / 12 / 15 / 32 | O shield vai encaixado. São os mesmos pinos do `lora-hello-word` |
| LED da placa | 2 | Aceso com a porta aberta |
| Relé, LED RGB, buzzer | `menuconfig` → *No da porta* | Valor −1 = não ligado (é o padrão até a montagem) |

## Compilar e gravar

```bash
cp main/secrets.h.example main/secrets.h   # LORA_CHAVE igual à do s3-porteiro
idf.py set-target esp32 && idf.py -p /dev/cu.usbserial-0001 flash monitor
```

Se a NVS de uma das placas for apagada (`erase_flash`), apague a da outra também. Senão o contador de quem foi apagado recomeça do zero e o outro lado recusa os quadros como repetição.
