#include "rc522.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "RC522";

/* registradores */
#define REG_COMMAND 0x01
#define REG_DIV_IRQ 0x05
#define REG_COM_IRQ 0x04
#define REG_ERROR 0x06
#define REG_FIFO_DATA 0x09
#define REG_FIFO_LEVEL 0x0A
#define REG_CONTROL 0x0C
#define REG_BIT_FRAMING 0x0D
#define REG_COLL 0x0E
#define REG_CRC_H 0x21
#define REG_CRC_L 0x22
#define REG_MODE 0x11
#define REG_TX_CONTROL 0x14
#define REG_TX_ASK 0x15
#define REG_RF_CFG 0x26
#define REG_T_MODE 0x2A
#define REG_T_PRESCALER 0x2B
#define REG_T_RELOAD_H 0x2C
#define REG_T_RELOAD_L 0x2D
#define REG_VERSION 0x37

/* comandos */
#define CMD_IDLE 0x00
#define CMD_CALC_CRC 0x03
#define CMD_TRANSCEIVE 0x0C
#define CMD_SOFT_RESET 0x0F

#define PICC_REQA 0x26

static spi_device_handle_t s_spi;
rc522_estat_t rc522_estat;

static void escrever(uint8_t reg, uint8_t v)
{
    spi_transaction_t t = {.length = 16, .flags = SPI_TRANS_USE_TXDATA};
    t.tx_data[0] = (reg << 1) & 0x7E;
    t.tx_data[1] = v;
    spi_device_polling_transmit(s_spi, &t);
}

static uint8_t ler(uint8_t reg)
{
    spi_transaction_t t = {.length = 16, .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA};
    t.tx_data[0] = 0x80 | ((reg << 1) & 0x7E);
    t.tx_data[1] = 0;
    spi_device_polling_transmit(s_spi, &t);
    return t.rx_data[1];
}

static void ligar_bits(uint8_t reg, uint8_t m) { escrever(reg, ler(reg) | m); }

/* Envia bytes à tag e lê a resposta. bits_ultimo: bits válidos do último byte enviado (0 = 8). Devolve o número de
   bytes recebidos, ou -1 em timeout ou erro. */
static int transceive(const uint8_t *tx, size_t n, uint8_t bits_ultimo, uint8_t *rx, size_t max)
{
    escrever(REG_COMMAND, CMD_IDLE);
    escrever(REG_COM_IRQ, 0x7F);       /* limpa as interrupções */
    escrever(REG_FIFO_LEVEL, 0x80);    /* esvazia a FIFO */
    for (size_t i = 0; i < n; i++) {
        escrever(REG_FIFO_DATA, tx[i]);
    }
    escrever(REG_BIT_FRAMING, bits_ultimo & 0x07);
    escrever(REG_COMMAND, CMD_TRANSCEIVE);
    ligar_bits(REG_BIT_FRAMING, 0x80); /* StartSend */
    int64_t limite = esp_timer_get_time() + 40 * 1000;
    uint8_t irq;
    while (true) {
        irq = ler(REG_COM_IRQ);
        if (irq & 0x30) {              /* RxIRq ou IdleIRq: terminou */
            break;
        }
        if ((irq & 0x01) || esp_timer_get_time() > limite) { /* TimerIRq: nenhuma tag respondeu */
            rc522_estat.ultimo_irq = irq;
            return -1;
        }
    }
    escrever(REG_BIT_FRAMING, 0);
    uint8_t erro = ler(REG_ERROR);
    if (erro & 0x13) {                 /* BufferOvfl, ParityErr, ProtocolErr */
        rc522_estat.ultimo_erro = erro;
        rc522_estat.erros++;
        return -1;
    }
    int nrx = ler(REG_FIFO_LEVEL);
    if (nrx > (int)max) {
        nrx = max;
    }
    for (int i = 0; i < nrx; i++) {
        rx[i] = ler(REG_FIFO_DATA);
    }
    return nrx;
}

