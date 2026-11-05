# Comportamento em falha: matriz e testes

Medido em 05/nov/2026, nas placas e no servidor reais. Cada cenário provoca a falha, observa o S3 (`/api/status`), a central (banco) e, quando preciso, o log do nó da porta, desfaz a falha e mede a recuperação.

- Script: [tools/falhas/testar_falhas.py](../tools/falhas/testar_falhas.py), com o auxiliar [tools/falhas/falhas_srv.py](../tools/falhas/falhas_srv.py) no servidor.
- Registro bruto: [docs/resultados/falhas/falhas_20261105_0104.json](resultados/falhas/falhas_20261105_0104.json).
- Montagem: S3 e nó da porta na USB do Mac; nó da barreira (C3) na USB do servidor; placas a cerca de 1 m. A turma tinha horário em vigor, então o modo da sala era 1 (aula) antes de cada cenário.

## Matriz

| # | Falha | Comportamento esperado | Medido | Recuperação medida |
|---|---|---|---|---|
| F1 | **API de feriados fora** (URL inexistente) | O S3 mantém a lista do ano guardada na NVS. O modo da sala não muda. O status publica `ultima_consulta_ok=false` | Falha detectada em **3,0 s**. `feriados.ok` continuou `true` (cache), modo 1 mantido | URL de volta à BrasilAPI: nova consulta com sucesso em **2,8 s** |
| F2 | **API alterada** (cenário do enunciado: hoje vira feriado na API simulada da central) | O S3 consulta a URL nova, trata hoje como feriado, fecha a sala (modo 0) e avisa a porta por LoRa | S3 no modo 0 em **0,4 s** após a troca da URL. A porta informou o modo 0 em **19,9 s**: o modo vai na hora, mas o S3 só fica sabendo do modo aplicado pelo STATUS da porta, que sai a cada 30 s. Isso é um limite superior | URL de volta: S3 no modo 1 em 2,8 s; porta confirmou em 27,3 s (mesmo limite do STATUS) |
| F3 | **Broker MQTT parado** (45 s) | O S3 continua decidindo rosto e tag pela política da flash. LoRa, porta e barreira seguem. A central marca o S3 offline. Eventos e leituras do período não são publicados | Modo 1 mantido, porta online, 2 quadros da barreira recebidos pelo S3 durante a queda. Central: S3 `online=0`; a porta aparece online pelo último status retido | Broker de volta: S3 visto pela central em **14,8 s** e política reenviada (`origem: mqtt`). Primeira leitura da barreira gravada em 31 s, no ciclo de 30 s dela |
| F4 | **Central parada** (40 s) | Broker, S3 e porta seguem. Leituras da barreira do período se perdem, porque `porteiro/porta/sensor` não é retido | S3 e porta sem alteração | Central de volta gravando em **7,5 s**. O período parado ficou sem leituras, como esperado |
| F5 | **Nó da barreira parado** (C3 em modo de gravação, 100 s) | O S3 para de receber BARREIRA. A porta desliga as decisões por presença depois de 90 s (abre e tranca só pelo tempo). O painel mostra "Barreira sem comunicação" depois de 90 s | Nenhum quadro da barreira em 100 s | C3 reiniciado: primeiro quadro no S3 em **3,5 s** |
| F6 | **Nó da porta parado** (EN em nível baixo pela USB) | O S3 marca a porta offline quando o STATUS deixa de chegar. Um ABRIR fica sem resposta | Porta offline no S3 em **82,3 s** (sem STATUS) | Porta solta: online de novo em **2,8 s** |
| F7 | **Porteiro (S3) parado** (modo de gravação, cerca de 2 min) | A porta entra em **modo seguro**: tranca, reforça o servo e pisca o LED vermelho. Continua aceitando um ABRIR válido | Modo seguro aos **120 s** sem quadros do porteiro (112,7 s depois da parada) | S3 reiniciado: na rede em **4,9 s**, com relógio, política da flash e modo 1 em 5,3 s. A porta saiu do modo seguro em **12,2 s** |
| F8 | **Feixe obstruído** (laser desalinhado ou bloqueado) | Cortado por mais de 10 s vira `falha`. A porta não conta passagem e desliga as decisões por presença enquanto durar | Medido em 04/nov: cortes de 16 s e 52 s viraram `falha` aos 10 s, registrados na central e mostrados no painel | Volta a `livre` assim que o feixe chega ao LDR em 2 leituras (cerca de 200 ms) |
| F9 | **S3 reinicia** (relógio ainda não sincronizado) | Até o SNTP: só `livres` entram (motivo `sem_relogio`) e a sala fica no modo 2. Primeiro ABRIR depois do reinício volta como `ECO_ANTIGO` e é remontado | SNTP em cerca de 4,7 s no boot (04/nov). ABRIR recusado por eco antigo e remontado em todas as aberturas logo após reiniciar o S3, com a porta aberta cerca de 140 ms depois | — |

## O que não foi medido

| Falha | Situação | Comportamento esperado (pelo código) |
|---|---|---|
| **Wi-Fi fora** | Exige desligar o roteador; não feito | Equivale a F1 + F3: decisões locais com a política e os feriados guardados. O S3 mantém o AP próprio `porteiro-iot` para a página de captura |
| **Sem política nenhuma** (flash vazia) | Só no teste de host (`test_host`, 40 casos) | Todos negados com `sem_politica`; sala no modo 2 |
| **Interferência ou alcance LoRa** | Só a cerca de 1 m (RSSI −30 a −50 dBm) | ABRIR com até 3 envios; sem ACK, o S3 registra `sem_resposta`. MODO e BARREIRA não têm ACK; a barreira repete cada mudança uma vez |

## Limites encontrados

- **O modo aplicado pela porta só chega ao S3 no STATUS (30 s).** A porta aplica o modo assim que o recebe, mas o painel pode levar até 30 s para mostrar. Basta mandar um STATUS ao mudar de modo, se for preciso.
- **Leituras durante uma queda do broker ou da central se perdem.** É uma escolha: `porteiro/porta/sensor` não é retido, e o S3 descarta a leitura sem conexão. Os eventos de rosto também são descartados sem conexão (`sinc_publicar_consulta`); a decisão de entrada não depende deles. Guardar uma fila curta na PSRAM e reenviar ao reconectar fecharia esse buraco no histórico.
- **A porta aparece "online" na central mesmo com o broker fora**, porque o status dela é o último retido publicado pelo S3. O status do S3 (LWT) é o que indica a queda.
