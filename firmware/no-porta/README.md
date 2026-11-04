# Nó da porta (etapa 4)

ESP32 DevKit V1 (WROOM-32) com o shield **LilyGO T-Higrow LoRa** (SX1276, 915 MHz) encaixado e o atuador do kit KY. Recebe do porteiro (ESP32-S3) o comando **ABRIR** pelo rádio, aciona a porta por 3 s e confirma com um **ACK**. A cada ~30 s, e quando a porta fecha, manda um **STATUS**, que o S3 publica no servidor em `porteiro/porta/status`.

É também o **nó de borda**: mede a distância de quem chega com um sensor ultrassônico HC-SR04 e toma decisões locais (seção [Borda](#borda-hc-sr04-e-decisões-locais-nov2026)).

**Limitação da montagem:** o servo SG90 simula a fechadura, e o relé KY-019 clica mas está sem carga (nenhuma fechadura elétrica ligada aos contatos).

## Enlace

Definido em [componentes/porteiro_lora/enlace.h](../componentes/porteiro_lora/enlace.h), o mesmo código nas duas placas:

- **AES-128-GCM** com chave pré-compartilhada (`LORA_CHAVE`): o quadro é cifrado e autenticado, e um quadro forjado ou de outra rede é descartado.
- **Contador por origem** contra repetição. O nó só aciona com um contador maior que o do último ABRIR aceito, que fica gravado na NVS antes de acionar. Um comando capturado e retransmitido depois é recusado, mesmo depois de um reinício.
- **ACK com até 3 envios.** Se o ACK se perder, o S3 retransmite o mesmo quadro e o nó só reconfirma, sem acionar de novo.
- **Recência (eco, nov/2026).** O ABRIR leva o último contador do nó que o S3 recebeu, e o nó só aciona se ele estiver entre os seus 4 quadros mais recentes. Um ABRIR gravado com o rádio do nó bloqueado e entregue depois é recusado (`ECO_ANTIGO`), e o S3 remonta com o eco novo. Detalhes e testes em [docs/seguranca.md](../../docs/seguranca.md).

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

| Leitor RFID RC522 (SDA / SCK / MOSI / MISO / RST) | 5 / 18 / 23 / 19 / 27 | No **SPI3**, separado do rádio (SPI2). O **3.3V** vai na linha de 3,3 V da protoboard, puxada do 3V3 do DevKit ou do shield (**nunca 5 V**), e o IRQ fica solto. SPI a **1 MHz**: a 4 MHz, com jumpers, a leitura falhava |
| HC-SR04 TRIG / ECHO | 21 / 22 | **VCC no VIN (5 V)**, GND no GND. O TRIG vai direto. O **ECHO é de 5 V**: passa por um divisor (ver abaixo) antes do GPIO 22. Pinos livres e fora dos de strapping (0, 2, 5, 12, 15); o GPIO 22 tem pull-down interno, então o sensor desligado lê 0, e não ruído |

**Divisor de tensão do ECHO** (o GPIO do ESP32 é de 3,3 V e não tolera 5 V):

```
ECHO (5 V) ──[ 1 kΩ ]──┬── GPIO 22
                       │
                    [ 2 kΩ ]
                       │
                      GND
```

5 V × 2 / (1 + 2) = 3,3 V. Sem resistor de 2 kΩ, servem dois de 1 kΩ em série.

**Leitor RFID (31/out/2026).** O módulo é um clone do MFRC522 (VersionReg `0x12`), com o ganho de recepção no máximo (48 dB). Ele lê UIDs de 4, 7 e 10 bytes pela seleção em cascata. Foram testados a tag do kit (`19C0FDA3`, 4 bytes) e um cartão de 7 bytes (`5A16CC72184189`): 37 leituras em 452 consultas, sem erro. A cada tag lida, o nó dá um bip de 60 ms, acende o LED azul por 300 ms e envia o UID ao porteiro num quadro `RFID` autenticado. A mesma tag só é reenviada depois de 2 s.

Se o leitor não responder no boot, o log mostra o nível de cada pino e testa todas as trocas de fios. Foi assim que dois problemas apareceram:
- **leitura `0x00` com os pinos soltos:** o RC522 estava sem alimentação (LED vermelho apagado);
- **pino RST solto:** o chip fica desligado mesmo com o LED aceso.

**Acesso por RFID (E4.4, 31/out/2026):**
1. O nó lê a tag e envia o UID pelo rádio.
2. O S3 publica `porteiro/rfid/leitura`.
3. A central consulta as tags cadastradas e responde em `porteiro/rfid/decisao`.
4. **Liberada:** chega `porteiro/porta/comando` com `ABRIR`, e o S3 repassa ao nó. **Negada:** o S3 manda `NEGAR`, e o nó acende o LED vermelho e dá dois bipes.
5. **Sem decisão em 2,5 s** (central ou broker fora): o S3 decide pela lista do retido `porteiro/rfid/autorizadas`, guardada em `rfid.lst` na flash.

Medido com as placas a cerca de 1 m:

| Situação | Resultado | Tempo da leitura à resposta |
|---|---|---|
| Central decidindo, tag cadastrada (`19C0FDA3`) | liberada | cerca de 0,75 s |
| Central decidindo, cartão sem dono (`5A16CC72184189`) | negada | cerca de 0,6 s |
| Central parada | 7 de 7 decididas pelo S3 com a lista local | cerca de 2,7 s |

Os acessos decididos pela central aparecem nos eventos e no dashboard. Os decididos localmente ainda não são registrados.

**Alimentação dos módulos:** pelo barramento da protoboard, com o VIN do DevKit na linha + (5 V) e o GND na linha −. O relé, o servo e o buzzer usam a linha +, e o LED RGB só usa o GND. Um capacitor de 100–470 µF entre as linhas segura os picos do servo.

## Borda: HC-SR04 e decisões locais (nov/2026)

**Medição.** Um disparo a cada 200 ms (pulso de 10 µs no TRIG). As bordas do ECHO são marcadas por interrupção com o `esp_timer`, e o resultado é lido no disparo seguinte, sem travar o laço do rádio. Distância = largura do eco / 58 µs por cm, com a **mediana dos 5 disparos mais recentes**. Eco maior que 30 ms = nada ao alcance (400 cm). Se a maioria dos 5 disparos fica sem eco, a distância vai como `0xFFFF` (sem leitura), e as decisões que dependem do sensor ficam desligadas. O resto continua igual.

**Decisões locais** (tabela em [docs/sala-de-aula.md](../../docs/sala-de-aula.md)):

| Situação | O que o nó faz |
|---|---|
| Presença: distância < 80 cm (`PORTA_PRESENCA_CM`) por 2 leituras seguidas | conta uma **aproximação** (borda de subida) |
| Aproximação com a sala em **aula** (modo 1) | LED azul piscando rápido: "aproxime o rosto ou a tag" |
| Aproximação com a sala **fechada** (modo 0) | LED vermelho aceso e um bip curto: "sala fechada" |
| Aproximação **sem política** (modo 2, ou sem `ENLACE_MODO` há 3 min) | LED vermelho piscando lento |
| Porta aberta e passagem (presença que some depois de aparecer) | **tranca 1 s depois** (`PORTA_PASSAGEM_TRANCA_MS`), sem esperar os 3 s, e conta uma **passagem** |
| Presença por mais de 30 s sem ABRIR | só registra no log e manda um SENSOR; não aciona nada |
| Nenhum quadro do porteiro por 2 min (`PORTA_SEM_PORTEIRO_S`) | **modo seguro local**: porta trancada (o servo é reforçado na posição trancada) e LED vermelho piscando lento. Um ABRIR válido continua aceito |

O verde continua indicando a porta aberta, e os sinais curtos (tag lida em azul, tag recusada em vermelho) têm prioridade sobre a indicação de modo. Até chegar o primeiro `ENLACE_MODO`, o nó aplica o modo 2 (falha segura).

**Rádio.**
- `ENLACE_MODO` (porteiro → porta, sem ACK): aceito só com contador novo, sem gravar na NVS.
- `ENLACE_SENSOR` (porta → porteiro) é enviado a cada mudança de presença, a cada 15 s com presença e, sem presença, ~0,5 s depois de cada STATUS.
- O rádio é half-duplex. Por isso o SENSOR espera o canal: 300 ms depois de qualquer quadro do porteiro, 1 s depois de um ABRIR (o porteiro retransmite se o ACK se perder) e 3 s depois de uma leitura RFID (a decisão chega em até ~2,7 s).
- São cerca de 56 ms no ar por quadro (23 B, SF7). O SENSOR também entra na janela de recência do eco. Se o porteiro perder vários SENSOR seguidos, o ABRIR seguinte volta como `ECO_ANTIGO` e é remontado uma vez.

**Testado em 04/nov/2026, sem o HC-SR04 ligado:**
- o nó sobe e registra `HC-SR04 sem eco ... decisoes por presenca desligadas` na primeira mediana;
- manda SENSOR com `sem leitura` a cada STATUS;
- o RC522 segue com as mesmas ~460 consultas por minuto de antes;
- sem o porteiro no ar, entrou em modo seguro aos 120 s.

**Falta testar, com o sensor ligado:**
- distância contra uma trena (20, 50, 80 e 150 cm);
- presença e aproximação nos três modos (o S3 precisa enviar `ENLACE_MODO`);
- passagem com a porta aberta, trancando 1 s depois;
- aviso de 30 s;
- SENSOR chegando ao S3 e ao servidor;
- ABRIR, ACK, RFID e NEGAR com o S3 do enlace v2 enviando MODO, incluindo a saída do modo seguro com um ABRIR.

## Compilar e gravar

```bash
cp main/secrets.h.example main/secrets.h   # LORA_CHAVE igual à do s3-porteiro
idf.py set-target esp32 && idf.py -p /dev/cu.usbserial-0001 flash monitor
```

Se a NVS de uma das placas for apagada (`erase_flash`), apague a da outra também. Senão o contador de quem foi apagado recomeça do zero e o outro lado recusa os quadros como repetição.
