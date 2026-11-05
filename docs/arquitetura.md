# Arquitetura

Atualizado em 05/nov/2026. Substitui o desenho de 03/out (nó atuador WROOM por MQTT), que não vale mais.

Contratos completos em [sala-de-aula.md](sala-de-aula.md) e [protocolos.md](protocolos.md). Pinagem e materiais em [materiais.md](materiais.md).

## 1. Diagrama de blocos

```mermaid
flowchart LR
    subgraph Campo["Sala de aula (LoRa 915 MHz, AES-128-GCM)"]
        subgraph Barreira["Nó da barreira: ESP32-C3 SuperMini (origem 3)"]
            Laser["Laser KY-008"]
            LDR["LDR KY-018 (ADC1)"]
            LoraB["SX1276 (shield T-Higrow)"]
        end
        subgraph Porta["Nó da porta: ESP32 DevKit V1 (origem 2)"]
            LoraP["SX1276 (shield T-Higrow)"]
            RFID["RC522 (SPI3)"]
            Servo["Servo SG90 (trava simulada)"]
            Rele["Relé KY-019 (sem carga)"]
            LED["LED RGB KY-016"]
            Buz["Buzzer KY-012"]
        end
    end

    subgraph S3["Gateway: ESP32-S3 N16R8 (origem 1)"]
        Web["HTTP 80 / HTTPS 443<br/>página + API"]
        IA["ESP-DL: detector de rosto,<br/>MobileFaceNet, pedestres"]
        Gal[("galeria TurboQuant 4 bits<br/>FAT 4 MB")]
        Pol["regra de acesso<br/>(política + feriados + relógio)"]
        LoraS["SX1276 (shield T-Higrow)"]
        Mq["cliente MQTT/TLS"]
    end

    Cel["Celular<br/>(foto ou vídeo)"] -- "JPEG até 640 px" --> Web
    Web --> IA --> Gal
    IA --> Pol
    Pol --> LoraS
    LoraB -- "BARREIRA" --> LoraP
    LoraB -- "BARREIRA" --> LoraS
    LoraS -- "ABRIR, NEGAR, MODO" --> LoraP
    LoraP -- "ACK, STATUS, RFID" --> LoraS
    S3 -- "SNTP" --> NTP["pool.ntp.org / a.ntp.br"]
    S3 -- "HTTPS GET /{ano}" --> API["BrasilAPI feriados"]
    S3 -. "HTTP (cenário alterado)" .-> Sim

    subgraph Srv["Servidor on-premise (Linux 24/7, Docker)"]
        Broker["Mosquitto<br/>TLS 8883 + ACL"]
        Central["Central FastAPI<br/>+ SQLite"]
        Sim["API simulada de feriados<br/>(porta da LAN)"]
        Painel["Painel web"]
        Graf["Grafana"]
    end

    Mq <-- "MQTT/TLS" --> Broker
    Broker <-- "127.0.0.1:1883" --> Central
    Central --- Painel
    Central --- Sim
    Central -. "SQLite" .- Graf
    Usu["Coordenação e professores<br/>(tailnet, HTTPS)"] --> Painel
    Usu --> Graf
```

## 2. Fluxo de dados

### 2.1 Entrada por rosto

```mermaid
sequenceDiagram
    autonumber
    participant C as Celular
    participant S as ESP32-S3
    participant P as Nó da porta
    participant B as Broker / central
    C->>S: POST /api/consulta (JPEG até 640 px)
    S->>S: decodifica, conta pessoas, detecta rostos
    S->>S: MobileFaceNet + busca na galeria (cosseno mínimo 0,50)
    S->>S: regra de acesso (política, feriados, relógio)
    S-->>C: JSON com pessoas, rostos e acesso (liberado, motivo)
    alt liberado
        S->>P: LoRa ABRIR (motivo face, eco do último contador da porta)
        P->>P: confere origem, contador e eco; grava contador na NVS
        P->>P: servo a 90 graus, relé, LED verde, bip (5 s)
        P-->>S: LoRa ACK (acionou)
    end
    S->>B: porteiro/eventos (metodo face, resultado, motivo, turma_id)
    B->>B: central grava em eventos (SQLite)
```

A aba Porteiro (vídeo ao vivo, só em HTTPS) envia um quadro por vez à mesma rota. O S3 publica no máximo um evento por pessoa a cada 10 s (`SINC_INTERVALO_EVENTO_S`) e ignora um novo ABRIR dentro de 5 s do anterior (`LORA_INTERVALO_ABRIR_S`).

### 2.2 Entrada por RFID

