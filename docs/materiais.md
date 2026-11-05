# Materiais, pinagem e configurações

Atualizado em 05/nov/2026. Fontes: READMEs e `Kconfig.projbuild` de cada firmware, [`lora_porta.cpp`](../firmware/s3-porteiro/main/lora_porta.cpp), `sdkconfig.defaults*`, `partitions.csv` e o inventário de hardware do autor. Instruções de compilação e gravação ficam nos READMEs: [s3-porteiro](../firmware/s3-porteiro/README.md), [no-porta](../firmware/no-porta/README.md), [no-barreira](../firmware/no-barreira/README.md) e [servidor](../servidor/README.md).

Todas as peças estão no inventário do autor (kit de 37 módulos KY, placas, rádios e leitor RFID). Custo: não levantado.

## 1. Lista de materiais

### 1.1 Nó da barreira

| Qtd | Item | Observação |
|---|---|---|
| 1 | ESP32-C3 SuperMini | RISC-V 160 MHz, 4 MB de flash, USB nativo |
| 1 | Emissor laser KY-008 | Do kit KY. Num lado do batente |
| 1 | Módulo LDR KY-018 | Do kit KY. No outro lado do batente, apontado para o laser |
| 1 | Shield LilyGO T-Higrow LoRa + módulo TTGO LoRa32 (SX1276, 915 MHz) | Ligado ao C3 por fios |
| — | Protoboard e jumpers | O C3 tem um só GND: usar a faixa de GND da protoboard |
| 1 | Cabo USB | Alimentação e console |

### 1.2 Nó da porta

| Qtd | Item | Observação |
|---|---|---|
| 1 | ESP32 DevKit V1 (DOIT, ESP-WROOM-32, 30 pinos) | 4 MB de flash, USB-serial CP2102 |
| 1 | Shield LilyGO T-Higrow LoRa + módulo TTGO LoRa32 (SX1276, 915 MHz) | Encaixado no DevKit |
| 1 | Servo SG90 (9 g) | Trava simulada: 0° trancada, 90° aberta. Peça do inventário (kits de robótica) |
| 1 | Relé KY-019 (1 canal, bobina de 5 V) | Do kit KY. Clica, mas **sem carga** nos contatos |
| 1 | LED RGB KY-016 | Do kit KY |
| 1 | Buzzer ativo KY-012 | Do kit KY |
| 1 | Leitor RFID RC522 (13,56 MHz) + tag | Clone do MFRC522 (VersionReg `0x12`); alimentar em 3,3 V |
| 1 | Capacitor eletrolítico de 100–470 µF | Recomendado entre as linhas de 5 V e GND da protoboard, contra os picos do servo |
| — | Protoboard e jumpers | Barramento de 5 V (VIN) e GND |
| 1 | Cabo USB | Alimentação e console |

### 1.3 Gateway

| Qtd | Item | Observação |
|---|---|---|
| 1 | ESP32-S3-1 N16R8 | 16 MB de flash, 8 MB de PSRAM octal, Wi-Fi 2,4 GHz |
| 1 | Shield LilyGO T-Higrow LoRa + módulo TTGO LoRa32 (SX1276, 915 MHz) | Ligado ao S3 por fios; o pino 5V do shield fica solto |
| — | Jumpers | |
| 1 | Cabo USB | Alimentação e console |
| 1 | Celular com navegador | Câmera e interface; não é um nó do sistema |

### 1.4 Servidor e rede

| Qtd | Item | Observação |
|---|---|---|
| 1 | Computador Linux 24/7 (Ubuntu 24.04, Docker, Tailscale) | Mosquitto, central, Grafana |
| 1 | Roteador Wi-Fi 2,4 GHz | O S3 não opera em 5 GHz. Sem ele, o S3 sobe só a rede própria `porteiro-iot` |

### 1.5 Resumo

| Item | Total |
|---|---|
| Placas ESP32 | 3 (S3, DevKit, C3) |
| Rádios LoRa SX1276 (shield T-Higrow) | 3 |
| Módulos do kit KY | 5 (KY-008, KY-018, KY-019, KY-016, KY-012) |
| Leitor RFID RC522 + tag | 1 + 1 |
| Servo SG90 | 1 |

