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
| Relé KY-019 (S) | 26 | **+** no VIN (5 V da USB; a bobina é de 5 V, não usar o 3V3) e **−** no GND. Aciona em nível alto. Ligado e testado em 30/out/2026: clica ao abrir e ao fechar. |
| LED RGB KY-016 (R / G / B) | 16 / 17 / 4 | **−** no GND. Verde durante a abertura. Ligado em 31/out/2026: pela posição dos pinos, o verde e o azul vieram trocados, então confira a cor que acende antes de fixar os fios |
| Buzzer ativo KY-012 (S) | 33 | **−** no GND e **pino do meio solto**: o módulo não tem transistor, e 5 V no meio poderiam chegar ao GPIO. Bip de 150 ms ao abrir |
| Servo SG90 (sinal) | 25 | Vermelho no 5 V, marrom no GND. Vai de 0° (trancada) a 90° (aberta) e recebe pulso só por 0,6 s a cada movimento |

Todos testados juntos em 31/out/2026, com o ABRIR vindo do S3 pelo rádio: o ACK chegou em cerca de 130 ms, e o DevKit não reiniciou ao acionar o servo e o relé, alimentado pela USB.

**Alimentação dos módulos:** pelo barramento da protoboard, com o VIN do DevKit na linha + (5 V) e o GND na linha −. O relé, o servo e o buzzer usam a linha +, e o LED RGB só usa o GND. Um capacitor de 100–470 µF entre as linhas segura os picos do servo.

## Compilar e gravar

```bash
cp main/secrets.h.example main/secrets.h   # LORA_CHAVE igual à do s3-porteiro
idf.py set-target esp32 && idf.py -p /dev/cu.usbserial-0001 flash monitor
```

Se a NVS de uma das placas for apagada (`erase_flash`), apague a da outra também. Senão o contador de quem foi apagado recomeça do zero e o outro lado recusa os quadros como repetição.