```mermaid
sequenceDiagram
    autonumber
    participant T as Tag
    participant P as Nó da porta
    participant S as ESP32-S3
    participant B as Broker / central
    T->>P: UID (4, 7 ou 10 B) lido pelo RC522
    P->>P: bip de 60 ms, LED azul 300 ms
    P->>S: LoRa RFID (UID)
    S->>S: confere origem (porta) e contador; grava contador na NVS
    S->>S: UID para pessoa (tabela tags da política) + regra de acesso
    alt liberado
        S->>P: LoRa ABRIR (motivo RFID)
        P-->>S: LoRa ACK
    else negado
        S->>P: LoRa NEGAR
        P->>P: LED vermelho e dois bipes
    end
    S->>B: porteiro/eventos (metodo rfid, uid, resultado, motivo)
```

O servidor não participa da decisão. Com o broker fora, a tag continua sendo decidida pela última política guardada no S3.

### 2.3 Passagem pela barreira

```mermaid
sequenceDiagram
    autonumber
    participant L as Nó da barreira
    participant P as Nó da porta
    participant S as ESP32-S3
    participant B as Broker / central
    loop a cada 100 ms
        L->>L: LDR com laser ligado e desligado; contraste = desligado - ligado
    end
    Note over L: contraste abaixo de 230 mV em 2 leituras = cortado
    L->>P: LoRa BARREIRA (cortado), repetido uma vez 150-400 ms depois
    L->>S: o mesmo quadro
    alt porta fechada
        P->>P: indica pelo modo (azul piscando, vermelho + bip, ou vermelho lento)
    else porta aberta
        Note over L: contraste acima de 230 mV em 2 leituras = livre
        L->>P: LoRa BARREIRA (livre, duração do corte)
        P->>P: passagem: tranca 1 s depois e conta passagens
    end
    S->>B: porteiro/porta/sensor (estado, luz_mv, contraste_mv, cortes, rssi)
    P->>S: LoRa STATUS (passagens, modo aplicado), a cada 30 s
    S->>B: porteiro/porta/status
```

Medido ponta a ponta na bancada: com a porta aberta, a passagem trancou a porta 4,4 s após abrir, contra 5 s sem passagem ([no-barreira](../firmware/no-barreira/README.md)).

### 2.4 Cenário alterado da API

```mermaid
sequenceDiagram
    autonumber
    participant A as Coordenação (painel)
    participant C as Central
    participant B as Broker
    participant S as ESP32-S3
    participant P as Nó da porta
    A->>C: marca um dia como feriado na API simulada
    A->>C: PUT /api/contexto (feriados_url = simulada)
    C->>B: porteiro/contexto/config (retido)
    B->>S: feriados_url nova
    S->>C: HTTP GET /api/simulada/feriados/{ano} (listener da LAN)
    C-->>S: lista no formato da BrasilAPI
    S->>S: guarda a lista na NVS; recalcula o modo da sala
    S->>B: porteiro/contexto/feriados (ok, url, feriados)
    S->>P: LoRa MODO 0 (sala fechada), se nenhuma turma libera
    Note over S: no dia marcado, alunos negados com motivo feriado,<br/>salvo exceção liberar da turma
```

Para voltar, a coordenação troca a URL de novo para a BrasilAPI (`https://brasilapi.com.br/api/feriados/v1/{ano}`).

### 2.5 Comando remoto pelo painel

```mermaid
sequenceDiagram
    autonumber
    participant A as Coordenação (painel)
    participant C as Central
    participant B as Broker
    participant S as ESP32-S3
    participant P as Nó da porta
    A->>C: POST /api/porta/abrir (só perfil admin)
    C->>B: porteiro/porta/comando "ABRIR" (não retido)
    B->>S: ABRIR (o S3 descarta se vier com retain)
    S->>P: LoRa ABRIR (motivo servidor, eco)
    alt eco fora dos 4 quadros mais recentes da porta
        P-->>S: ACK eco antigo
        S->>P: ABRIR remontado uma vez, com eco novo
    end
    P-->>S: LoRa ACK (acionou)
    P->>S: LoRa STATUS (aberta)
    S->>B: porteiro/porta/status
```

O ABRIR remoto não passa pela regra de turma: é um comando administrativo. Medido pela bancada USB: ABRIR com eco antigo recusado e remontado em 255 ms no total; ABRIR seguinte em 135 ms ([seguranca.md](seguranca.md)).

## 3. Responsabilidades por nó

