#ifndef ENLACE_H
#define ENLACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Enlace LoRa entre o porteiro (S3) e o nó da porta.

   Quadro: [0xA8][tipo][origem][contador u32 LE][dados cifrados][tag de 8 B]
   - AES-128-GCM com chave pré-compartilhada (LORA_CHAVE no secrets.h das duas placas). O cabeçalho (7 B) entra como
     dado autenticado; o nonce é origem + contador, único porque cada origem só envia contadores crescentes.
   - Contador de envio guardado na NVS em blocos (uma gravação a cada ENLACE_BLOCO_CONTADOR quadros): depois de um
     reinício ele salta para o próximo bloco e nunca repete.
   - Repetição: quem recebe só aceita contador maior que o último daquela origem. O último ABRIR aceito fica na NVS,
     então um comando gravado e retransmitido depois não abre a porta nem após um reinício do nó. Do lado do porteiro,
     o último RFID aceito também fica na NVS: uma leitura de tag gravada não volta a valer depois de um reinício do S3.
   - Recência (eco): o ABRIR leva o último contador da porta que o porteiro recebeu. A porta só aciona se esse eco
     estiver entre os seus ENLACE_JANELA_ECO quadros mais recentes. Assim um ABRIR retido (por exemplo, gravado com o
     rádio da porta bloqueado) e reenviado mais tarde é recusado, mesmo com contador nunca usado. Com eco antigo, a
     porta responde ACK com ENLACE_ACK_ECO_ANTIGO e o seu contador atual; o porteiro remonta o ABRIR uma vez.

   v2 (0xA8, nov/2026): ABRIR com eco e ACK com código de resultado. Quadros da v1 (0xA7) são descartados.
   Três origens com a mesma chave: porteiro (S3), porta (DevKit) e barreira (C3, laser + LDR). O nonce inclui a origem,
   então os contadores de cada uma nunca colidem. */

#define ENLACE_ORIGEM_PORTEIRO 1
#define ENLACE_ORIGEM_PORTA 2
#define ENLACE_ORIGEM_BARREIRA 3
#define ENLACE_ORIGENS 3

typedef enum {
    ENLACE_ABRIR = 1,  /* porteiro -> porta. dados: [motivo] (enlace_motivo_t) [eco u32 LE] */
    ENLACE_ACK = 2,    /* porta -> porteiro. dados: [contador do ABRIR u32 LE][resultado] (enlace_ack_t) */
    ENLACE_STATUS = 3, /* porta -> porteiro, periódico. dados: enlace_status_t */
    ENLACE_RFID = 4,   /* porta -> porteiro. dados: UID da tag (4, 7 ou 10 B) */
    ENLACE_NEGAR = 5,  /* porteiro -> porta: tag recusada (LED vermelho e dois bipes). dados: [0] (reservado) */
    /* 6: reservado (não usar) */
    ENLACE_MODO = 7,     /* porteiro -> porta: modo da sala, sem ACK. dados: [modo] (enlace_modo_t) */
    ENLACE_BARREIRA = 8, /* barreira -> todos, sem ACK: estado do feixe. dados: enlace_barreira_t (docs/sala-de-aula.md) */
} enlace_tipo_t;

typedef enum {
    ENLACE_MODO_FECHADA = 0, /* fora do horário, feriado ou aula cancelada */
    ENLACE_MODO_AULA = 1,    /* alguma turma no horário ou em exceção de liberar */
    ENLACE_MODO_SEGURO = 2,  /* sem política ou sem relógio: falha segura */
} enlace_modo_t;

typedef enum {
    ENLACE_FEIXE_LIVRE = 0,   /* o laser chega ao LDR */
    ENLACE_FEIXE_CORTADO = 1, /* alguém na porta */
    ENLACE_FEIXE_FALHA = 2,   /* cortado por tempo demais: laser desalinhado, apagado ou obstruído */
} enlace_feixe_t;

