# Protocolo de experimentos — servidor central

Experimentos da etapa 0 do backlog da entrega: cadastro no servidor, embeddings gerados fora do porteiro e sincronização por MQTT. Complementam a avaliação do [marco 6](resultados/marco6-avaliacao.md) e reaproveitam o seu protocolo de conjunto aberto.

**Configuração comum a todos os experimentos**

| Item | Valor |
|---|---|
| Placa de referência | ESP32-S3 N16R8, firmware do porteiro, ESP-DL 3.3.13, MSR+MNP + `human_face_feat_mfn_s8_v1` |
| Servidor | Linux 24/7 (`decode-OptiPlex-7010`): Intel Core i3-3240 a 3,4 GHz (2 núcleos e 4 threads, AVX sem AVX2), 19 GB de RAM, Ubuntu 24.04. Tem pouco disco livre: cerca de 3 GB |
| Dados | LFW com o reencode da página do celular (≤ 640 px, JPEG q85). Referência da placa: `placa_mbf_parcial.jsonl` (extração de 22/out, canal `EMB?`) |
| Conjunto aberto | Galeria com a 1ª foto, em ordem alfabética, de cada identidade com ≥ 2 fotos (1.657). Sondas genuínas: as demais fotos (7.389). Sondas impostoras: identidades com 1 foto (4.034) |
| Limiar | 0,50, o padrão do porteiro |

## X1. Equivalência do embedding: servidor × placa

**Pergunta.** O cadastro feito no servidor produz o mesmo embedding que o porteiro produziria com a mesma foto?

**Por que importa.** Com a galeria gerada fora da placa, qualquer diferença vira erro de reconhecimento: o morador não é reconhecido, ou um estranho é aceito.

### Abordagens

| Id | Abordagem | Hipótese | Situação |
|---|---|---|---|
| **A0** | **Simulador em PyTorch** dos `.espdl` do firmware, com o pipeline portado do ESP-DL (`servidor/s1/`) | Equivalente na decisão, não bit a bit | ✅ Feito em 29/out (ver resultados) |
| **A0+** | A0 refinado: arredondamento igual ao `dl/base` do ESP-DL, mais os pontos do MNP devolvidos pela placa, para separar o detector do decodificador de JPEG | Fecha a maior parte da diferença que resta | A fazer |
| **A1** | **ESP32-S3 dedicado, ligado por USB ao servidor**, como coprocessador de extração (canal `EMB?`) | Bit a bit por construção: mesmo chip, binário e bibliotecas | ⏹️ **Descartado** (30/out): não haverá uma segunda placa. O servidor usa o A0 com ONNX Runtime (P4) |
| **A2** | **QEMU da Espressif emulando o ESP32-S3**, rodando o mesmo binário de extração no servidor | Bit a bit, se o QEMU emular as instruções vetoriais (PIE) do S3 e a PSRAM | ❌ **Reprovado** (30/out): nenhuma das 30 fotos saiu bit a bit, e o cosseno mediano com a placa foi de 0,07. O erro já aparece na detecção, com caixas e pontos dezenas de pixels fora (ver nota) |
| **A3** | **ESP-DL compilado para Linux** | — | ❌ **Inviável** (29/out): o carregador de modelos (`fbs_loader/lib/<chip>/libfbs_model.a`) e o decodificador de JPEG (`esp_new_jpeg/lib/<chip>/`) só existem como bibliotecas fechadas para os chips da Espressif. Só o código aritmético (`dl/base`) é aberto e entra no A0+ |

**Notas de execução**

- **A2 (QEMU):** QEMU `esp_develop_9.2.2_20260417` (o pacote `qemu-xtensa` do ESP-IDF), máquina `esp32s3`.
  - Firmware `firmware/qemu-extrator/`: mesmo `sdkconfig` e mesmas versões de componentes do porteiro (esp-dl fixado em 3.3.13). Faz o mesmo caminho do `EMB?`: `sw_decode_jpeg` → `HumanFaceDetect` → `HumanFaceFeat`.
  - Script: `servidor/a2_qemu/a2_qemu.py`.
  - **Ajustes para rodar, que não mudam o cálculo:**
    - PSRAM emulada de 8 MB (`-m 8M`). Com 32 MB, o espaço de endereços virtuais acaba e a tabela de partições não carrega.
    - Partição de fotos abaixo de 8 MB.
    - Flash em DIO: no modo QIO, o `esp_partition_read` emulado devolve os dados deslocados 2 bytes.
  - **Resultado:**
    - O binário roda: o boot e a PSRAM octal funcionam, e o tempo é de 2,2 s por foto num Mac M-series.
    - A saída diverge da placa já no detector (caixas e pontos), então o erro está na aritmética emulada, não só no decodificador de JPEG.
    - Causa provável: emulação incorreta das instruções vetoriais do S3 (`ee.*`), que o ESP-DL usa nas convoluções int8. O binário do QEMU tem os mnemônicos, mas a semântica de saturação e arredondamento não confere.
    - O `esp_timer` emulado marca 2,3 s por foto, contra cerca de 0,3 s na placa: o QEMU também não é fiel no tempo.
