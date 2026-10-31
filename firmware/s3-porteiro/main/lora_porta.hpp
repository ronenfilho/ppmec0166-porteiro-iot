#pragma once

// Enlace LoRa do porteiro com o nó da porta (ESP32 DevKit + shield T-Higrow com o atuador), etapa 4 do backlog.
// O S3 faz o papel de gateway: reconhece localmente e manda o comando direto pelo rádio, sem depender do servidor.
//
// Rádio SX1276 915 MHz no barramento SPI2 do S3 (pinos livres no N16R8; 26-37 são da flash e da PSRAM octal):
//   SCK 12, MOSI 11, MISO 13, NSS 10, RST 9. No shield T-Higrow: 05, 27, 19, 18 e 23 (o 27 no conector da
//   esquerda, os outros no da direita; os números impressos são os do módulo LoRa32, não os GPIOs do ESP), 3V3 e GND.
//   O pino 5V do shield fica solto (o borne 5V da placa base não tem tensão com alimentação pelo USB).
//   DIO0 não é usado: o driver consulta os registradores.
// Mesma configuração do lora-hello-word (915 MHz, SF7, BW 125 kHz, CR 4/5, sync word 0x12).

#include <string>

struct LoraEstado {
    int versao = -1;          // registrador 0x42: 0x12 = SX1276 respondendo no SPI; -1 = não inicializado
    bool ok = false;
    int enviados = 0;
    int recebidos = 0;
    std::string ultimo;       // último pacote recebido (texto)
    int rssi = 0;
    float snr = 0;
    float segundos_desde_ultimo = -1;
    std::string pinos;        // pinagem que respondeu (ou as versões lidas em cada tentativa)
    std::string continuidade; // teste de montagem dos GPIOs 9-14: nível com pull-up/pull-down e curtos entre pinos
    std::string sonda;        // rádio ausente: GPIOs livres com pull-up; quem foi a 0 (encostar GND no pino do shield)
};

void lora_start();
LoraEstado lora_estado();