/* Barreira de laser (KY-008) e LDR (KY-018) no batente. A luz é medida com o laser ligado e desligado: o contraste
   (desligado − ligado, em mV) independe da luz ambiente. Enviado a cada mudança de estado e a cada 30 s. */
typedef struct __attribute__((packed)) {
    uint8_t estado;        /* enlace_feixe_t */
    uint16_t luz_mv;       /* tensão no LDR com o laser ligado (mais luz = menos tensão) */
    uint16_t contraste_mv; /* tensão com o laser desligado − com ligado */
    uint16_t cortes;       /* feixe cortado desde o boot */
    uint16_t ultimo_ms;    /* duração do último corte encerrado (ms, satura em 65535) */
    uint32_t uptime_s;
} enlace_barreira_t;

typedef enum {
    ENLACE_MOTIVO_FACE = 1,
    ENLACE_MOTIVO_SERVIDOR = 2,
    ENLACE_MOTIVO_TESTE = 3,
    ENLACE_MOTIVO_RFID_LOCAL = 4, /* tag decidida no S3 pela lista guardada (servidor fora ou sem resposta) */
} enlace_motivo_t;

typedef enum {
    ENLACE_ACK_REPETIDO = 0,   /* retransmissão do ABRIR já aceito: reconfirmado sem acionar */
    ENLACE_ACK_ACIONOU = 1,
    ENLACE_ACK_ECO_ANTIGO = 2, /* recusado por falta de recência: o porteiro deve remontar com o eco novo */
} enlace_ack_t;

/* Quantos quadros recentes da porta o eco do ABRIR pode referenciar. A porta envia STATUS a cada 30 s (mais ACK e
   RFID quando há uso), então 4 quadros limitam um ABRIR retido a cerca de 1 a 2 minutos. */
#define ENLACE_JANELA_ECO 4

typedef struct __attribute__((packed)) {
    uint8_t aberta;      /* porta aberta agora (relé acionado) */
    int8_t rssi_dbm;     /* RSSI do último quadro do porteiro recebido pelo nó (0 = nenhum ainda) */
    uint16_t aberturas;  /* acionamentos desde o boot */
    uint32_t uptime_s;
    uint16_t passagens;  /* passagens pela porta aberta (feixe cortado e liberado), desde o boot */
    uint8_t modo;        /* modo que a porta está aplicando (enlace_modo_t) */
} enlace_status_t;

#define ENLACE_MAX_DADOS 32
#define ENLACE_MAX_QUADRO (7 + ENLACE_MAX_DADOS + 8)
#define ENLACE_BLOCO_CONTADOR 64

typedef struct {
    uint8_t tipo;
    uint8_t origem;
    uint32_t contador;
    uint8_t len;
    uint8_t dados[ENLACE_MAX_DADOS];
} enlace_msg_t;

/* Chave de 16 B e origem desta placa. Lê da NVS o contador de envio e os últimos contadores aceitos. */
esp_err_t enlace_iniciar(const uint8_t chave[16], uint8_t origem);

/* Converte "00112233..." (32 dígitos hexadecimais) em 16 B. */
bool enlace_chave_hex(const char *hex, uint8_t chave[16]);

/* Monta um quadro com o próximo contador. Devolve o tamanho (0 em erro) e o contador usado. */
size_t enlace_montar(uint8_t tipo, const void *dados, size_t len, uint8_t *quadro, uint32_t *contador);

/* Confere a tag e decifra. false = quadro de outra rede, corrompido ou forjado. Não verifica repetição. */
bool enlace_ler(const uint8_t *quadro, size_t len, enlace_msg_t *m);

/* Próximo contador que esta placa vai usar ao enviar (base da verificação de recência do eco). */
uint32_t enlace_proximo(void);

/* Último contador aceito da origem (0 = nenhum). */
uint32_t enlace_ultimo(uint8_t origem);

/* Registra o contador como aceito; persistir = gravar na NVS (usar no ABRIR, não no STATUS). */
void enlace_aceitar(const enlace_msg_t *m, bool persistir);

#ifdef __cplusplus
}
#endif

#endif /* ENLACE_H */