- **A0 × ONNX QDQ (achado do X2):** o executor int8 em PyTorch e o grafo QDQ no ONNX Runtime fazem a mesma conta, mas divergem em parte dos valores por **empate no arredondamento**.
  - Os tensores são diádicos, então os empates em x,5 são frequentes, e a ordem das somas em float decide o lado.
  - O ESP faz a conta em inteiros, com regra própria de arredondamento. É isso que o A0+ precisa reproduzir para tentar a igualdade bit a bit.

### Métricas

1. **Igualdade bit a bit** (A1 e A2): fração de fotos com embedding idêntico ao da placa, ou seja, Δ = 0 em todos os 512 valores int8 de saída.
2. **Cosseno por foto** contra a placa: mediana, p05, mínimo e fração ≥ 0,999.
3. **Funcional**, no conjunto aberto: galeria gerada pela abordagem e sondas geradas pela placa. Mede DIR e FPIR no limiar 0,50 e compara com a galeria gerada pela própria placa. Também mede a concordância das decisões: mesmo id aceito, ou recusa nos dois casos.
4. **Custo:** tempo por foto, hardware extra, disponibilidade (depende do porteiro?) e esforço de manutenção.

### Critérios

- **Equivalência exata:** igualdade bit a bit em 100% das fotos. É o que se espera do A1 e do A2.
- **Equivalência funcional:** DIR e FPIR dentro do IC 95% da galeria da placa, e concordância de decisões ≥ 95%. É o mínimo para o servidor gerar a galeria.
- O critério original do S1, "cosseno ≥ 0,95 por foto", foi **descartado**. Mesmo com a emulação int8 fiel (int8 contra float dá cosseno de 0,99), um deslocamento de ±1 px nos pontos do rosto já leva o cosseno a 0,947. O critério mede o ruído natural do detector, não a compatibilidade.

### Amostras

- **Bit a bit e cosseno:** 200 fotos sorteadas com semente 0. As mesmas fotos em todas as abordagens.
- **Funcional:** o conjunto aberto completo.

### Resultados

| Id | Bit a bit | Cosseno mediano (p05) | DIR / FPIR, galeria da abordagem | DIR / FPIR, galeria da placa | Decisões iguais | Tempo por foto |
|---|---|---|---|---|---|---|
| A0 | não | 0,928 (0,874) | 0,794 / 0,22% | 0,788 / 0,25% | 96,2% (genuínas 94,1%) | 0,09 s (CPU do servidor) |
| A0+ | | | | | | |
| A1 | descartado (sem 2ª placa) | | | | | |
| A2 | 0 de 30 | 0,07 (mín −0,10) | não medido (reprovado) | — | — | 2,2 s (QEMU no Mac) |

## X2. Melhor forma de processar no servidor

**Pergunta.** Qual forma de execução no servidor dá o melhor equilíbrio entre fidelidade à placa, latência de um cadastro, vazão para regerar a base inteira e recursos consumidos?

**Por que importa.** Há dois usos com exigências diferentes:
- o cadastro web, que é uma foto por vez e precisa de pouca latência;
- a regeração em lote de todos os embeddings, necessária quando o modelo ou o quantizador mudar (campo `versao_modelo`), que precisa de vazão.

### Variantes

| Id | Execução | Observação |
|---|---|---|
| P1 | PyTorch na CPU, int8 emulado (re-quantiza cada tensor), uma foto por vez | É a implementação atual do A0 |
| P2 | P1 em lote (N fotos por chamada) | Mede o ganho de vazão |
| P3 | PyTorch na CPU, float (pesos desquantizados, sem re-quantizar) | Mais simples e um pouco menos fiel (cosseno de 0,99 contra o int8) |
| P4 | ONNX Runtime, grafo float exportado do `.espdl` | Instalação menor que a do PyTorch, o que importa com o disco quase cheio |
| P5 | ONNX Runtime com o grafo QDQ int8 (expoentes do `.espdl` como escalas de potência de 2) | Pode ficar lento: a CPU não tem AVX2 nem VNNI |
| P4L | P4 em lote (32 fotos por chamada da rede) | Para regerar a base |
| P6 | A1: S3 dedicado por USB | Inclui o tempo de transferência do JPEG |
| P7 | A2: QEMU | Inclui o tempo de emulação |