## 2. Pinagem

### 2.1 Nó da barreira (ESP32-C3 SuperMini)

| Função | GPIO | Observação |
|---|---|---|
| Laser KY-008 (S) | 0 | − no GND |
| LDR KY-018 (S) | 1 (ADC1, canal 1) | Pino do meio (+) no 3V3, − no GND. Mais luz = menos tensão |
| LoRa SCK | 4 | |
| LoRa MISO | 5 | |
| LoRa MOSI | 6 | |
| LoRa CS (NSS) | 7 | |
| LoRa RST | 10 | |
| LoRa 3V3 e GND | 3V3 e GND do C3 | |

Tudo em 3,3 V, sem divisor. Os rótulos impressos no shield não batem com os GPIO; a pinagem por posição física está no README da atividade de comunicação segura.

### 2.2 Nó da porta (ESP32 DevKit V1)

| Função | GPIO | Observação |
|---|---|---|
| LoRa SCK / MISO / MOSI / CS / RST | 14 / 13 / 12 / 15 / 32 | Shield encaixado; SPI2 |
| LED da placa | 2 | Aceso com a porta aberta |
| Relé KY-019 (S) | 26 | + no VIN (5 V), − no GND. Aciona em nível alto |
| LED RGB KY-016 vermelho / verde / azul | 16 / 17 / 4 | − no GND. Na montagem, verde e azul vieram trocados pela posição dos pinos: conferir a cor antes de fixar |
| Buzzer ativo KY-012 (S) | 33 | − no GND; pino do meio solto (o módulo não tem transistor) |
| Servo SG90 (sinal) | 25 | Vermelho no 5 V, marrom no GND. Pulso só por 0,6 s a cada movimento |
| RC522 SDA (CS) / SCK / MOSI / MISO / RST | 5 / 18 / 23 / 19 / 27 | SPI3, separado do rádio, a 1 MHz. 3,3 V, nunca 5 V; IRQ solto |

### 2.3 Gateway (ESP32-S3 N16R8)

| Função | GPIO do S3 | Pino do shield T-Higrow (rótulo do LoRa32) |
|---|---|---|
| LoRa SCK | 12 | 05 |
| LoRa MOSI | 11 | 27 (conector da esquerda) |
| LoRa MISO | 13 | 19 |
| LoRa NSS | 10 | 18 |
| LoRa RST | 9 | 23 |
| LoRa 3V3 e GND | 3V3 e GND | 3V3 e GND; 5V solto |

Os GPIO 26–37 são da flash e da PSRAM octal e não podem ser usados. DIO0 não é ligado.

## 3. Alimentação

| Nó | Fonte | Distribuição |
|---|---|---|
| Barreira | USB do C3 (5 V) | Laser, LDR e shield em 3,3 V, pelo 3V3 do C3 |
| Porta | USB do DevKit (5 V) | VIN do DevKit na linha + (5 V) da protoboard, GND na linha −. Relé e servo na linha de 5 V; LED RGB e buzzer só usam o GND; RC522 no 3,3 V |
| Gateway | USB do S3 | Shield pelo 3V3 do S3 |
| Verificação | — | Em 31/out/2026, com o ABRIR vindo do S3, o DevKit não reiniciou ao acionar servo e relé alimentado pela USB |
| Consumo de cada nó | — | a medir |

## 4. Configurações

### 4.1 Gateway: menu "Porteiro" (`firmware/s3-porteiro/main/Kconfig.projbuild`)

| Opção | Padrão | Uso |
|---|---|---|
| `PORTEIRO_LIMIAR_PADRAO` | 50 (= 0,50) | Similaridade de cosseno mínima; `?limiar=` sobrescreve por requisição |
| `PORTEIRO_MAX_UPLOAD_KB` | 256 | Foto maior é recusada com 413 |
| `PORTEIRO_RESERVA_PSRAM_KB` | 1536 | Abaixo desse maior bloco livre, novo cadastro recebe 507 |
| `PORTEIRO_RESERVA_INTERNA_KB` | 40 | Reserva de RAM interna para Wi-Fi/lwIP; abaixo dela, 507 |
| `PORTEIRO_RUN_BENCHMARK` | n | Benchmark do marco 2 no boot |
| `PORTEIRO_FERIADOS_URL` | `https://brasilapi.com.br/api/feriados/v1/{ano}` | Usada até chegar `porteiro/contexto/config` |

