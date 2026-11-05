# Protocolos: LoRa, MQTT e APIs

Atualizado em 05/nov/2026. Fontes: [`enlace.h`](../firmware/componentes/porteiro_lora/enlace.h), [`sx1276.h`](../firmware/componentes/porteiro_lora/sx1276.h), [s3-porteiro](../firmware/s3-porteiro/README.md), [no-porta](../firmware/no-porta/README.md), [no-barreira](../firmware/no-barreira/README.md), [servidor](../servidor/README.md) e [sala-de-aula.md](sala-de-aula.md). Proteções e testes de segurança em [seguranca.md](seguranca.md).

## 1. Enlace LoRa

### 1.1 Rádio

| Parâmetro | Valor |
|---|---|
| Transceptor | SX1276 (shield LilyGO T-Higrow LoRa), SPI |
| Frequência | 915 MHz (`LORA_FREQ_KHZ` = 915000) |
| Modulação | LoRa, SF7, BW 125 kHz, CR 4/5, CRC ligado, preâmbulo 8, sync word 0x12 |
| Potência | 14 dBm no PA_BOOST (as três placas) |
| DIO0 | Não usado: o driver consulta os registradores |
| Medido a cerca de 1 m | RSSI −33 dBm, SNR 9,5 dB; ABRIR confirmado em cerca de 128 ms no primeiro envio |
| Alcance na sala | a medir |

### 1.2 Formato do quadro (v2)

```
[0xA8][tipo][origem][contador u32 LE][dados cifrados][tag 8 B]
 1 B   1 B   1 B     4 B              0 a 32 B        8 B
```

- **Cabeçalho:** 7 B, enviado em claro e autenticado como dado adicional (AAD).
- **Cifra:** AES-128-GCM, chave pré-compartilhada `LORA_CHAVE` (32 dígitos hexadecimais no `secrets.h` de cada placa). Os dados cifrados têm o mesmo tamanho do texto claro.
- **Nonce:** origem + contador. Cada origem só envia contadores crescentes; o contador de envio é reservado na NVS em blocos de 64 (`ENLACE_BLOCO_CONTADOR`) e salta para o bloco seguinte após um reinício.
- **Tamanho máximo:** 47 B (7 + 32 + 8).
- **Versão:** `0xA8` (v2). Quadros da v1 (`0xA7`) são descartados.

### 1.3 Origens

| Origem | Placa | Envia |
|---|---|---|
| 1 `ENLACE_ORIGEM_PORTEIRO` | ESP32-S3 (gateway) | ABRIR, NEGAR, MODO |
| 2 `ENLACE_ORIGEM_PORTA` | ESP32 DevKit (nó da porta) | ACK, STATUS, RFID |
| 3 `ENLACE_ORIGEM_BARREIRA` | ESP32-C3 (nó da barreira) | BARREIRA |

### 1.4 Tipos de quadro

| Tipo | Valor | Sentido | Dados | Bytes de dados | Quadro | ACK |
|---|---|---|---|---|---|---|
| `ENLACE_ABRIR` | 1 | porteiro → porta | `motivo` u8 + `eco` u32 LE | 5 | 20 B | sim |
| `ENLACE_ACK` | 2 | porta → porteiro | contador do ABRIR u32 LE + `resultado` u8 | 5 | 20 B | — |
| `ENLACE_STATUS` | 3 | porta → porteiro | `enlace_status_t` | 11 | 26 B | não |
| `ENLACE_RFID` | 4 | porta → porteiro | UID da tag | 4, 7 ou 10 | 19, 22 ou 25 B | não; resposta é ABRIR ou NEGAR |
| `ENLACE_NEGAR` | 5 | porteiro → porta | `[0]` reservado | 1 | 16 B | não |
| — | 6 | reservado | — | — | — | — |
| `ENLACE_MODO` | 7 | porteiro → porta | `modo` u8 | 1 | 16 B | não |
| `ENLACE_BARREIRA` | 8 | barreira → todos | `enlace_barreira_t` | 13 | 28 B | não |

Os tamanhos de quadro são calculados (7 + dados + 8). Tempo no ar por tipo: a medir (o código estima cerca de 50 ms para o ABRIR).

**Enumerações:**

| Campo | Valores |
|---|---|
| `motivo` do ABRIR (`enlace_motivo_t`) | 1 face, 2 servidor, 3 teste, 4 RFID |
| `resultado` do ACK (`enlace_ack_t`) | 0 repetido (reconfirmado sem acionar), 1 acionou, 2 eco antigo |
| `modo` (`enlace_modo_t`) | 0 sala fechada, 1 aula em andamento, 2 falha segura (sem política ou sem relógio) |
| `estado` do feixe (`enlace_feixe_t`) | 0 livre, 1 cortado, 2 falha |