| Responsabilidade | Nó da barreira (C3) | Nó da porta (DevKit) | Gateway (S3) | Servidor |
|---|---|---|---|---|
| Medição física | Contraste de luz no LDR, a cada 100 ms | — | — | — |
| Identificação | — | Lê o UID da tag (RC522) | Reconhece o rosto (ESP-DL), conta pessoas | Gera o embedding do cadastro feito no painel |
| Decisão de acesso | — | — | Regra por pessoa: livres, exceções, feriado, horário com tolerância | Não decide; tem a regra de referência para o painel e os testes |
| Decisão local de borda | Estado do feixe (livre, cortado, falha) | Indicação por modo, tranca após passagem, modo seguro | Modo da sala (aula, fechada, falha segura) | — |
| Atuação | — | Servo, relé, LED RGB, buzzer | — | — |
| Contexto externo | — | — | SNTP; HTTPS na API de feriados, com cache na NVS | Serve a API simulada |
| Comunicação | LoRa (só envia) | LoRa | LoRa e MQTT/TLS (ponte entre os dois) | Broker MQTT; painel em HTTPS pela tailnet |
| Persistência | Contador do enlace (NVS) | Contador do enlace e último ABRIR aceito (NVS) | Galeria e política (FAT); feriados, URL e contadores (NVS) | SQLite (pessoas, usuários, turmas, horários, alunos, exceções, feriados, eventos, leituras da barreira); fotos cifradas |
| Interface | — | LED e buzzer | Página do celular (consulta, cadastro, aba Porteiro) | Painel web e Grafana |
| Administração | — | — | — | Professores, turmas, carga do SIGAA, exceções, tags, URL de feriados, ABRIR remoto |

## 4. Decisões locais

| Nó | Situação | Decisão | Parâmetro (padrão) |
|---|---|---|---|
| Barreira | Contraste abaixo do limiar em 2 leituras seguidas | Cortado: envia BARREIRA na hora e repete uma vez | `BARREIRA_LIMIAR_MV` = 230 |
| Barreira | Contraste acima do limiar em 2 leituras | Livre: envia BARREIRA com a duração do corte | idem |
| Barreira | Cortado por mais de 10 s | Falha (laser desalinhado, apagado ou obstruído); volta a livre quando o feixe volta | `BARREIRA_FALHA_S` = 10 |
| Porta | Feixe cortado, porta fechada, modo 1 (aula) | LED azul piscando: "aproxime o rosto ou a tag" | — |
| Porta | Feixe cortado, porta fechada, modo 0 (fechada) | LED vermelho e um bip curto | — |
| Porta | Feixe cortado, modo 2 ou sem MODO há 3 min | LED vermelho piscando lento | — |
| Porta | Porta aberta, feixe cortado e depois livre | Passagem: tranca 1 s depois e conta | `PORTA_PASSAGEM_TRANCA_MS` = 1000 |
| Porta | Feixe cortado por mais de 30 s sem ABRIR | Só registra no log | — |
| Porta | Barreira em falha ou sem quadro dela | Desliga as decisões por presença; abre e tranca só pelo tempo | `PORTA_SEM_BARREIRA_S` = 90 |
| Porta | Nenhum quadro do gateway | Modo seguro: trancada, LED vermelho lento; aceita um ABRIR válido | `PORTA_SEM_PORTEIRO_S` = 120 |
| Porta | ABRIR com contador velho, eco antigo ou de outra origem | Recusa; eco antigo responde ACK `ECO_ANTIGO` | `ENLACE_JANELA_ECO` = 4 |
| Gateway | Pessoa reconhecida ou tag lida | Regra por pessoa ([sala-de-aula.md](sala-de-aula.md)); ABRIR ou NEGAR | tolerância 15/15 min |
| Gateway | SNTP ainda não sincronizou | Só `livres` entram (`sem_relogio`); modo 2 | — |
| Gateway | Nenhuma política recebida nem guardada | Ninguém entra (`sem_politica`); modo 2 | — |
| Gateway | Broker fora | Vale a última política guardada no FAT | — |
| Gateway | API de feriados fora | Vale a lista do ano na NVS; sem ela, nenhum dia é feriado e `feriados_ok=false`; nova tentativa a cada 10 min | — |
| Gateway | Modo da sala | Recalculado a cada 5 s e quando política ou feriados mudam; MODO enviado na mudança e a cada 60 s | — |
| Gateway | ABRIR do MQTT com retain | Descartado | — |

## 5. Decisões de projeto

| Decisão | Motivo |
|---|---|
| Inferência e decisão no S3 | A porta não confia num veredito calculado no celular; a base biométrica não sai do nó fixo; a porta funciona sem o servidor |
| Redimensionar no navegador (até 640 px) | Uma foto de 12 MP decodificada ocupa cerca de 36 MB, contra 8 MB de PSRAM |
| Imagem da consulta não sai do S3 | O MQTT leva só o evento. A foto só vai ao servidor no cadastro feito pela página do S3, que exige consentimento |
| Política no FAT, não na NVS | A partição `nvs` tem 20 KB e já guarda contadores e Wi-Fi; a política pode ter até 16 KB |
| Rede própria do S3 (`porteiro-iot`) sempre ativa | A página do celular funciona sem o roteador; sem roteador não há SNTP nem MQTT, e o S3 entra em falha segura |
| Barreira envia o mesmo quadro à porta e ao gateway | A porta decide a passagem sem depender do gateway |
| Cada tipo de quadro LoRa só vale da sua origem | As três placas têm a mesma chave; sem a checagem, o nó da barreira poderia mandar ABRIR |
