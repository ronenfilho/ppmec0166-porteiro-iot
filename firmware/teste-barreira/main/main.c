/* Teste de bancada da barreira de laser: KY-008 (laser) apontado para o KY-018 (LDR).
   A cada 100 ms, mede a tensão no LDR com o laser ligado e depois desligado. A diferença mostra se o feixe chega ao
   LDR (grande = feixe ok; perto de zero = feixe cortado, desalinhado ou laser apagado) e separa o laser da luz
   ambiente. No KY-018 o LDR fica entre S e o GND: mais luz = menos tensão. */
#include <stdio.h>

#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;

static int ler_mv(void)
{
    int soma = 0;
    for (int i = 0; i < 8; i++) {
        int bruto, mv;
        adc_oneshot_read(s_adc, CONFIG_BARREIRA_LDR_CANAL, &bruto);
        adc_cali_raw_to_voltage(s_cali, bruto, &mv);
        soma += mv;
    }
    return soma / 8;
}

void app_main(void)
{
    gpio_reset_pin(CONFIG_BARREIRA_LASER);
    gpio_set_direction(CONFIG_BARREIRA_LASER, GPIO_MODE_OUTPUT);
    adc_oneshot_unit_init_cfg_t u = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&u, &s_adc));
    adc_oneshot_chan_cfg_t c = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, CONFIG_BARREIRA_LDR_CANAL, &c));
    adc_cali_curve_fitting_config_t k = {.unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12,
                                         .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_cali_create_scheme_curve_fitting(&k, &s_cali));
    printf("teste barreira: laser GPIO%d, LDR no ADC1 canal %d\n", CONFIG_BARREIRA_LASER, CONFIG_BARREIRA_LDR_CANAL);
    for (;;) {
        gpio_set_level(CONFIG_BARREIRA_LASER, 1);
        vTaskDelay(pdMS_TO_TICKS(20)); /* o LDR leva alguns ms para responder */
        int com = ler_mv();
        gpio_set_level(CONFIG_BARREIRA_LASER, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        int sem = ler_mv();
        gpio_set_level(CONFIG_BARREIRA_LASER, 1);
        printf("laser ligado %4d mV | desligado %4d mV | diferenca %5d mV\n", com, sem, sem - com);
        vTaskDelay(pdMS_TO_TICKS(60));
    }
}