Constantes no código ([`lora_porta.cpp`](../firmware/s3-porteiro/main/lora_porta.cpp), [`contexto.cpp`](../firmware/s3-porteiro/main/contexto.cpp), [`sinc_mqtt.cpp`](../firmware/s3-porteiro/main/sinc_mqtt.cpp)):

| Constante | Valor |
|---|---|
| Rádio | 915 MHz, SF7, 14 dBm |
| `LORA_TENTATIVAS` / `LORA_ESPERA_ACK_MS` | 3 / 700 ms |
| `LORA_INTERVALO_ABRIR_S` | 5 s |
| `LORA_PORTA_OFFLINE_S` | 90 s |
| Política máxima / resposta de feriados máxima | 16 KB / 16 KB |
| Nova tentativa da API de feriados | 10 min |
| Cálculo do modo / reenvio do MODO | 5 s / 60 s |
| Evento por pessoa, no máximo a cada | 10 s |
| Servidores SNTP | `pool.ntp.org`, `a.ntp.br`; fuso `<-03>3` |

`sdkconfig.defaults` e `sdkconfig.defaults.esp32s3` (seleção):

| Opção | Valor | Motivo |
|---|---|---|
| `CONFIG_ESPTOOLPY_FLASHSIZE_16MB` | y | Flash da placa |
| `CONFIG_SPIRAM_MODE_OCT`, `CONFIG_SPIRAM_SPEED_80M` | y | PSRAM octal de 8 MB |
| `CONFIG_SPIRAM_XIP_FROM_PSRAM` | n | Dobra a PSRAM livre com custo de latência abaixo de 1% ([marco 2](resultados/marco2.md)) |
| `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` | 0 | `malloc` comum vai para a PSRAM; corrigiu a queda de RAM interna por cadastro ([marco 6](resultados/marco6-avaliacao.md)) |
| `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP` | y | Pilha Wi-Fi/lwIP na PSRAM |
| `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240` | y | |
| `CONFIG_ESP_HTTPS_SERVER_ENABLE` | y | HTTPS na porta 443 (vídeo ao vivo) |
| `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`, `CONFIG_MBEDTLS_DYNAMIC_BUFFER` | y | TLS na PSRAM |
| `CONFIG_MDNS_TASK_CREATE_FROM_SPIRAM`, `CONFIG_MDNS_MEMORY_ALLOC_SPIRAM` | y | `porteiro.local` sem gastar RAM interna |
| `CONFIG_LWIP_SNTP_MAX_SERVERS` | 2 | |
| `CONFIG_LWIP_MAX_SOCKETS` | 16 | |

Tabela de partições (`partitions.csv`):

| Partição | Tipo | Tamanho |
|---|---|---|
| `nvs` | data/nvs | 20 KB (contadores do enlace, Wi-Fi, feriados, URL) |
| `phy_init` | data/phy | 4 KB |
| `factory` | app | 7000 KB |
| `storage` | data/fat | 4 MB (galeria, `politica.json`, `sinc.map`) |

`main/secrets.h` (fora do Git, a partir de `secrets.h.example`): `WIFI_SSID`, `WIFI_PASSWORD`, `AP_SSID` (`porteiro-iot`), `AP_PASSWORD`, `ADMIN_TOKEN`, `MQTT_URI` (`mqtts://IP_DO_SERVIDOR:8883`), `MQTT_USUARIO` (`porteiro-s3`), `MQTT_SENHA`, `LORA_CHAVE`. Antes do primeiro build, `tools/gerar_certificado.sh` gera o certificado do HTTPS.

### 4.2 Nó da porta: menu "No da porta" (`firmware/no-porta/main/Kconfig.projbuild`)

