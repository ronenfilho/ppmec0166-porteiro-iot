#include "hcsr04.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

hcsr04_estat_t hcsr04_estat;

static int s_trig = -1, s_echo = -1;
static volatile int64_t s_disparo_us, s_subida_us, s_descida_us;
static int64_t s_proximo_us;
static int s_janela[HCSR04_JANELA]; /* cm, ou -1 = sem eco */
static int s_n, s_pos;
static bool s_ja_disparou;

/* O ECHO sobe cerca de 0,5 ms depois do disparo (o sensor emite 8 ciclos a 40 kHz antes). Uma subida muito depois
   disso não é resposta ao disparo: ruído ou outro sensor. */
#define SUBIDA_MAX_US 10000

static void isr_echo(void *arg)
{
    (void)arg;
    int64_t t = esp_timer_get_time();
    if (gpio_get_level(s_echo)) {
        if (!s_subida_us && s_disparo_us && t - s_disparo_us < SUBIDA_MAX_US) {
            s_subida_us = t;
        }
    } else if (s_subida_us && !s_descida_us) {
        s_descida_us = t;
    }
}

esp_err_t hcsr04_iniciar(int trig, int echo)
{
    if (trig < 0 || echo < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    s_trig = trig;
    s_echo = echo;
    gpio_reset_pin(trig);
    gpio_set_direction(trig, GPIO_MODE_OUTPUT);
    gpio_set_level(trig, 0);
    gpio_config_t c = {
        .pin_bit_mask = 1ULL << echo,
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE, /* só existe nos GPIO < 34; nos de entrada pura, o divisor faz esse papel */
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    esp_err_t err = gpio_config(&c);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) { /* INVALID_STATE = já instalado por outro módulo */
        return err;
    }
    return gpio_isr_handler_add(echo, isr_echo, NULL);
}

/* Resultado do disparo anterior: cm, ou -1 sem eco. */
static int resultado(int64_t agora_us)
{
    if (!s_ja_disparou) {
        return -2; /* primeiro disparo ainda não feito */
    }
    if (!s_disparo_us || !s_subida_us) { /* sem disparo (ECHO preso em alto) ou sem resposta */
        hcsr04_estat.sem_eco++;
        return -1;
    }
    int64_t fim = s_descida_us ? s_descida_us : agora_us;
    int64_t largura = fim - s_subida_us;
    if (largura > HCSR04_TIMEOUT_US) {
        hcsr04_estat.fora_alcance++; /* o sensor respondeu, mas nada refletiu o som ao alcance */
        return HCSR04_MAX_CM;
    }
    int cm = (int)(largura / 58); /* ida e volta a ~343 m/s: 58 µs por cm */
    return cm > HCSR04_MAX_CM ? HCSR04_MAX_CM : (cm < 2 ? 2 : cm);
}

static void ordenar(int *v, int n)
{
    for (int i = 1; i < n; i++) {
        int x = v[i], j = i - 1;
        for (; j >= 0 && v[j] > x; j--) {
            v[j + 1] = v[j];
        }
        v[j + 1] = x;
    }
}

bool hcsr04_amostrar(int64_t agora_us, int *cm)
{
    if (s_trig < 0 || agora_us < s_proximo_us) {
        return false;
    }
    s_proximo_us = agora_us + HCSR04_PERIODO_MS * 1000LL;
    int r = resultado(agora_us);
    s_ja_disparou = true;

    /* Novo disparo. Com o ECHO ainda alto (eco anterior não terminou), este período conta como sem eco. */
    s_subida_us = 0;
    s_descida_us = 0;
    if (gpio_get_level(s_echo)) {
        s_disparo_us = 0;
    } else {
        gpio_set_level(s_trig, 1);
        esp_rom_delay_us(10);
        gpio_set_level(s_trig, 0);
        s_disparo_us = esp_timer_get_time();
        hcsr04_estat.disparos++;
    }
    if (r == -2) {
        return false;
    }

    s_janela[s_pos] = r;
    s_pos = (s_pos + 1) % HCSR04_JANELA;
    if (s_n < HCSR04_JANELA) {
        s_n++;
    }
    int validos[HCSR04_JANELA], nv = 0;
    for (int i = 0; i < s_n; i++) {
        if (s_janela[i] >= 0) {
            validos[nv++] = s_janela[i];
        }
    }
    if (nv * 2 <= s_n || s_n < 3) {
        *cm = -1; /* maioria sem eco (ou janela ainda curta): sem leitura */
        return true;
    }
    ordenar(validos, nv);
    *cm = validos[nv / 2];
    return true;
}
