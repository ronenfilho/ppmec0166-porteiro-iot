# Segurança da comunicação: LoRa e MQTT

Atualizado em 05/nov/2026. Cobre os dois enlaces dos dispositivos:

- **LoRa**, entre o porteiro (ESP32-S3, gateway), o nó da porta (ESP32 DevKit + shield T-Higrow) e o nó da barreira (ESP32-C3 + shield T-Higrow);
- **MQTT**, entre o S3 e o broker Mosquitto do servidor central.

## Modelo de ameaça

| Atacante | Pode | Objetivo |
|---|---|---|
| **No ar, perto da porta** (rádio SDR ou outro LoRa a 915 MHz) | escutar, gravar, retransmitir, forjar e bloquear quadros LoRa | abrir a porta sem ser reconhecido; descobrir quem entrou |
| **Na rede local ou no caminho até o broker** | escutar e alterar o tráfego TCP | ler embeddings e fotos; mandar `ABRIR`; cadastrar alguém |
| **Com acesso físico a uma placa** | ler a flash | extrair a chave LoRa e as credenciais MQTT |

Fora do escopo: comprometimento do próprio servidor central e bloqueio de rádio (*jamming*). O bloqueio impede abrir, mas não abre a porta.

## Enlace LoRa (`firmware/componentes/porteiro_lora/enlace.c`)

| Proteção | Como | Contra |
|---|---|---|
| **Cifragem e autenticação** | AES-128-GCM, chave pré-compartilhada (`LORA_CHAVE`), tag de 8 B. O cabeçalho (versão, tipo, origem e contador) entra como dado autenticado. | Leitura do conteúdo, quadros forjados, adulterados ou de outra rede |
| **Nonce único** | origem + contador. Cada origem só envia contadores crescentes, e o contador é reservado na NVS em blocos de 64, então nunca se repete, nem depois de um reinício. | Reuso de nonce, que quebraria o GCM |
| **Anti-repetição** | quem recebe só aceita contador maior que o último daquela origem. O nó da porta grava na NVS o último ABRIR aceito **antes** de acionar. | Gravar um ABRIR e retransmitir depois |
| **Anti-repetição do RFID no S3** *(novo, nov/2026)* | o S3 grava na NVS o contador da última leitura de tag aceita | Gravar a leitura de uma tag autorizada e retransmitir **depois de um reinício do S3**. Antes da correção, o S3 começava com o último contador da porta igual a 0 e aceitava a leitura antiga, decidia "liberado" e mandava ABRIR. |
| **Recência do ABRIR (eco)** *(novo, nov/2026)* | o ABRIR leva o último contador da porta que o S3 recebeu. A porta só aciona se esse eco estiver entre os seus **4 quadros mais recentes**: STATUS a cada 30 s, mais ACK e RFID. Com eco velho, responde `ECO_ANTIGO`, e o S3 remonta o ABRIR uma vez. | **ABRIR retido:** gravado com o rádio da porta bloqueado e entregue horas depois. O contador nunca foi usado, então só o anti-repetição o aceitaria. Com o eco, a janela cai para cerca de 1–2 minutos. |
| **Origem conferida por tipo** *(novo, nov/2026)* | as três placas têm a mesma chave. A porta só aceita ABRIR, NEGAR e MODO do porteiro e BARREIRA da barreira; o S3 só aceita STATUS, ACK e RFID da porta e BARREIRA da barreira | Um nó comprometido (por exemplo, a barreira, que fica no batente, mais exposta) mandar ABRIR ou forjar uma leitura de tag |
| **Versão do quadro** | byte de versão `0xA8` (v2). Quadros da v1 (`0xA7`) são descartados. | Mistura de firmwares antigos e novos |

**Teste na placa (04/nov/2026, pela bancada USB, opcode `A`):**

| Caso | Resultado |
|---|---|
| ABRIR logo após reiniciar o S3 (eco 0) | Porta: `ABRIR #2926 recusado: eco antigo`. O S3 remontou como #2927, a porta abriu e confirmou. **255 ms** no total. |
| ABRIR seguinte | #2928 aceito direto, **135 ms**, sem retransmissão |
| Quadros de outro transmissor LoRa próximo (67 B) | Recusados na autenticação, nas placas do porteiro |

## Enlace MQTT (`firmware/s3-porteiro/main/sinc_mqtt.cpp` e broker no servidor)

| Proteção | Como |
|---|---|
| **TLS 1.2** na porta 8883 | CA própria; o S3 valida o certificado do broker pela CA embutida (`mqtt_ca`), inclusive o nome |
| **Sem acesso anônimo** | usuário e senha por dispositivo, trafegando dentro do TLS |
| **ACL por tópico** | cada usuário só lê e publica os seus tópicos (tabela em `servidor/README.md`). O S3 não publica `porteiro/porta/comando`; só a central publica. |
| **1883 só em 127.0.0.1** | serviços locais do servidor; nada sem TLS sai da máquina |
| **ABRIR retido ignorado** | o S3 descarta `porteiro/porta/comando` com a flag *retain*, para não abrir a porta ao reconectar |
| **Sessão limpa** | o S3 conecta com sessão limpa (padrão do esp-mqtt), então o broker não guarda ABRIR para entregar depois de uma queda |
| **LWT** | `porteiro/porteiro-s3/status` vira `offline` se o S3 cair, e o servidor vê a falha |

## Riscos que continuam (e por quê)

| Risco | Situação | Mitigação possível |
|---|---|---|
| **Chave LoRa e senha MQTT legíveis na flash** | `secrets.h` é compilado no firmware, sem *flash encryption* | Habilitar *flash encryption* e *NVS encryption* do ESP32. **Não foi habilitado porque queima eFuses de forma irreversível**; fica como decisão do Ronen. |
| **Chave LoRa única e fixa** | a mesma chave nas três placas, sem rotação; a checagem de origem limita o que cada nó consegue fazer, mas quem extrai a chave de uma placa pode se passar por qualquer origem | Para mais nós: chave por nó, derivada de uma chave mestra, e troca de chave com o campo de versão |
| **UID de tag MIFARE clonável** | o RC522 lê só o UID, que pode ser copiado para outra tag | Cartões com autenticação criptográfica (MIFARE DESFire) ou PIN além da tag |
| **Credencial MQTT por senha** | senha por dispositivo dentro do TLS | TLS mútuo (certificado de cliente por placa) no lugar da senha |
| **`ABRIR` do MQTT sem validade** | o comando `ABRIR` publicado pela central não carrega horário, embora o S3 já tenha relógio por SNTP | Sessão limpa e TLS já impedem repetição e entrega tardia; um horário no comando com validade de poucos segundos fecharia o caso de broker comprometido |
| **Tag de GCM de 8 B** | 64 bits de autenticação | Adequado ao volume de quadros de uma porta. Para muito tráfego, 12–16 B. |

## Operação

- **As três placas precisam de firmware da mesma versão do enlace**: ao mudar o formato, gravar o S3, o nó da porta e o nó da barreira juntos.
- **Apagou a NVS de uma placa** (`erase_flash`)? Apague a das outras também. Senão o contador recomeça e o outro lado recusa os quadros como repetição.
- **Trocar a chave LoRa:** gerar 32 dígitos hexadecimais aleatórios (`openssl rand -hex 16`), pôr em `LORA_CHAVE` nos três `secrets.h`, gravar as três placas e apagar a NVS de todas.