| Opção | Padrão |
|---|---|
| `LORA_PIN_SCK` / `MISO` / `MOSI` / `CS` / `RST` | 14 / 13 / 12 / 15 / 32 |
| `LORA_FREQ_KHZ` | 915000 |
| `PORTA_PIN_LED_PLACA` | 2 |
| `PORTA_PIN_RELE` | 26 (`-1` = não ligado) |
| `PORTA_RELE_ATIVO_ALTO` | y |
| `PORTA_PIN_LED_VERMELHO` / `VERDE` / `AZUL` | 16 / 17 / 4 |
| `PORTA_PIN_BUZZER` | 33 |
| `PORTA_PIN_SERVO` | 25 (`-1` = não ligado) |
| `PORTA_SERVO_FECHADO_GRAUS` / `ABERTO_GRAUS` | 0 / 90 |
| `RFID_PIN_SCK` / `MISO` / `MOSI` / `CS` / `RST` | 18 / 19 / 23 / 5 / 27 (`CS` = `-1` sem leitor) |
| `PORTA_TEMPO_ABERTA_MS` | 5000 |
| `PORTA_PASSAGEM_TRANCA_MS` | 1000 |
| `PORTA_INTERVALO_STATUS_MS` | 30000 |
| `PORTA_SEM_BARREIRA_S` | 90 |
| `PORTA_SEM_PORTEIRO_S` | 120 |

`sdkconfig.defaults`: target `esp32`, flash de 4 MB. `main/secrets.h`: `LORA_CHAVE`.

### 4.3 Nó da barreira: menu "No da barreira" (`firmware/no-barreira/main/Kconfig.projbuild`)

| Opção | Padrão |
|---|---|
| `LORA_PIN_SCK` / `MISO` / `MOSI` / `CS` / `RST` | 4 / 5 / 6 / 7 / 10 |
| `LORA_FREQ_KHZ` | 915000 |
| `BARREIRA_PIN_LASER` | 0 |
| `BARREIRA_LDR_CANAL` | 1 (no C3, o canal N do ADC1 é o GPIO N) |
| `BARREIRA_LIMIAR_MV` | 230 |
| `BARREIRA_FALHA_S` | 10 |
| `BARREIRA_INTERVALO_S` | 30 |

Fixos no código: período de medição de 100 ms, 20 ms de estabilização após trocar o laser, média de 8 leituras do ADC, 2 leituras iguais para mudar de estado. `sdkconfig.defaults`: target `esp32c3`, flash de 4 MB, console pela USB nativa. `main/secrets.h`: `LORA_CHAVE`.

O teste de bancada sem rádio fica em [`firmware/teste-barreira`](../firmware/teste-barreira/) (`BARREIRA_LASER` = 0, `BARREIRA_LDR_CANAL` = 1).

### 4.4 Servidor: `central.env` (fora do Git)

| Variável | Padrão | Uso |
|---|---|---|
| `CENTRAL_ADMIN_USUARIO` / `CENTRAL_ADMIN_SENHA` | `admin` / — | Coordenação |
| `CENTRAL_CHAVE_FOTOS` | — | Chave Fernet das fotos em repouso |
| `CENTRAL_DADOS` | `dados-central` | SQLite e fotos |
| `MQTT_HOST` / `MQTT_PORTA` / `MQTT_USUARIO` / `MQTT_SENHA` / `MQTT_CA` | `127.0.0.1` / 1883 / `servidor` / — / vazio | Conexão ao broker pelo listener local |
| `CENTRAL_LIMIAR` | 0.5 | Limiar registrado nos eventos |
| `CENTRAL_SALA` | `Sala de aula` | |
| `CENTRAL_TOLERANCIA_ANTES` / `_DEPOIS` | 15 / 15 min | Tolerância global da política |
| `CENTRAL_SIMULADA_PORTA` | 0 (desligada) | Porta do listener da API simulada na LAN |
| `CENTRAL_SIMULADA_URL` | vazio | URL que o painel oferece ao S3 |

Broker: TLS 1.2 na porta 8883 com CA própria; 1883 só em `127.0.0.1`; usuários e ACL em `~/Workspace/porteiro-iot/mosquitto/`, fora do Git.