### 1.5 Estruturas (packed, little-endian)

`enlace_status_t`, 11 B:

| Campo | Tipo | Bytes | Significado |
|---|---|---|---|
| `aberta` | u8 | 1 | porta aberta agora |
| `rssi_dbm` | i8 | 1 | RSSI do último quadro do porteiro no nó (0 = nenhum) |
| `aberturas` | u16 | 2 | acionamentos desde o boot |
| `uptime_s` | u32 | 4 | segundos desde o boot |
| `passagens` | u16 | 2 | passagens pela porta aberta desde o boot |
| `modo` | u8 | 1 | modo que a porta está aplicando |

`enlace_barreira_t`, 13 B:

| Campo | Tipo | Bytes | Significado |
|---|---|---|---|
| `estado` | u8 | 1 | `enlace_feixe_t` |
| `luz_mv` | u16 | 2 | tensão no LDR com o laser ligado (mais luz = menos tensão) |
| `contraste_mv` | u16 | 2 | tensão com o laser desligado menos com ligado |
| `cortes` | u16 | 2 | cortes do feixe desde o boot |
| `ultimo_ms` | u16 | 2 | duração do último corte encerrado (satura em 65535) |
| `uptime_s` | u32 | 4 | segundos desde o boot |

### 1.6 Cadência e retransmissão

| Quadro | Quando |
|---|---|
| ABRIR | A cada acesso liberado. Até 3 envios do mesmo quadro (`LORA_TENTATIVAS`), espera de 700 ms pelo ACK. Um novo ABRIR dentro de 5 s do anterior é ignorado |
| STATUS | A cada 30 s (`PORTA_INTERVALO_STATUS_MS`) e quando a porta fecha. Porta offline no S3 após 90 s sem STATUS |
| MODO | Quando o modo muda e a cada 60 s. A porta considera o modo vencido após 3 min |
| BARREIRA | A cada mudança de estado (na hora, repetido uma vez 150–400 ms depois) e a cada 30 s (`BARREIRA_INTERVALO_S`) |
| RFID | A cada tag lida; a mesma tag só é reenviada depois de 2 s |

### 1.7 Regras de aceitação

Todo quadro passa primeiro pela autenticação GCM. Quadro de outra rede, corrompido ou forjado é descartado.

| Quem recebe | Aceita | Regra de contador | Persistência na NVS |
|---|---|---|---|
| Porta | ABRIR, NEGAR, MODO só da origem 1; BARREIRA só da origem 3 | maior que o último da origem | ABRIR: grava **antes** de acionar. NEGAR, MODO e BARREIRA: não gravam |
| Porta, ABRIR | além do contador, o `eco` deve estar entre os seus 4 quadros mais recentes (`ENLACE_JANELA_ECO`) | contador igual ao último = retransmissão: reconfirma com ACK 0, sem acionar | — |
| Porta, ABRIR com eco antigo | não aciona; responde ACK 2 com o seu contador atual | o S3 remonta o ABRIR uma vez com o eco novo | — |
| S3 | STATUS, ACK e RFID só da origem 2; BARREIRA só da origem 3 | maior que o último da origem | RFID: grava (uma leitura gravada não vale após reinício do S3) |
| Barreira | não recebe | — | só o próprio contador de envio |

Operação: as três placas precisam do mesmo formato do enlace e da mesma chave. Apagar a NVS de uma placa exige apagar a das outras, senão os contadores recomeçam e os quadros são recusados como repetição.

## 2. Tópicos MQTT

Broker Mosquitto, TLS 1.2 na porta 8883 com CA própria, sem acesso anônimo. A central usa o listener local `127.0.0.1:1883`.