### Métricas

- **Latência de um cadastro:** p50 e p95 de 200 fotos, medidos de ponta a ponta (JPEG → embedding) e separados por etapa (decodificação, detecção, alinhamento e rede).
- **Vazão em lote:** fotos por segundo para regerar 1.657 cadastros, com 1 e 4 threads.
- **Recursos:** pico de RAM, CPU média e espaço da instalação em disco.
- **Fidelidade:** as métricas do X1 (cosseno contra a placa e concordância de decisões).

### Critérios de escolha

1. Fidelidade funcional, como no X1. Variante que não passa fica fora.
2. Latência p95 de um cadastro abaixo de 2 s, para o cadastro web parecer imediato.
3. Regerar a base de 1.657 cadastros em menos de 10 min.
4. Menor instalação e menos dependências.

### Resultados

| Id | Cadastro p50 / p95 | Lote (fotos/s) | RAM | Instalação | Cosseno contra a placa | Decisões iguais |
|---|---|---|---|---|---|---|
Rodada de 30/out no servidor: 4 threads, galeria completa do conjunto aberto (≈ 1.660 cadastros) e sondas da placa. Dados brutos: [`resultados/servidor/x2_20261030.json`](resultados/servidor/x2_20261030.json).

| Id | Cadastro p50 / p95 | Detecção / rede (p50) | Galeria inteira (fotos/s) | Pico de RAM | Cosseno contra a placa | DIR / FPIR (placa: 0,788 / 0,25%) | Decisões iguais (genuínas) |
|---|---|---|---|---|---|---|---|
| P1 PyTorch int8 | 94 / 157 ms | 21 / 68 ms | 187 s (8,9) | 429 MB | 0,928 | 0,794 / 0,22% | 96,2% (94,1%) |
| P2 PyTorch int8 em lote | 78 / 107 ms | 22 / 50 ms | 138 s (12,1) | 1.194 MB | 0,928 | 0,794 / 0,22% | 96,2% (94,1%) |
| P3 PyTorch float | 56 / 113 ms | 15 / 38 ms | 118 s (14,1) | 430 MB | 0,933 | 0,802 / 0,27% | 96,0% (93,9%) |
| **P4 ONNX float** | **33 / 74 ms** | 4 / 27 ms | 66 s (25,4) | 456 MB | 0,933 | 0,802 / 0,27% | 96,0% (93,9%) |
| **P4L ONNX float em lote** | 23 / 40 ms | 4 / 17 ms | **47 s (35,6)** | 672 MB | 0,933 | 0,802 / 0,27% | 96,0% (93,9%) |
| P5 ONNX QDQ int8 | 44 / 80 ms | 8 / 33 ms | 82 s (20,3) | 461 MB | 0,920 | 0,781 / 0,22% | 96,2% (94,2%) |
| P6 (A1, S3 por USB) | ≈ 0,3 s por foto na placa (marco 6), mais a transferência | | | | bit a bit | | |
| P7 (A2, QEMU) | 2,2 s | | | | reprovado | | |

Instalação no servidor: torch 809 MB, onnxruntime 68 MB e onnx 31 MB.

**Conclusões do X2**

1. **A fidelidade não decide.** Todas as variantes ficam equivalentes à galeria da placa: DIR e FPIR dentro de ±1,5 ponto e cerca de 96% de decisões iguais. A emulação int8 não aproxima mais da placa do que o float (cosseno de 0,928 contra 0,933). O que separa servidor e placa é o detector e o JPEG (X1), não a aritmética da rede.
2. **Escolha: ONNX Runtime float (P4)** no cadastro web e **P4L** para regerar a base.
   - É 3× mais rápido que a implementação atual (P1).
   - Regera os cerca de 1.660 cadastros em 47 s.
   - Atende com folga os critérios: p95 de 74 ms (limite de 2 s) e 47 s (limite de 10 min).
3. **O lote só compensa na regeração.** Com PyTorch em lote, a RAM quase triplica para um ganho de 35%.
4. **Pendência de instalação:** o P4 ainda importa o torch para montar os tensores e desfazer o layout dos filtros. Exportar os `.onnx` uma vez e rodar o pipeline em numpy reduz a instalação de cerca de 0,9 GB para cerca de 0,1 GB, o que importa com o disco do servidor quase cheio.

## Reprodutibilidade

- **Código:**
  - `servidor/s1/`: A0 e P1;
  - os novos scripts entram em `servidor/` com o id do experimento no nome.
- **Resultados brutos:** em `docs/resultados/servidor/`, um JSON por execução, com a data, o commit e a semente.
- **Dados biométricos:** LFW, base pública. Ficam no servidor em `~/Workspace/porteiro-iot/dados/`, fora do Git.
