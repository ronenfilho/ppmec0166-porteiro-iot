# s3-porteiro — firmware do ESP32-S3 N16R8

Baseado no exemplo oficial [`human_face_recognition`](https://github.com/espressif/esp-dl/tree/master/examples/human_face_recognition) do ESP-DL 3.3.13.

## Estado atual (marco 3)

O S3 conecta no Wi-Fi e serve:

- `GET /`: página de captura para o celular. Reduz a foto para 640 px no navegador e desenha o resultado.
- `POST /api/consulta[?limiar=]`: JPEG cru. Conta pessoas e reconhece cada rosto.
- `POST /api/cadastro?nome=` (header `X-Admin-Token`): cadastra o único rosto da foto.
- `GET` / `DELETE /api/cadastros`, `GET /api/status`.

Resultados: [marco 1](../../docs/resultados/marco1.md) · [marco 2](../../docs/resultados/marco2.md) · [marco 3](../../docs/resultados/marco3.md).

## Sala de aula: regra de acesso no gateway (nov/2026)

O S3 decide **quem entra e quando**, pela regra de [docs/sala-de-aula.md](../../docs/sala-de-aula.md): `livres`, exceções `bloquear`/`liberar`, feriado e horário da turma com tolerância. Vale para o rosto e para a tag RFID. A função de decisão é pura (`main/politica.cpp`) e tem teste de host com os casos do documento:

```
./test_host/rodar.sh      # c++ do sistema + cJSON do ESP-IDF; 40 casos
```

| Peça | Arquivo | O que faz |
|---|---|---|
| Relógio | `contexto.cpp` | SNTP (`pool.ntp.org`, `a.ntp.br`), fuso fixo UTC−3 (`TZ=<-03>3`). `relogio_ok` no `/api/status` |
| Feriados (serviço web) | `contexto.cpp` | `esp_http_client` + bundle de certificados do ESP-IDF: GET na URL configurada (`{ano}` = ano corrente) no boot, depois do relógio, 1x por dia e quando a URL muda; em erro, nova tentativa a cada 10 min. A lista do ano fica na NVS (`contexto/feriados`) e vale offline |
| Política | `contexto.cpp` | Último JSON válido de `porteiro/politica`, guardado em `/storage/politica.json` (FAT). Mensagem vazia ou inválida não apaga a anterior |
| Rosto | `web_server.cpp` | Só abre se a regra liberar a pessoa reconhecida, pelo **id global** do servidor (`sinc.map`). Cadastro só local, sem id global, conta como `desconhecido` |
| RFID | `lora_porta.cpp` | UID → pessoa pela tabela `tags` da política, mais a regra. `ABRIR` ou `NEGAR` pelo LoRa. O servidor só registra |
| Modo da sala | `contexto.cpp` | Calculado a cada 5 s e quando a política ou os feriados mudam. Quadro `ENLACE_MODO` ao nó na mudança e a cada 60 s, sem ACK |
| Barreira | `lora_porta.cpp` | Quadro `ENLACE_BARREIRA` do nó da barreira (origem 3) → `porteiro/porta/sensor` com o `ts` do relógio do S3 |

A resposta de `POST /api/consulta` traz `acesso` (`liberado`, `motivo`, `turma_id`, `turma`, `feriados_ok`, `modo`) e o mesmo `acesso` em cada rosto. A página mostra ao aluno a razão da recusa (por exemplo, "Fora do horário da sua turma", "Feriado: sala bloqueada").

### Tópicos MQTT do S3

| Tópico | Sentido | Retido | Observação |
|---|---|---|---|
| `porteiro/cadastros/+` | assina | sim | como antes |
| `porteiro/porta/comando` | assina | não | `ABRIR` remoto do painel (retido é ignorado) |
| `porteiro/politica` | assina | sim | até 16 KB; chega em fragmentos de 4 KB e é remontada |
| `porteiro/contexto/config` | assina | sim | `{"feriados_url": "..."}`. Aceita `https://` (certificado validado) e **`http://`** (API simulada da central na rede local, sem TLS: só para o cenário de API alterada) |
| `porteiro/contexto/feriados` | publica | sim | `{"ano","url","ok","consultado_em","latencia_ms","feriados":[{date,name}]}`; com `ok=false`, traz `erro`, `cache` e a lista em vigor (só datas). Republicado a cada conexão |
| `porteiro/eventos` | publica | não | `metodo` `face` ou `rfid`, `ts`, `pessoa_id`, `nome`, `resultado`, `motivo`, `turma_id`, `uid`, `feriados_ok`, `modo` (face: mais `similaridade`, `num_pessoas`, `latencia_ms`) |
| `porteiro/porta/status` | publica | sim | como antes, mais `modo` (calculado no S3), `modo_porta` (o que o nó informou aplicar) e `passagens` |
| `porteiro/porta/sensor` | publica | não | barreira de laser: `{"ts","estado","luz_mv","contraste_mv","cortes","ultimo_ms","uptime_s","rssi_dbm"}`; `ts` vai `null` sem relógio |
| `porteiro/porteiro-s3/status` | publica | sim | como antes (LWT) |

Saíram: `porteiro/rfid/leitura` (publicado), `porteiro/rfid/decisao` e `porteiro/rfid/autorizadas` (assinados). O arquivo `rfid.lst` da versão anterior é apagado no boot.

### Motivos

`livre`, `horario`, `excecao` (liberados); `aula_cancelada`, `feriado`, `fora_do_horario`, `sem_turma`, `desconhecido`, `sem_relogio`, `sem_politica` (negados). `sem_politica` é do firmware: nenhuma política recebida nem guardada, então só a regra 1 valeria, e sem a lista `livres` ninguém entra.

### Falha segura

| Situação | Comportamento |
|---|---|
| SNTP ainda não sincronizou | só `livres` entram (motivo `sem_relogio` para os demais); modo 2 |
| Sem política nova (broker fora) | vale a última guardada no FAT |
| Nenhuma política, nem guardada | ninguém entra (`sem_politica`); modo 2 |
| API de feriados fora | vale a lista do ano na NVS; sem ela, nenhum dia é feriado e o evento leva `feriados_ok=false` |
| Sem a rede do roteador (só o AP próprio) | sem SNTP: só os `livres` da política guardada entram, modo 2; sem MQTT, o `ABRIR` remoto não chega |

Faixas: horário coberto de `inicio − antes` até `fim + depois`, fim exclusivo, com resolução de minuto (10:00–11:50 com 15/15 libera de 09:45:00 a 12:04:59). Exceções valem só no intervalo dado, sem tolerância; sem `inicio`/`fim`, o dia todo.

**Por que a política fica no FAT e não na NVS:** a partição `nvs` tem 20 KB e já guarda os contadores do enlace e o Wi-Fi; uma política de 16 KB não cabe. Aumentar a NVS moveria a partição `storage` e apagaria os cadastros.

### Kconfig novo

- `PORTEIRO_FERIADOS_URL` (menu Porteiro): URL padrão, usada até chegar `porteiro/contexto/config`.
- `CONFIG_LWIP_SNTP_MAX_SERVERS=2` (`sdkconfig.defaults`).

## Acesso pela rede

- O S3 tenta a rede de `secrets.h` por 20 s.
  - Se conectar, mantém **ao mesmo tempo** a própria rede `porteiro-iot` (modo AP+STA).
  - Se não conectar, sobe só a `porteiro-iot`.
- Endereços:
  - na rede própria: `http://192.168.4.1`;
  - na rede local: o IP mostrado na serial;
  - nas duas: **`http://porteiro.local`** (mDNS; funciona no iOS e no macOS, e no Android depende da versão).
- Para a demonstração, o `secrets.h` local usa a senha da rede própria `demo1234` (o WPA2 exige no mínimo 8 caracteres) e o token de cadastro `demo`. Troque fora da demo.

## Configuração

1. Copie `main/secrets.h.example` para `main/secrets.h` (fica fora do git) e preencha:
   - Wi-Fi: **rede de 2,4 GHz**, porque o ESP32-S3 não opera em 5 GHz;
   - nome e senha do AP de reserva;
   - token de administrador.
2. `idf.py menuconfig` → **Porteiro**:
   - limiar de similaridade padrão;
   - tamanho máximo do upload;
   - benchmark no boot (opcional).

Teste ponta a ponta da API, de um computador na mesma rede:

```
python3 tools/teste_api.py http://IP_DO_S3 --token SEU_TOKEN
```

## Ajustes em relação ao exemplo

- Flash de 16 MB (`sdkconfig.defaults.esp32s3`); o exemplo assume 8 MB.
- Partição `storage` (base de rostos, FAT) com **4 MB**: ~1.900 cadastros estimados; com 1 MB, a capacidade medida era de 479 (ver avaliação).
- `CONFIG_SPIRAM_XIP_FROM_PSRAM=n`: dobra a PSRAM livre com custo de latência < 1% (ver marco 2).
- `pedestrian_detect` travado em `==0.3.2`.
- `human_face_recognition` travado em `==0.3.2` (esp-dl 3.3.13).
- Removidos os perfis de outros chips (P4, S31).
- BSP `esp32_s3_eye_noglib` removido (marco 3): o FAT é montado direto pelo componente `spiflash_fatfs`.

## Gravar e monitorar

Nesta placa o reset automático pelo USB-Serial/JTAG funcionou (03/out); se o flash não conectar, segure **BOOT**, toque **RST** e solte **BOOT**.

```
idf.py set-target esp32s3   # só na primeira vez
idf.py build
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