| Tópico | Publica | Assina | Retido | Payload |
|---|---|---|---|---|
| `porteiro/cadastros/<id>` | central | S3 | sim | `{id, nome, versao_modelo, emb}`; `emb` = 512 float32 LE em base64; vazio = exclusão |
| `porteiro/cadastros/novo` | S3 | central | não | cadastro feito na página do S3: `{nome, emb, foto, id_local, consentimento, no}` |
| `porteiro/politica` | central | S3 | sim | política da sala (ver [sala-de-aula.md](sala-de-aula.md)); `versao` cresce a cada mudança; até 16 KB, chega em fragmentos de 4 KB |
| `porteiro/contexto/config` | central | S3 | sim | `{"feriados_url": "…/{ano}"}` |
| `porteiro/contexto/feriados` | S3 | central | sim | `{ano, url, ok, consultado_em, latencia_ms, feriados:[{date, name}]}`; com `ok=false`, traz `erro`, `cache` e a lista em vigor |
| `porteiro/eventos` | S3 | central | não | `metodo` (`face` ou `rfid`), `ts`, `pessoa_id`, `nome`, `resultado`, `motivo`, `turma_id`, `uid`, `feriados_ok`, `modo`; face: mais `similaridade`, `num_pessoas`, `latencia_ms` |
| `porteiro/porta/comando` | central | S3 | não | `ABRIR`, só pelo botão do painel; o S3 descarta mensagem retida |
| `porteiro/porta/status` | S3 | central | sim | estado do nó da porta, mais `modo` (calculado no S3), `modo_porta` (informado pela porta) e `passagens` |
| `porteiro/porta/sensor` | S3 (repassa a barreira) | central | não | `{ts, estado, luz_mv, contraste_mv, cortes, ultimo_ms, uptime_s, rssi_dbm}`; `estado` = `livre`, `cortado` ou `falha`; `ts` nulo sem relógio |
| `porteiro/porteiro-s3/status` | S3 | central | sim | `{online, versao, …}`; LWT `offline` |
| `porteiro/servidor/status` | central | — | sim | `{"online": true}`; LWT `{"online": false}` |

**Motivos** em `porteiro/eventos`: liberados `livre`, `horario`, `excecao`; negados `aula_cancelada`, `feriado`, `fora_do_horario`, `sem_turma`, `desconhecido`, `sem_relogio`, `sem_politica`.

**Saíram em nov/2026** (o RFID passou a ser decidido no S3): `porteiro/rfid/leitura`, `porteiro/rfid/decisao` e `porteiro/rfid/autorizadas`. A central apaga o retido antigo de `porteiro/rfid/autorizadas` ao conectar.

### 2.1 ACL

| Usuário | Lê | Publica |
|---|---|---|
| `servidor` | `porteiro/#` | `porteiro/#` |
| `porteiro-s3` | `porteiro/cadastros/#`, `porteiro/porta/comando`, `porteiro/politica`, `porteiro/contexto/config` | `porteiro/porteiro-s3/status`, `porteiro/eventos`, `porteiro/cadastros/novo`, `porteiro/porta/status`, `porteiro/porta/sensor`, `porteiro/contexto/feriados` |
| `atuador` | `porteiro/eventos` | `porteiro/atuador/status` (do plano antigo, sem uso) |

O S3 não pode publicar `porteiro/porta/comando`. O arquivo de ACL fica no servidor, fora do Git ([servidor/README.md](../servidor/README.md)).

## 3. APIs HTTP

### 3.1 ESP32-S3 (gateway)

Servida em `http://` (porta 80) e `https://` (porta 443, certificado autoassinado) em `porteiro.local`, no IP da rede local ou em `192.168.4.1` na rede própria `porteiro-iot`. Rotas registradas em [`web_server.cpp`](../firmware/s3-porteiro/main/web_server.cpp).

| Método e caminho | Autenticação | O que faz |
|---|---|---|
| `GET /` | — | Página do celular: consulta por foto, cadastro e aba Porteiro (vídeo ao vivo, só em HTTPS) |
| `POST /api/consulta[?limiar=]` | — | JPEG cru (até 256 KB). Devolve pessoas, rostos (id, nome, similaridade, reconhecido), tempos e `acesso` (`liberado`, `motivo`, `turma_id`, `turma`, `feriados_ok`, `modo`) |
| `POST /api/cadastro?nome=` | `X-Admin-Token` | Cadastra o único rosto da foto |
| `POST /api/embedding` | `X-Admin-Token` | Devolve o embedding do rosto (exportação para avaliação offline) |
| `GET /api/cadastros` | — | Lista os cadastros |
| `DELETE /api/cadastros?id=N` ou `?todos=1` | `X-Admin-Token` | Exclui |
| `GET /api/status` | — | Uptime, cadastros, limiar, memória, `relogio_ok`, estado do LoRa |
| `POST /api/porta/abrir` | `X-Admin-Token` | ABRIR de teste pelo rádio, sem reconhecimento |

Códigos de erro verificados no [marco 3](resultados/marco3.md): 401 sem token, 413 acima de 256 KB, 422 se não for JPEG ou não tiver rosto, 404 id inexistente. 507 se o cadastro deixaria memória abaixo da reserva.

### 3.2 Central (servidor)

Painel em HTTPS pela tailnet (`tailscale serve`, porta 8443), uvicorn em `127.0.0.1:8090`. Login HTTP Basic em tudo, menos `/api/saude` e `GET /api/simulada/feriados/{ano}`. (C) = só coordenação.

