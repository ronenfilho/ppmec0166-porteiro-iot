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
//
// Enlace (componentes/porteiro_lora/enlace.h): quadros AES-128-GCM com contador contra repetição. O porteiro manda
// ABRIR e espera o ACK do nó, com até LORA_TENTATIVAS envios do mesmo quadro; o nó manda STATUS periódico, que vira o
// retido porteiro/porta/status no servidor (online = STATUS recebido há menos de LORA_PORTA_OFFLINE_S).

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
    int rejeitados = 0;       // quadros recebidos que não passaram na autenticação (outra rede, ruído, forjados)
    int repetidos = 0;        // autênticos, mas com contador já visto (retransmissão ou repetição)
    int eco_antigo = 0;       // ABRIR recusados pela porta por falta de recência (eco fora da janela), depois remontados
    // nó da porta
    bool porta_online = false;
    bool porta_aberta = false;
    int porta_rssi_no = 0;    // RSSI do porteiro medido no nó
    int porta_aberturas = 0;  // acionamentos desde o boot do nó
    int porta_uptime_s = 0;
    // comandos ABRIR
    int comandos = 0, confirmados = 0, sem_resposta = 0, ignorados = 0;
    std::string ultimo_comando;  // "face: Fulano", "servidor", "teste"
    std::string ultimo_resultado; // "confirmado", "sem_resposta", "ignorado (porta acabou de abrir)"
    float ultima_latencia_ms = 0; // do envio do ABRIR ao ACK
    int ultimas_tentativas = 0;
    // RFID (leitor no nó da porta)
    int rfid_lidas = 0, rfid_negadas = 0, rfid_locais = 0;
    std::string rfid_ultimo_uid;
    std::string rfid_ultima_decisao; // "servidor: liberado", "local: negado", ...
};

enum class LoraMotivo { Face = 1, Servidor = 2, Teste = 3, RfidLocal = 4 };

void lora_start();
LoraEstado lora_estado();
// Pede a abertura da porta (não bloqueia: vai para a fila da tarefa do rádio). Ignorado se já houve um ABRIR há menos de
// LORA_INTERVALO_ABRIR_S, para a aba Porteiro (várias consultas por segundo) e o comando do servidor (que repete o
// evento de face) não acionarem a porta duas vezes.
void lora_abrir(LoraMotivo motivo, const std::string &quem = "");
// Decisão do servidor para a última tag lida (porteiro/rfid/decisao). Liberado: o ABRIR chega por porteiro/porta/comando;
// negado: o S3 manda NEGAR ao nó. Sem decisão em LORA_RFID_ESPERA_MS, o S3 decide pela lista local de tags.
void lora_rfid_decisao(const std::string &uid, bool liberado);
