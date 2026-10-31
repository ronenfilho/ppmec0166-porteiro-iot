#ifndef RC522_H
#define RC522_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Driver mínimo do leitor RFID MFRC522 (RC522, 13,56 MHz) por SPI: só lê o UID das tags ISO 14443-A (MIFARE, NTAG,
   cartões de 4, 7 ou 10 bytes).
   Fica no SPI3 do ESP32, separado do rádio LoRa (SPI2). Leitura por consulta (o pino IRQ não é usado). */

/* Inicializa o barramento e o leitor. *versao = registrador VersionReg (0x91/0x92 no original; clones dão 0x88, 0xB2
   ou 0x12, como o módulo em uso). Devolve erro se o leitor não responder (0x00 ou 0xFF = fio ou alimentação). */
esp_err_t rc522_iniciar(int sck, int miso, int mosi, int cs, int rst, uint8_t *versao);

/* Procura uma tag no campo. Devolve o tamanho do UID (4, 7 ou 10 bytes; 0 = nenhuma tag) e copia em uid. Uma tag parada em frente ao
   leitor responde em consultas alternadas (a tag volta ao estado inicial entre elas): quem chama filtra repetições. */
size_t rc522_ler_uid(uint8_t uid[10]);

/* Contadores da leitura de tags (diagnóstico). */
typedef struct {
    uint32_t consultas, atqa, atqa_invalido, anticolisao_falhou, uids, erros;
    uint8_t ultimo_irq, ultimo_erro;
} rc522_estat_t;
extern rc522_estat_t rc522_estat;

/* Lê o VersionReg (para conferir se o SPI continua estável). */
uint8_t rc522_versao(void);

/* Confere se o cristal do leitor oscila (timer e CRC internos); resultado no log. */
void rc522_testar_clock(void);

/* Diagnóstico de montagem, quando o leitor não responde: nível de cada pino (pull-up e pull-down: 0 = preso ao GND ou
   chip sem alimentação, 1 = preso ao 3V3, ~ = solto) e a versão lida em cada atribuição de SCK/MISO/MOSI/CS entre os
   pinos dados (o RST fica fixo em nível alto). Escreve o relatório em rel. */
void rc522_diagnosticar(const int *pinos, int n, int rst, char *rel, size_t tam);

#endif /* RC522_H */