| Método e caminho | O que faz |
|---|---|
| `GET /api/saude` | Saúde do serviço, sem login |
| `GET /api/eu`, `PUT /api/eu/senha` | Usuário logado; troca da própria senha |
| `GET/POST /api/usuarios`, `PUT/DELETE /api/usuarios/{id}` (C) | Professores e coordenação; `pessoa_id` vincula a pessoa, que entra em `livres` |
| `GET/POST /api/pessoas`, `PUT/DELETE /api/pessoas/{id}`, `GET /api/pessoas/{id}/foto` (C) | Cadastro com foto, consentimento e matrícula |
| `POST /api/pessoas/{id}/tags`, `DELETE /api/tags/{uid}` (C) | Tags RFID |
| `GET/POST /api/turmas`, `GET/PUT/DELETE /api/turmas/{id}` | Turmas (o professor só vê e altera as dele) |
| `PUT /api/turmas/{id}/horarios` | Substitui os horários semanais |
| `GET /api/turmas/{id}/alunos`, `DELETE /api/turmas/{id}/alunos/{matricula}` | Alunos da turma |
| `POST /api/turmas/{id}/alunos/sigaa` | Upload do CSV do SIGAA; devolve o relatório |
| `POST /api/turmas/{id}/alunos` (C) | Vincula uma pessoa cadastrada sem CSV |
| `GET /api/excecoes`, `POST /api/turmas/{id}/excecoes`, `DELETE /api/excecoes/{id}` | Exceções `liberar`/`bloquear` |
| `GET /api/feriados` | Cache de feriados publicado pelo S3 e estado da última consulta |
| `GET /api/contexto`, `PUT /api/contexto` (C) | `feriados_url`; o PUT publica `porteiro/contexto/config` |
| `GET /api/simulada/feriados/{ano}` | API simulada, sem login |
| `GET/POST /api/simulada/feriados`, `DELETE /api/simulada/feriados/{data}`, `POST /api/simulada/feriados/copiar` (C) | Edita a simulada; `copiar` semeia com o cache real |
| `GET /api/politica`, `POST /api/politica/publicar` (C) | Política atual; republica com versão nova |
| `GET /api/sala/agora` | Modo da sala, motivo por turma, próxima aula, porteiro online, última leitura da barreira, modo e passagens da porta |
| `GET /api/eventos` | Acessos (professor: só das turmas dele) |
| `GET /api/sensor`, `GET /api/nos` (C) | Leituras da barreira; nós |
| `POST /api/porta/abrir` (C) | Publica `ABRIR` em `porteiro/porta/comando` |

Professor em turma de outro professor ou em rota (C) recebe 403.

## 4. API externa de feriados

### 4.1 BrasilAPI (padrão)

| Item | Valor |
|---|---|
| URL | `https://brasilapi.com.br/api/feriados/v1/{ano}` (`PORTEIRO_FERIADOS_URL`; `{ano}` = ano corrente) |
| Quem consulta | O ESP32-S3, com `esp_http_client` e o bundle de certificados do ESP-IDF (certificado validado) |
| Resposta | lista JSON `[{date, name, type}]`; o S3 usa `date` e `name` (exemplo: `{"date": "2026-11-20", "name": "Dia da Consciência Negra"}`) |
| Limite de resposta | 16 KB no S3 (a BrasilAPI responde cerca de 2–3 KB) |
| Quando | No boot, depois do relógio; uma vez por dia; quando a URL muda. Em erro, nova tentativa a cada 10 min |
| Cache | Lista do ano na NVS (`contexto/feriados`), válida offline |
| Resultado | Publicado em `porteiro/contexto/feriados`; a central guarda no cache e mostra no painel |
| Latência da consulta | publicada em `latencia_ms`; valor típico: a medir |

### 4.2 API simulada da central (cenário alterado)

| Item | Valor |
|---|---|
| Rota | `GET /api/simulada/feriados/{ano}` |
| Formato | o mesmo da BrasilAPI: `[{date, name, type}]` |
| Dados | tabela `feriados_simulados`, editada pela coordenação no painel |
| Acesso pelo S3 | listener HTTP mínimo em `0.0.0.0:<CENTRAL_SIMULADA_PORTA>` (exemplo do README: 8095) que responde **só** essa rota, sem login; o S3 não roda Tailscale |
| Transporte | HTTP sem TLS, só na LAN. Limitação documentada: a resposta pode ser forjada na rede local |
| Ativação | `PUT /api/contexto` com a URL da simulada (`CENTRAL_SIMULADA_URL`), que publica `porteiro/contexto/config` |
