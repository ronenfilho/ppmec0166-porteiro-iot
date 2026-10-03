# Marco 2 — Contagem de pessoas + reconhecimento facial na mesma placa (03/out/2026)

**Resultado: aprovado.** Os dois modelos (rosto e pessoas) rodam juntos no N16R8. Uma consulta combinada sobre foto de 640×480 leva **234 ms** quando a foto não tem rosto. Com `CONFIG_SPIRAM_XIP_FROM_PSRAM` desligado, sobram **~4,7 MB de PSRAM** com o sistema ocioso.

## Setup

- Firmware de benchmark em [`main/app_main.cpp`](../../firmware/s3-porteiro/main/app_main.cpp). Cada etapa roda 1 vez para aquecer (carga preguiçosa do modelo) e depois **10 repetições**, com mín/mediana/p95/máx.
- Modelos (ESP-DL 3.3.13):
  - `human_face_detect` 0.4.2: detector de rosto MSR+MNP.
  - `human_face_recognition` 0.3.2: embedding MFN + busca por cosseno.
  - `pedestrian_detect` 0.3.2: detector de pessoas PICO, modelo de 435 KB, limiar de score 0,7.
- Imagens embutidas:
  - `bill1`, `bill2`, `musk1`, `musk2`: 300×300.
  - `pedestrian.jpg`: 640×480, cena de rua do exemplo oficial.

## Latência (mediana de 10 execuções, configuração final com XIP desligado)

| Etapa | 1ª execução | Mediana | p95 |
|---|---|---|---|
| Decodificar JPEG 300×300 | 23,9 ms | 23,8 ms | 23,8 ms |
| Decodificar JPEG **640×480** | 77,7 ms | **77,8 ms** | 77,8 ms |
| Detectar rosto (300×300) | 41,7 ms | **41,0 ms** | 41,0 ms |
| Reconhecer rosto (embedding + busca, base com 3) | 252,8 ms | **252,1 ms** | 252,1 ms |
| Detectar pessoas (640×480) | 238,1 ms | **119,9 ms** | 119,9 ms |
| **Combinado 640×480**: decodificar + pessoas + rosto, foto sem rosto frontal | 234,4 ms | **234,4 ms** | 234,4 ms |

- A variação entre repetições é ≤ 0,1 ms: a execução é determinística, porque não há rede nem outras tarefas competindo. Com o webserver e o Wi-Fi ativos (marco 3), a variação deve aparecer.
- **Consulta típica do porteiro**, com 1 rosto numa foto de 640 px: 234 ms + ~252 ms de reconhecimento, **≈ 0,49 s**. É folgado em relação à meta de < 3 s ponta a ponta.

## Qualidade (verificação qualitativa, não é a avaliação final)

- **Rosto:** `musk2` → id 3 (`musk1`), similaridade 0,797. ✅
- **Pessoas:** **3 detectadas** na cena de rua, com scores 0,884, 0,879 e 0,786. São as três pessoas em primeiro plano.
  - **Não detectou** a 4ª pessoa, no plano intermediário (≈ 75 px de altura), nem as pessoas pequenas ao fundo.
  - A cena tem 4 pessoas claramente visíveis, então a contagem saiu 3/4. É a limitação esperada do detector PICO, com entrada reduzida e limiar de 0,7, para pessoas pequenas.
  - Na avaliação do marco 6, varrer o limiar de score (0,3–0,7) e reportar o erro absoluto médio por faixa de tamanho de pessoa.
- **Rosto na cena de rua:** 0 detectados. Coerente com a foto: as pessoas estão de costas ou de perfil, longe.

## Memória: XIP ligado × desligado

Com `CONFIG_SPIRAM_XIP_FROM_PSRAM=y`, herdado do exemplo, o código e o rodata, que incluem os modelos embutidos, são copiados para a PSRAM no boot. Depois, ao carregar, o ESP-DL **copia os modelos de novo** para a PSRAM (aviso `FbsLoader: ... fbs model is copied to PSRAM`). Os pesos ficam duplicados.

| Momento | XIP ligado: PSRAM livre (maior bloco) | XIP desligado: PSRAM livre (maior bloco) |
|---|---|---|
| Boot | 4.036 KB (3.968) | **8.189 KB** (8.064) |
| Rosto: 3 cadastrados (+2 imagens em memória) | 1.665 KB (848) | 4.527 KB (3.648) |
| Dois modelos carregados (+2 imagens em memória) | 1.068 KB (848) | 3.616 KB (3.136) |
| **Ocioso: modelos + base, sem imagem** | 2.232 KB (1.344) | **4.779 KB (3.136)** |

| Latência (mediana) | XIP ligado | XIP desligado | Δ |
|---|---|---|---|
| Detectar rosto | 40,6 ms | 41,0 ms | +1,0% |
| Reconhecer rosto | 251,8 ms | 252,1 ms | +0,1% |
| Detectar pessoas | 119,5 ms | 119,9 ms | +0,3% |
| Combinado 640×480 | 233,2 ms | 234,4 ms | +0,5% |

**Decisão: XIP desligado como padrão** (`sdkconfig.defaults.esp32s3`). O heap livre em PSRAM mais que dobra (2,2 → 4,8 MB ocioso) por menos de 1% de latência. A RAM interna praticamente não muda: ~235 KB livres, mínimo de 179 KB.

### Incidente registrado

Na primeira rodada com XIP ligado, o benchmark manteve 5 imagens decodificadas ao mesmo tempo (~1,9 MB). Com os dois modelos carregados, a PSRAM caiu para 277 KB livres. A decodificação seguinte não conseguiu alocar 900 KB contíguos, abortou e entrou em loop de reboot.

Há duas lições para o firmware do porteiro:

1. **Só uma imagem por requisição em memória**, liberada ao final. A fila de jobs deve ter profundidade 1.
2. **Monitorar o maior bloco livre**, e não só o total. O buffer RGB de 640×480 precisa de 900 KB **contíguos**.

## Orçamento de PSRAM para o marco 3 (estimativa)

| Item | KB |
|---|---|
| Livre ocioso (medido) | 4.779 (maior bloco 3.136) |
| Buffer RGB 640×480 por requisição | −900 |
| Buffer do JPEG recebido (teto de upload) | −256 |
| Pilha Wi-Fi/lwIP + httpd + MQTT em PSRAM (estimativa) | −300 a −600 |
| **Folga** | **≈ 3.000** |

Logs completos: [XIP ligado](marco2-boot-xip.txt) · [XIP desligado](marco2-boot-noxip.txt).