esp_err_t rc522_iniciar(int sck, int miso, int mosi, int cs, int rst, uint8_t *versao)
{
    if (rst >= 0) {
        gpio_reset_pin(rst);
        gpio_set_direction(rst, GPIO_MODE_OUTPUT);
        gpio_set_level(rst, 0); /* RST em baixo = desligado; subir liga o leitor */
        vTaskDelay(pdMS_TO_TICKS(2));
        gpio_set_level(rst, 1);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    spi_bus_config_t bus = {.sclk_io_num = sck, .miso_io_num = miso, .mosi_io_num = mosi,
                            .quadwp_io_num = -1, .quadhd_io_num = -1};
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_DISABLED), TAG, "SPI3");
    /* 1 MHz: com jumpers de protoboard, 4 MHz já lia 0x00 (o RC522 aceita até 10 MHz, mas não com fios longos) */
    spi_device_interface_config_t dev = {.clock_speed_hz = 1000 * 1000, .mode = 0, .spics_io_num = cs,
                                         .queue_size = 1};
    ESP_RETURN_ON_ERROR(spi_bus_add_device(SPI3_HOST, &dev, &s_spi), TAG, "dispositivo");

    escrever(REG_COMMAND, CMD_SOFT_RESET);
    vTaskDelay(pdMS_TO_TICKS(50));
    *versao = ler(REG_VERSION);
    if (*versao == 0x00 || *versao == 0xFF) {
        return ESP_ERR_NOT_FOUND;
    }
    escrever(REG_T_MODE, 0x80);      /* timer automático: limita a espera pela resposta da tag (~25 ms) */
    escrever(REG_T_PRESCALER, 0xA9);
    escrever(REG_T_RELOAD_H, 0x03);
    escrever(REG_T_RELOAD_L, 0xE8);
    escrever(REG_TX_ASK, 0x40);      /* modulação ASK 100 % */
    escrever(REG_MODE, 0x3D);        /* CRC com valor inicial 0x6363 (ISO 14443-A) */
    escrever(REG_RF_CFG, 0x70);      /* ganho máximo do receptor (48 dB): os clones têm antena mais fraca */
    ligar_bits(REG_TX_CONTROL, 0x03); /* liga a antena */
    ESP_LOGI(TAG, "conferencia: TMode 0x%02x (0x80) TPrescaler 0x%02x (0xa9) Reload 0x%02x%02x (0x03e8) TxASK 0x%02x "
                  "(0x40) Mode 0x%02x (0x3d) RFCfg 0x%02x (0x70) TxControl 0x%02x (bits 0x03)",
             ler(REG_T_MODE), ler(REG_T_PRESCALER), ler(REG_T_RELOAD_H), ler(REG_T_RELOAD_L), ler(REG_TX_ASK),
             ler(REG_MODE), ler(REG_RF_CFG), ler(REG_TX_CONTROL));
    return ESP_OK;
}

/* CRC_A da ISO 14443-A pelo coprocessador do RC522. */
static bool crc_a(const uint8_t *d, size_t n, uint8_t out[2])
{
    escrever(REG_COMMAND, CMD_IDLE);
    escrever(REG_DIV_IRQ, 0x04);
    escrever(REG_FIFO_LEVEL, 0x80);
    for (size_t i = 0; i < n; i++) {
        escrever(REG_FIFO_DATA, d[i]);
    }
    escrever(REG_COMMAND, CMD_CALC_CRC);
    int64_t limite = esp_timer_get_time() + 20 * 1000;
    while (!(ler(REG_DIV_IRQ) & 0x04)) {
        if (esp_timer_get_time() > limite) {
            return false;
        }
    }
    escrever(REG_COMMAND, CMD_IDLE);
    out[0] = ler(REG_CRC_L);
    out[1] = ler(REG_CRC_H);
    return true;
}

size_t rc522_ler_uid(uint8_t uid[10])
{
    uint8_t cmd = PICC_REQA, atqa[2];
    rc522_estat.consultas++;
    int n = transceive(&cmd, 1, 7, atqa, sizeof(atqa));
    if (n != 2) {
        if (n > 0) {
            rc522_estat.atqa_invalido++;
        }
        return 0;
    }
    rc522_estat.atqa++;
    /* Anticolisão e seleção em cascata (níveis 0x93, 0x95, 0x97): cada nível devolve 4 bytes e o BCC. Se o primeiro
       byte for 0x88 (cascade tag), o UID continua no próximo nível: 4 bytes no nível 1, 7 no nível 2, 10 no nível 3. */
    static const uint8_t niveis[3] = {0x93, 0x95, 0x97};
    size_t total = 0;
    for (int nv = 0; nv < 3; nv++) {
        escrever(REG_COLL, 0x80);
        uint8_t sel[9] = {niveis[nv], 0x20}, r[5];
        if (transceive(sel, 2, 0, r, sizeof(r)) != 5 || (r[0] ^ r[1] ^ r[2] ^ r[3]) != r[4]) {
            rc522_estat.anticolisao_falhou++;
            return 0;
        }
        sel[1] = 0x70; /* SELECT com os 4 bytes, o BCC e o CRC */
        memcpy(sel + 2, r, 5);
        uint8_t sak[3];
        if (!crc_a(sel, 7, sel + 7) || transceive(sel, 9, 0, sak, sizeof(sak)) != 3) {
            rc522_estat.anticolisao_falhou++;
            return 0;
        }
        bool continua = sak[0] & 0x04;
        if (continua) {
            memcpy(uid + total, r + 1, 3); /* r[0] = 0x88 não faz parte do UID */
            total += 3;
        } else {
            memcpy(uid + total, r, 4);
            total += 4;
            rc522_estat.uids++;
            return total;
        }
    }
    return 0;
}

