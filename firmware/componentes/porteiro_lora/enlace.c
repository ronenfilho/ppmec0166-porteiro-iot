#include "enlace.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "mbedtls/gcm.h"
#include "nvs.h"

static const char *TAG = "enlace";

#define VERSAO 0xA8 /* v2: ABRIR com eco de recência e ACK com código (ver enlace.h) */
#define CAB 7
#define TAG_LEN 8

static mbedtls_gcm_context s_gcm;
static uint8_t s_origem;
static uint32_t s_contador;  /* próximo a enviar */
static uint32_t s_reservado; /* limite já gravado na NVS */
static uint32_t s_ultimo[ENLACE_ORIGENS + 1]; /* último aceito por origem (1 a ENLACE_ORIGENS) */
static bool s_pronto;

static void nvs_gravar(const char *chave, uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open("enlace", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u32(h, chave, v);
        nvs_commit(h);
        nvs_close(h);
    }
}

static uint32_t nvs_ler(const char *chave)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open("enlace", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, chave, &v);
        nvs_close(h);
    }
    return v;
}

static void nonce(uint8_t origem, uint32_t contador, uint8_t n[12])
{
    memset(n, 0, 12);
    n[0] = origem;
    memcpy(n + 1, &contador, 4);
}

bool enlace_chave_hex(const char *hex, uint8_t chave[16])
{
    if (!hex || strlen(hex) != 32) {
        return false;
    }
    for (int i = 0; i < 16; i++) {
        unsigned v;
        char b[3] = {hex[2 * i], hex[2 * i + 1], 0};
        char *fim;
        v = strtoul(b, &fim, 16);
        if (*fim) {
            return false;
        }
        chave[i] = (uint8_t)v;
    }
    return true;
}

esp_err_t enlace_iniciar(const uint8_t chave[16], uint8_t origem)
{
    mbedtls_gcm_init(&s_gcm);
    if (mbedtls_gcm_setkey(&s_gcm, MBEDTLS_CIPHER_ID_AES, chave, 128) != 0) {
        return ESP_FAIL;
    }
    s_origem = origem;
    /* começa no limite reservado pela execução anterior: os contadores dela não se repetem */
    s_contador = nvs_ler("tx") + 1;
    s_reservado = s_contador + ENLACE_BLOCO_CONTADOR;
    nvs_gravar("tx", s_reservado);
    for (int o = 1; o <= ENLACE_ORIGENS; o++) {
        char k[4] = {'r', 'x', (char)('0' + o), 0};
        s_ultimo[o] = nvs_ler(k);
    }
    s_pronto = true;
    ESP_LOGI(TAG, "origem %u, contador %lu, ultimos aceitos: porteiro %lu, porta %lu, barreira %lu", origem,
             (unsigned long)s_contador, (unsigned long)s_ultimo[1], (unsigned long)s_ultimo[2],
             (unsigned long)s_ultimo[3]);
    return ESP_OK;
}

size_t enlace_montar(uint8_t tipo, const void *dados, size_t len, uint8_t *quadro, uint32_t *contador)
{
    if (!s_pronto || len < 1 || len > ENLACE_MAX_DADOS) { /* o GCM por hardware não aceita mensagem vazia */
        return 0;
    }
    uint32_t c = s_contador++;
    if (s_contador >= s_reservado) {
        s_reservado = s_contador + ENLACE_BLOCO_CONTADOR;
        nvs_gravar("tx", s_reservado);
    }
    quadro[0] = VERSAO;
    quadro[1] = tipo;
    quadro[2] = s_origem;
    memcpy(quadro + 3, &c, 4);
    uint8_t n[12];
    nonce(s_origem, c, n);
    if (mbedtls_gcm_crypt_and_tag(&s_gcm, MBEDTLS_GCM_ENCRYPT, len, n, sizeof(n), quadro, CAB, dados, quadro + CAB,
                                  TAG_LEN, quadro + CAB + len) != 0) {
        return 0;
    }
    if (contador) {
        *contador = c;
    }
    return CAB + len + TAG_LEN;
}

bool enlace_ler(const uint8_t *quadro, size_t len, enlace_msg_t *m)
{
    if (!s_pronto || len < CAB + TAG_LEN || len > ENLACE_MAX_QUADRO || quadro[0] != VERSAO) {
        return false;
    }
    m->tipo = quadro[1];
    m->origem = quadro[2];
    memcpy(&m->contador, quadro + 3, 4);
    m->len = len - CAB - TAG_LEN;
    if (m->origem < 1 || m->origem > ENLACE_ORIGENS || m->origem == s_origem) {
        return false;
    }
    uint8_t n[12];
    nonce(m->origem, m->contador, n);
    return mbedtls_gcm_auth_decrypt(&s_gcm, m->len, n, sizeof(n), quadro, CAB, quadro + CAB + m->len, TAG_LEN,
                                    quadro + CAB, m->dados) == 0;
}

uint32_t enlace_proximo(void)
{
    return s_contador;
}

uint32_t enlace_ultimo(uint8_t origem)
{
    return origem <= ENLACE_ORIGENS ? s_ultimo[origem] : 0;
}

void enlace_aceitar(const enlace_msg_t *m, bool persistir)
{
    if (m->origem < 1 || m->origem > ENLACE_ORIGENS || m->contador <= s_ultimo[m->origem]) {
        return;
    }
    s_ultimo[m->origem] = m->contador;
    if (persistir) {
        char k[4] = {'r', 'x', (char)('0' + m->origem), 0};
        nvs_gravar(k, m->contador);
    }
}
