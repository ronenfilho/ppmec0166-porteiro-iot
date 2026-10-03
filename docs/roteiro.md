# Roteiro

> Datas provisórias: a data de entrega ainda não foi definida.

| # | Marco | Critério de pronto | Status |
|---|---|---|---|
| 0 | Base ESP-DL compilando no IDF 5.5.1 | `idf.py build` ok com target esp32s3, 16 MB, PSRAM octal | ✅ 03/out |
| 1 | PSRAM + exemplo rodando na placa | Boot com `PSRAM inicializada: sim, tamanho: 8192 KB`; `id`/`sim` do musk2 logados; tempos por etapa anotados | ✅ 03/out — [resultados](resultados/marco1.md) |
| 2 | Contagem de pessoas | `pedestrian_detect` sobre imagem embutida; PSRAM com os dois modelos medida; comparar `SPIRAM_XIP_FROM_PSRAM` ligado × desligado | ✅ 03/out — [resultados](resultados/marco2.md) |
| 3 | Webserver + upload | Página com captura, redimensionamento por canvas e POST; resposta JSON combinada | ✅ 03/out — API 17/17 + iPhone 1,0 s ponta a ponta ([resultados](resultados/marco3.md)); falta Android |
| 4 | Cadastro/exclusão via página | Enroll, listagem e DELETE | ✅ 03/out (entrou no marco 3) |
| 5 | Nó WROOM | Assina o MQTT e aciona LCD, LED, buzzer e relé | — |
| 6 | Avaliação | Reconhecimento: LFW (FAR×FRR, top-1) + voluntários com termo. Contagem: ~30 fotos com gabarito. Latência p50/p95, memória | — |
| 7 | Relatório técnico e apresentação | — | — |