static void liberar(void)
{
    if (s_spi) {
        spi_bus_remove_device(s_spi);
        s_spi = NULL;
    }
    spi_bus_free(SPI3_HOST);
}

void rc522_diagnosticar(const int *pinos, int n, int rst, char *rel, size_t tam)
{
    liberar();
    size_t k = snprintf(rel, tam, "niveis:");
    for (int i = 0; i < n; i++) {
        int p = pinos[i];
        gpio_reset_pin(p);
        gpio_set_direction(p, GPIO_MODE_INPUT);
        gpio_set_pull_mode(p, GPIO_PULLUP_ONLY);
        esp_rom_delay_us(200);
        int a = gpio_get_level(p);
        gpio_set_pull_mode(p, GPIO_PULLDOWN_ONLY);
        esp_rom_delay_us(200);
        int b = gpio_get_level(p);
        k += snprintf(rel + k, tam - k, " %d=%c", p, (a && b) ? '1' : (!a && !b) ? '0' : '~');
        gpio_reset_pin(p);
    }
    if (rst >= 0) {
        gpio_set_direction(rst, GPIO_MODE_OUTPUT);
        gpio_set_level(rst, 1);
    }
    int lidas[256] = {0};
    for (int a = 0; a < n; a++)
        for (int m = 0; m < n; m++)
            for (int o = 0; o < n; o++)
                for (int c = 0; c < n; c++) {
                    if (a == m || a == o || a == c || m == o || m == c || o == c || pinos[a] == rst ||
                        pinos[m] == rst || pinos[o] == rst || pinos[c] == rst) {
                        continue;
                    }
                    spi_bus_config_t bus = {.sclk_io_num = pinos[a], .miso_io_num = pinos[m],
                                            .mosi_io_num = pinos[o], .quadwp_io_num = -1, .quadhd_io_num = -1};
                    spi_device_interface_config_t dev = {.clock_speed_hz = 1000 * 1000, .mode = 0,
                                                         .spics_io_num = pinos[c], .queue_size = 1};
                    if (spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_DISABLED) != ESP_OK) {
                        continue;
                    }
                    if (spi_bus_add_device(SPI3_HOST, &dev, &s_spi) == ESP_OK) {
                        uint8_t v = ler(REG_VERSION);
                        lidas[v]++;
                        if (v != 0x00 && v != 0xFF && k < tam) {
                            k += snprintf(rel + k, tam - k, " | RESPONDE 0x%02x com SCK %d MISO %d MOSI %d CS %d", v,
                                          pinos[a], pinos[m], pinos[o], pinos[c]);
                        }
                    }
                    liberar();
                    for (int i = 0; i < n; i++) {
                        if (pinos[i] != rst) {
                            gpio_reset_pin(pinos[i]);
                        }
                    }
                }
    k += snprintf(rel + k, tam - k, " | leituras:");
    for (int v = 0; v < 256 && k < tam; v++) {
        if (lidas[v]) {
            k += snprintf(rel + k, tam - k, " 0x%02x x%d", v, lidas[v]);
        }
    }
}

/* Teste do oscilador (cristal de 27,12 MHz): o timer e o coprocessador de CRC só andam com ele oscilando. */
void rc522_testar_clock(void)
{
    escrever(REG_T_MODE, 0x00);                  /* timer manual */
    escrever(REG_CONTROL, 0x40);                 /* TStartNow */
    uint8_t h1 = ler(0x2E), l1 = ler(0x2F);
    vTaskDelay(pdMS_TO_TICKS(5));
    uint8_t h2 = ler(0x2E), l2 = ler(0x2F);
    escrever(REG_CONTROL, 0x80);                 /* TStopNow */
    escrever(REG_T_MODE, 0x80);                  /* volta ao automático */
    escrever(REG_COMMAND, CMD_IDLE);
    escrever(0x05, 0x04);                        /* limpa CRCIRq (DivIrqReg) */
    escrever(REG_FIFO_LEVEL, 0x80);
    escrever(REG_FIFO_DATA, 0x26);
    escrever(REG_COMMAND, 0x03);                 /* CalcCRC */
    int i = 0;
    while (i < 50 && !(ler(0x05) & 0x04)) {
        vTaskDelay(1);
        i++;
    }
    uint8_t crc_l = ler(0x22), crc_h = ler(0x21);
    escrever(REG_COMMAND, CMD_IDLE);
    ESP_LOGI(TAG, "teste do oscilador: timer %02x%02x -> %02x%02x em 5 ms (%s); CRC %s (0x%02x%02x)", h1, l1, h2, l2,
             (h1 != h2 || l1 != l2) ? "anda" : "PARADO", i < 50 ? "calculado" : "NAO TERMINOU", crc_h, crc_l);
}

uint8_t rc522_versao(void)
{
    return ler(REG_VERSION);
}
