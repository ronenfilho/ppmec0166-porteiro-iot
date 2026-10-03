# Marco 1 — PSRAM e exemplo ESP-DL na placa (03/out/2026)

**Resultado: aprovado.** A PSRAM octal de 8 MB funciona e o pipeline de reconhecimento facial roda no N16R8 com ESP-IDF v5.5.1.

## Placa

| Item | Valor (via `esptool flash_id` e log de boot) |
|---|---|
| Chip | ESP32-S3 (QFN56) rev v0.2 |
| PSRAM | 8 MB octal embutida (AP, geração 3, 3 V), 80 MHz, teste de memória OK |
| Flash | 16 MB, quad |
| USB | USB-Serial/JTAG. **O reset automático funcionou** pelo esptool/RTS, sem precisar de BOOT+RST manual. |
| CPU | 240 MHz, dual-core |

## Teste

Exemplo `human_face_recognition` do ESP-DL 3.3.13: cadastra `bill1`, `bill2` e `musk1` e reconhece `musk2`. São JPEGs de 300×300 embutidos no firmware.

- **Saída:** `id: 3, sim: 0.797307`. O `musk2` foi reconhecido como `musk1` (id 3), com similaridade bem acima do limiar padrão de 0,5. ✅
- **Repetibilidade:** dois boots deram tempos idênticos (diferença ≤ 0,1 ms em todas as etapas), coerente com execução determinística sem concorrência.

## Latência por etapa

| Etapa | Tempo |
|---|---|
| Decodificar JPEG 300×300 (`sw_decode_jpeg`) | 22–28 ms |
| Detectar rosto (MSR+MNP), 1ª execução | 109 ms (inclui carga preguiçosa do modelo) |
| Detectar rosto, execuções seguintes | **41,1 ms** |
| Reconhecer (embedding MFN + busca na base) | **252,4 ms** |
| Cadastrar (embedding + gravação na base FAT) | 430–550 ms |

**Consulta completa estimada** (decodificar + detectar + reconhecer, 1 rosto): **~0,32 s** com imagem de 300×300. Para 640 px no lado maior, que tem ~3,4× os pixels, a decodificação deve subir para ~75 ms (estimativa a confirmar no marco 3).

## Memória

| Momento | RAM interna livre (mín.) | PSRAM livre |
|---|---|---|
| Boot | 293 KB | 4.555 KB |
| Objetos dos modelos criados | 291 KB (282) | 3.471 KB |
| Após cadastrar 3 e reconhecer 1 | 256 KB (206) | **2.292 KB** |

### Achado: só 4,5 MB de PSRAM ficam para o heap

Com `CONFIG_SPIRAM_XIP_FROM_PSRAM=y`, herdado do exemplo, o código e os dados somente-leitura são copiados para a PSRAM no boot, e eles incluem os modelos embutidos. Por isso o heap começa com só 4,5 MB dos 8 MB. O log também avisa que os modelos `.fbs` são copiados de novo para a PSRAM ao carregar.

Depois da inferência sobram **~2,3 MB**. Isso tem de acomodar o modelo de contagem de pessoas, os buffers do webserver (JPEG ≤ 256 KB e RGB de 640×480 ≈ 900 KB) e o Wi-Fi.

**Ação para o marco 2:** medir com `CONFIG_SPIRAM_XIP_FROM_PSRAM` desligado. A hipótese é liberar ~3 MB de heap, ao custo de alguma latência porque os pesos passam a ser lidos da flash. Escolher a configuração pelos números medidos.

Log completo do boot: [marco1-boot.txt](marco1-boot.txt).
