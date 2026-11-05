# Nó da barreira (nov/2026)

ESP32-C3 SuperMini com uma **barreira de laser** no batente: o laser KY-008 de um lado, apontado para o LDR KY-018 do outro. Mede a luz no LDR, detecta quando alguém corta o feixe e manda o estado por LoRa (shield LilyGO T-Higrow ligado por fios), cifrado com o mesmo enlace das outras placas ([componentes/porteiro_lora/enlace.h](../componentes/porteiro_lora/enlace.h)), como **origem 3**.

A porta e o porteiro recebem o mesmo quadro `BARREIRA`. A porta decide localmente (tranca 1 s depois da passagem, ver [no-porta](../no-porta/README.md)). O porteiro publica em `porteiro/porta/sensor`, e a central grava, mostra no painel e no Grafana.

## Medição

- A cada 100 ms, o C3 lê a tensão no LDR com o laser **ligado** e, 20 ms depois, **desligado** (média de 8 leituras do ADC, calibrada em mV).
- **Contraste** = desligado − ligado. Ele não depende da luz ambiente, e desligar o laser a cada leitura confirma que o LDR está respondendo.
- **Estados:** contraste abaixo de `BARREIRA_LIMIAR_MV` (230 mV) em 2 leituras seguidas = **cortado**; acima em 2 leituras = **livre**; cortado por mais de `BARREIRA_FALHA_S` (10 s) = **falha** (laser desalinhado, apagado ou obstruído). Volta a livre quando o feixe volta.
- **Envio:** a cada mudança de estado, na hora e repetido uma vez 150–400 ms depois (o quadro não tem ACK, e uma colisão faria a porta perder a passagem), e a cada 30 s.

Medido na bancada em 04/nov/2026, a 30 cm (602 amostras): feixe livre com contraste de **326–495 mV**, feixe cortado com **−19 a 142 mV**. 3 de 3 passagens de mão detectadas, sem falso alarme em 60 s. Ponta a ponta com a porta: feixe cortado com a porta aberta, liberado, e a porta trancou 1 s depois (4,4 s após abrir, contra 5 s sem passagem).

**Limitação:** uma barreira só não distingue entrada de saída nem conta duas pessoas juntas.

## Pinos

| Função | GPIO do C3 | Observação |
|---|---|---|
| Laser KY-008 (S) | 0 | − no GND |
| LDR KY-018 (S) | 1 (ADC1, canal 1) | **meio (+) no 3V3**, − no GND. Mais luz = menos tensão |
| LoRa SCK / MISO / MOSI / CS / RST | 4 / 5 / 6 / 7 / 10 | 3V3 e GND do shield no C3. Pinagem por posição física no README da atividade de comunicação segura |

Tudo em 3,3 V, sem divisor. O C3 tem um só GND: use a faixa de GND da protoboard.

## Compilar e gravar

```bash
cp main/secrets.h.example main/secrets.h   # LORA_CHAVE igual à das outras placas
idf.py set-target esp32c3 && idf.py -p <porta do C3> flash monitor
```

O teste de bancada sem rádio (liga e desliga o laser e imprime a luz) fica em [../teste-barreira](../teste-barreira/).
