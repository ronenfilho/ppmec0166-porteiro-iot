#ifndef HCSR04_H
#define HCSR04_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Sensor ultrassônico HC-SR04 (kit do carrinho), sem travar o laço do rádio.

   Cada disparo é um pulso de 10 µs no TRIG; o ECHO fica em nível alto pelo tempo de ida e volta do som. As bordas do
   ECHO são marcadas por interrupção (esp_timer, resolução de 1 µs), e o resultado é lido no disparo seguinte, 200 ms
   depois. A distância é a mediana dos 5 disparos mais recentes.

   O ECHO é de 5 V: ligar ao GPIO por um divisor de tensão (1 kΩ do ECHO ao GPIO, 2 kΩ do GPIO ao GND). */

#define HCSR04_PERIODO_MS 200  /* um disparo a cada 200 ms */
#define HCSR04_JANELA 5        /* mediana dos 5 disparos mais recentes */
#define HCSR04_TIMEOUT_US 30000 /* eco mais longo que isso = nada ao alcance (~5 m) */
#define HCSR04_MAX_CM 400      /* alcance útil do sensor; "fora de alcance" vira este valor */

/* Configura os pinos (ECHO com pull-down interno, para que um sensor desligado leia 0 e não ruído). */
esp_err_t hcsr04_iniciar(int trig, int echo);

/* Chamar a cada volta do laço principal. Quando sai uma mediana nova (a cada 200 ms), devolve true e escreve em *cm a
   distância em centímetros, ou -1 se a maioria dos 5 últimos disparos ficou sem eco (sensor ausente ou desligado). */
bool hcsr04_amostrar(int64_t agora_us, int *cm);

/* Diagnóstico: disparos feitos, disparos sem eco e ecos fora de alcance desde o boot. */
typedef struct {
    uint32_t disparos, sem_eco, fora_alcance;
} hcsr04_estat_t;
extern hcsr04_estat_t hcsr04_estat;

#endif /* HCSR04_H */
