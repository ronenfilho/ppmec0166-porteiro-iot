# Marco 6 — Avaliação com bases públicas (03/out/2026)

Bateria rodada contra o porteiro real (ESP32-S3 N16R8, firmware do marco 3) pela LAN, com os scripts de [`tools/avaliacao/`](../../tools/avaliacao/). Cada imagem passa pelo mesmo preparo da página do celular: ≤ 640 px no maior lado, JPEG q85. Nenhuma biometria de voluntários foi coletada: só bases públicas.

Dados brutos e resumos: [`avaliacao/`](avaliacao/).

| Base | Uso | Referência |
|---|---|---|
| **LFW**: 5.749 identidades, 13.233 fotos | Reconhecimento facial e capacidade | Huang et al., 2007 (espelho figshare do scikit-learn; o site oficial estava fora do ar) |
| **Penn-Fudan Pedestrian**: 170 imagens, 423 pedestres | Contagem (cena urbana, pedestres em pé) | Wang et al., 2007 |
| **COCO val2017**: 200 imagens com pessoas + 30 sem pessoas (semente 2026), 584 pessoas | Contagem (cenas variadas) e falsos positivos | Lin et al., 2014 |

## 1. Reconhecimento facial e capacidade da base (LFW)

**Protocolo: identificação em conjunto aberto**, o cenário real do porteiro, onde aparece gente não cadastrada.

- **Galeria:** 1 foto de cada identidade com ≥ 2 fotos, em ordem aleatória fixa, crescendo até a flash recusar.
- **Sondas genuínas:** outra foto de identidades cadastradas, até 100 por ponto.
- **Sondas impostoras:** 100 identidades com 1 única foto no LFW, nunca cadastradas.
- **Métricas:**
  - **DIR(t):** fração de genuínas com top-1 correto e similaridade ≥ t.
  - **FPIR(t):** fração de impostoras com similaridade ≥ t, ou seja, o falso aceite.
  - **Rank-1:** acerto em conjunto fechado, sem limiar.

### 1.1 Capacidade: 479 cadastros

| Item | Resultado |
|---|---|
| **Cadastros até a flash recusar** | **479** (estimativa prévia: ~480) |
| Gargalo | Partição `storage` FAT de **1 MB**: cada cadastro ocupa 2.050 B (2 B de id + 512 floats) mais a sobrecarga do FAT e do wear-leveling |
| PSRAM consumida por cadastro | ~**2,0 KB** (4.670 → 3.918 KB livres de N=25 a N=400) |
| PSRAM livre com 400 cadastros | 3.918 KB |
| Cadastros recusados | 14 de 493 (2,8%): 11 com "mais de um rosto na foto" e 3 com "nenhum rosto" |

**A capacidade é limitada pela partição, não pelo hardware.** A flash tem 16 MB e só ~8 MB estão em uso: o app ocupa 4,6 MB de uma partição de 7 MB, e o storage ocupa 1 MB. Aumentando a `storage` para 4 MB, a base comportaria ~1.900 cadastros. Aí o limite passa a ser a PSRAM: 3,9 MB livres ÷ 2 KB ≈ 1.900.

### 1.2 Latência × tamanho da base

| N cadastros | Reconhecer, por rosto (mediana) | Requisição completa, rede + S3 (mediana) |
|---|---|---|
| 10 | 254 ms | 526 ms |
| 100 | 256 ms | 529 ms |
| 200 | 258 ms | 529 ms |
| 400 | **263 ms** | 543 ms |

A busca exaustiva de cosseno custa ~**0,023 ms por cadastro**: +9 ms de N=10 a N=400. O tempo é dominado pela rede MobileFaceNet (~254 ms), e não pela busca. Extrapolando, com ~1.900 cadastros o reconhecimento ficaria em ~300 ms (estimativa).

### 1.3 Qualidade × limiar × N

DIR / FPIR em cada limiar (100 genuínas e 100 impostoras por ponto; em N=10, 25 e 50 as genuínas são só N):

| N | Rank-1 | t=0,30 | t=0,35 | **t=0,40** | t=0,45 | t=0,50 (padrão atual) |
|---|---|---|---|---|---|---|
| 10 | 1,00 | 0,80 / 0,01 | 0,80 / 0,00 | **0,80 / 0,00** | 0,80 / 0,00 | 0,60 / 0,00 |
| 25 | 1,00 | 0,92 / 0,03 | 0,88 / 0,00 | **0,84 / 0,00** | 0,76 / 0,00 | 0,64 / 0,00 |
| 50 | 0,98 | 0,94 / 0,09 | 0,92 / 0,00 | **0,90 / 0,00** | 0,84 / 0,00 | 0,76 / 0,00 |
| 100 | 0,98 | 0,96 / 0,12 | 0,95 / 0,00 | **0,93 / 0,00** | 0,88 / 0,00 | 0,82 / 0,00 |
| 200 | 0,95 | 0,94 / 0,26 | 0,92 / 0,01 | **0,90 / 0,00** | 0,85 / 0,00 | 0,79 / 0,00 |
| 300 | 0,97 | 0,96 / 0,42 | 0,93 / 0,05 | **0,93 / 0,00** | 0,89 / 0,00 | 0,84 / 0,00 |
| 400 | 1,00 | 0,99 / 0,48 | 0,98 / 0,08 | **0,96 / 0,01** | 0,93 / 0,01 | 0,88 / 0,01 |

Com N=400, distribuições de similaridade do top-1:
- **Genuínas corretas:** mediana 0,63, p10 0,49, mínimo 0,26. Nenhuma genuína teve top-1 errado.
- **Impostoras:** mediana 0,30, p99 0,38, máximo 0,56.
- **Detecção de rosto:** 100% das sondas.

**Leituras:**

1. **O limiar padrão de 0,5 é conservador demais para fotos não controladas.** Ele rejeita 12–40% das pessoas cadastradas. **t = 0,40** dá **DIR 0,90–0,96 com FPIR ≤ 1%** em toda a faixa de N=50 a 400. É o ponto de operação recomendado.
2. **Limiar baixo não escala.** Com t=0,30, o falso aceite sobe de 1% (N=10) para **48%** (N=400). Cada cadastro novo é mais uma chance de um impostor achar "alguém parecido". É o efeito central da busca 1:N em larga escala, tema da dissertação, observável aqui em miniatura. O limiar precisa subir com N.
3. **O erro dominante é rejeição, não confusão.** O rank-1 fica em 0,95–1,00: quando o porteiro identifica alguém, quase sempre acerta. As falhas vêm de genuínas abaixo do limiar, por pose, luz e idade diferentes entre as duas fotos do LFW.
4. **Em uso real, cadastrar várias fotos por pessoa melhora o resultado.** Aqui foi 1 foto por identidade, o pior caso. No teste com o iPhone, com 3–4 fotos por pessoa, a similaridade intra-pessoa ficou em 0,76–0,87 e a entre-pessoas em −0,01 a 0,15 (lida da base extraída da flash).

**Limitações estatísticas:** 100 sondas por classe dão uma margem de ±3 a ±5 pontos percentuais no DIR. FPIR de 1% equivale a 1 impostor. Em N=10 e N=25 há só 10 e 25 genuínas. Para números mais firmes: mais impostoras (o LFW tem 4.069) e a curva de verificação completa do LFW (6.000 pares).

## 2. Contagem de pessoas

Casamento guloso previsão × verdade com IoU ≥ 0,5. O erro de contagem é *previstas − reais*.

| Base | Imagens / pessoas | Precisão | Recall | F1 | Erro médio (MAE) | Viés | Acerto exato | Acerto ±1 |
|---|---|---|---|---|---|---|---|---|
| **Penn-Fudan** | 170 / 423 | **0,96** | **0,80** | 0,88 | **0,55** | −0,41 | 65% | **89%** |
| **COCO** (com pessoas + vazias) | 230 / 584 | 0,95 | 0,24 | 0,39 | 1,90 | −1,89 | 39% | 67% |
| COCO, só pessoas com altura ≥ 50 px | 230 / 440 | 0,95 | 0,33 | 0,49 | 1,27 | −1,26 | 46% | 77% |

**Recall por altura da pessoa** na imagem enviada (≤ 640 px):

| Altura | Penn-Fudan | COCO |
|---|---|---|
| < 50 px | 0% (4) | 0% (144) |
| 50–100 px | 8% (13) | 6% (110) |
| 100–200 px | 51% (49) | 21% (141) |
| ≥ 200 px | **88%** (357) | **57%** (189) |

- **Falsos positivos:** 1 em 30 imagens COCO sem pessoas. A precisão de ~0,95 se mantém nas duas bases.
- **Latência:** detector em 121 ms (mediana; p95 122 ms). Requisição completa em 430–540 ms (mediana); o p95 de ~1,3 s inclui imagens com vários rostos reconhecidos.

**Leituras:**

1. **O detector é preciso, mas conta a menos.** O viés é sempre negativo. Ele quase não inventa pessoas, mas perde as pequenas.
2. **O fator decisivo é o tamanho da pessoa na foto.** Acima de ~200 px de altura, o recall é de 88% no Penn-Fudan. Abaixo de 100 px é praticamente zero: a rede PICO opera em resolução reduzida e o limiar de score é 0,7.
3. **Adequado ao porteiro, não a multidões.** Num ponto de acesso, as pessoas ficam perto da câmera, como no Penn-Fudan e no teste do iPhone (2/2). Para contar plateias ou cenas abertas, como no COCO, seria preciso entrada em resolução maior ou um limiar de score menor. O limiar de 0,7 está fixo no componente e não foi varrido nesta bateria.

## 3. Recomendações para o firmware

| # | Mudança | Base na evidência |
|---|---|---|
| 1 | Limiar padrão **0,50 → 0,40** (`CONFIG_PORTEIRO_LIMIAR_PADRAO=40`) | DIR +8 a +20 pontos percentuais com FPIR ≤ 1% até N=400 (seção 1.3). **Não aplicado, por decisão do autor:** o limiar segue em 0,50 e prioriza não aceitar desconhecidos. Pode ser ajustado por requisição (`?limiar=`). |
| 2 | Partição `storage` **1 MB → 4 MB** | Capacidade de 479 → ~1.900 cadastros; flash e PSRAM comportam (seção 1.1). **✅ Aplicado em 03/out/2026** (seção 5). |
| 3 | Orientar o cadastro com 3–5 fotos por pessoa (já está na página) | Erro dominante é rejeição; várias fotos aumentam a chance de uma estar próxima |

## 4. Procedimento de segurança da base durante o teste

A bateria de reconhecimento apaga a base. Antes, a partição `storage` (0x6E6000, 1 MB) foi copiada com `esptool read_flash` para `dados/backup/`, fora do git: são embeddings biométricos e ficam só no computador do autor. Os arquivos foram extraídos com o `fatfsparse.py` do ESP-IDF para conferência. Ao final, a partição foi regravada com `write_flash` e a API confirmou os 7 cadastros originais.

## 5. Ampliação da partição de cadastros (aplicada em 03/out/2026)

- `partitions.csv`: `storage` passou de **1 MB para 4 MB**, ainda em `0x6E6000`, terminando em `0xAE6000` de 16 MB. A partição do app não mudou.
- **Migração sem perder a base.** Mudar o tamanho invalida o layout do FAT e do wear-leveling, e o firmware reformataria a partição no boot. Para evitar isso:
  1. Os arquivos extraídos do backup (`face.db`, `nomes.txt`) foram empacotados numa imagem FAT de 4 MB com `wl_fatfsgen.py` do ESP-IDF (setor de 4096 B, nomes longos).
  2. A imagem foi conferida com `fatfsparse.py`: o `face.db` saiu idêntico byte a byte.
  3. A imagem foi gravada **no mesmo `write_flash`** do bootloader, da tabela de partições e do app.
- **Verificação na placa:**
  - `GET /api/cadastros` mostra os 7 cadastros originais.
  - Uma consulta de pessoa não cadastrada saiu como desconhecida (sim 0,156).
  - Cadastro de teste (id 8) → reconhecido (0,798) → excluído: o FAT gerado no computador aceita gravação e exclusão pelo firmware.
- **Capacidade nova estimada em ~1.900 cadastros**, limitada pela PSRAM (~3,9 MB ÷ 2 KB). Essa estimativa **não foi medida**; a bateria de capacidade (`avaliar_reconhecimento.py --max-cadastros 2000`) mediria, mas apaga a base, então exige backup antes.
- Para gravar do zero em outra placa basta `idf.py flash`: o firmware formata a `storage` vazia no primeiro boot.

## 6. Falha da 1ª bateria com 4 MB e diagnóstico (03/out/2026)

**O que aconteceu.** A primeira bateria com partição de 4 MB chegou até N=400. Logo depois, uma consulta ficou sem resposta (timeout de 60 s no cliente) e o teste abortou. Na sequência, a restauração automática relatou um erro do `esptool` (`Packet content transfer stopped`). Mesmo assim, a partição foi conferida com `verify_flash` contra o backup (*digest matched*) e os 7 cadastros originais estavam íntegros.

**Hipóteses descartadas:**
- **FAT pequeno.** O setor de boot da imagem gerada declara 1.012 setores de 4 KB (~4 MB), coerente com a partição.
- **PSRAM.** Havia 3,9 MB livres em N=400, muito acima da reserva de 1,5 MB.

**Reprodução com a serial gravando** (`reconhecimento_resumo_diag.json`). O teste foi até N=600 **sem falha**, então o travamento não se reproduziu e fica registrado como falha intermitente de causa não identificada. Até N=600 a qualidade se manteve: rank-1 0,95–0,96, DIR@0,40 0,90–0,93, FPIR@0,50 ≤ 1%. O reconhecimento foi de 263 ms (N=400) para 268 ms (N=600).

**Achado: vazamento estrutural de RAM interna.**

| N | 25 | 100 | 200 | 300 | 400 | 500 | 600 |
|---|---|---|---|---|---|---|---|
| RAM interna livre (KB) | 95 | 89 | 81 | 73 | 65 | 58 | 51 |

A queda é linear, de **~76 B por cadastro**: são os nós da `std::list` de embeddings da `DataBase` do ESP-DL e do `std::map<int, std::string>` de nomes. Como `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384`, essas alocações pequenas iam para a RAM interna, que também atende a pilha Wi-Fi/lwIP. Extrapolando, a RAM interna se esgotaria por volta de 1.200 cadastros. Isso acontece **antes** da reserva de PSRAM (~1.600), ou seja, a proteção existente não protegeria.

**Correção aplicada:**
1. `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0`: `malloc` comum vai primeiro para a PSRAM. A RAM interna fica para quem pede `MALLOC_CAP_INTERNAL`/DMA, com 32 KB reservados (`SPIRAM_MALLOC_RESERVE_INTERNAL`).
   - **Efeito medido:** RAM interna livre no boot passou de 135 para **162 KB** e se manteve em 162 KB com os modelos carregados.
   - **Latência inalterada** (mediana de 10): consulta com rosto 438 ms (antes 439), cena de rua 236 ms (antes 236).
2. Segunda guarda no cadastro: recusa com HTTP 507 se a RAM interna livre cair abaixo de `CONFIG_PORTEIRO_RESERVA_INTERNA_KB` (40 KB).

A bateria completa foi refeita com a correção (seção 7).

## 7. Bateria completa com partição de 4 MB e correção de memória (03/out/2026)

Firmware com `storage` de 4 MB, `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0` e guardas de reserva: PSRAM 1.536 KB (maior bloco) e RAM interna 40 KB. Mesmo protocolo e mesma semente da seção 1. Dados: `avaliacao/reconhecimento_{resumo,bruto}_4mb.json` e `avaliacao/robustez_{resumo,bruto}.json`. Antes do teste, a base original foi salva com `read_flash`. Ao final, foi restaurada com `write_flash` e conferida com `verify_flash` (*digest matched*, 7 cadastros).

### 7.1 Capacidade: 1.279 cadastros (2,7× a partição de 1 MB)

| Item | 1 MB (seção 1) | **4 MB + correção** |
|---|---|---|
| Cadastros aceitos | 479 | **1.279** |
| O que limitou | flash cheia (FAT de 1 MB) | **guarda de reserva de PSRAM**: maior bloco livre < 1.536 KB, cadastro recusado com HTTP 507, sem travar |
| PSRAM consumida por cadastro | ~2,0 KB | ~2,08 KB (4.593 → 2.144 KB de N=25 a N=1.200) |
| Maior bloco livre de PSRAM em N=1.200 | — | 1.760 KB (fragmentação: o total livre era 2.144 KB) |
| RAM interna livre | caía ~76 B/cadastro (95 → 51 KB até N=600) | **estável em 162 KB** de N=10 a N=1.200 |
| Recusas de cadastro | 14/493 | 22/1.301 (15 com mais de um rosto, 7 sem rosto) |
| Flash | cheia | não foi o limite (FAT de ~4 MB comporta ~1.950) |

A estimativa prévia de ~1.900 cadastros, limitada pela PSRAM total, não se confirmou. O limite real é o **maior bloco contíguo** de PSRAM que precisa sobrar para a imagem da consulta. Os 2 KB de cada cadastro fragmentam o heap e o maior bloco cai mais rápido que o total livre.

### 7.2 Escala: latência e qualidade até N = 1.200

| N | Rank-1 | DIR / FPIR em t=0,40 | DIR / FPIR em t=0,50 | FPIR em t=0,30 | Reconhecer por rosto (mediana) |
|---|---|---|---|---|---|
| 10 | 1,00 | 0,80 / 0,00 | 0,60 / 0,00 | 0,01 | 256 ms |
| 100 | 0,98 | 0,93 / 0,00 | 0,82 / 0,00 | 0,12 | 258 ms |
| 400 | 0,96 | 0,90 / 0,01 | 0,79 / 0,01 | 0,48 | 266 ms |
| 600 | 0,96 | 0,93 / 0,03 | 0,79 / 0,01 | 0,64 | 272 ms |
| 800 | 0,97 | 0,93 / 0,05 | 0,80 / 0,01 | 0,67 | 277 ms |
| 1.000 | 0,91 | 0,86 / 0,06 | 0,71 / 0,01 | 0,74 | 282 ms |
| 1.200 | 0,96 | 0,94 / 0,07 | 0,80 / 0,01 | 0,76 | 288 ms |

(100 sondas genuínas e 100 impostoras por ponto a partir de N=100.)

**Comparação com a seção 1 e variação amostral.**
- **Até N=100 os números são idênticos aos da seção 1.** Nesses pontos, todas as identidades cadastradas viram sonda.
- **A partir de N=200, o sorteio das 100 genuínas é diferente.** O script ganhou o complemento com identidades de foto única, embaralhado antes dos cadastros, e isso consome o gerador aleatório. A galeria é a mesma; só a amostra de sondas muda.
- **A diferença entre as duas execuções mede a variação amostral real.** Em N=400: rank-1 1,00 contra 0,96, DIR@0,50 0,88 contra 0,79, FPIR@0,50 0,01 nas duas. Isso é mais do que os ±3–5 p.p. estimados na seção 1.3: com 100 sondas, diferenças de DIR de até ~10 p.p. entre pontos não devem ser interpretadas como efeito de N. Para a análise de escala, usar uma única execução (esta) em toda a faixa.

**Leituras:**
1. **A latência da busca cresce ~0,027 ms por cadastro**: +32 ms de N=10 a N=1.200. Continua dominada pela MobileFaceNet (~256 ms).
2. **O limiar de 0,40 deixa de ser seguro com bases grandes.** O FPIR sobe de 0% (N ≤ 300) para **7% em N=1.200**. Já **t=0,50 mantém FPIR ≤ 1% em toda a faixa até 1.200**, ao custo de DIR 0,71–0,83. Isso confirma a decisão de manter o limiar padrão em 0,50: a recomendação de 0,40 da seção 3 vale só para bases pequenas: nesta execução, FPIR@0,40 ≤ 1% até N=500.
3. **Com t=0,30, o falso aceite chega a 76%.** É o efeito central da busca 1:N em larga escala: cada cadastro novo é mais uma chance de um impostor ultrapassar o limiar.
4. O ponto N=1.000 (rank-1 0,91) destoa dos vizinhos (0,97 e 0,96). Com 100 sondas, isso é compatível com a variação amostral da seleção de genuínas (ver limitações na seção 1.3).

### 7.3 Robustez a 15 degradações de captura (`tools/avaliacao/avaliar_robustez.py`)

**Protocolo:**
- Galeria de 100 identidades do LFW cadastradas sem degradação.
- 100 sondas genuínas (2ª foto) e 100 impostoras, **ambas degradadas** antes do preparo padrão da página.
- Métricas: taxa de detecção de rosto, rank-1, DIR/FPIR em t=0,40 e t=0,50.

| Degradação | Detecção | Rank-1 | DIR@0,50 | DIR@0,40 | FPIR@0,50 e @0,40 |
|---|---|---|---|---|---|
| **Original** | 0,98 | 0,98 | 0,82 | 0,93 | 0,00 |
| Brilho 40% | 0,97 | 0,97 | 0,64 | 0,89 | 0,00 |
| Brilho 20% (pouca luz) | 0,96 | 0,90 | 0,50 | 0,75 | 0,00 |
| Contraste 50% | 0,99 | 0,99 | 0,76 | 0,93 | 0,00 |
| Desfoque gaussiano r=2 | 0,98 | 0,97 | 0,52 | 0,83 | 0,00 |
| **Desfoque gaussiano r=4** | 0,98 | **0,52** | **0,01** | **0,08** | 0,00 |
| JPEG q=20 | 0,99 | 0,99 | 0,69 | 0,91 | 0,00 |
| JPEG q=10 | 0,99 | 0,98 | 0,56 | 0,82 | 0,00 |
| Ruído gaussiano σ=15 | 0,99 | 0,99 | 0,59 | 0,81 | 0,00 |
| Imagem 160 px | 0,99 | 0,99 | 0,73 | 0,93 | 0,00 |
| Imagem 120 px | 0,99 | 0,98 | 0,65 | 0,89 | 0,00 |
| **Imagem 80 px** | 0,99 | 0,94 | **0,22** | 0,59 | 0,00 |
| Rotação 15° | 0,98 | 0,98 | 0,76 | 0,92 | 0,00 |
| Rotação 30° | 0,84 | 0,82 | 0,65 | 0,77 | 0,00 |
| **Oclusão dos olhos** (faixa) | 0,75 | **0,41** | **0,05** | 0,12 | 0,00 |
| **Oclusão boca/nariz** ("máscara") | **0,33** | **0,24** | **0,06** | 0,14 | 0,00 |

**Leituras:**
1. **As degradações nunca geraram falso aceite** (FPIR = 0 em todas). Elas só reduzem a similaridade, então o porteiro **falha de forma segura**: recusa, não confunde. Mesmo assim, 100 impostoras só detectam FPIR a partir de 1%.
2. **Tolerado** (DIR@0,40 ≥ 0,89): contraste baixo, rotação de 15°, JPEG q=20, rosto em imagem de 120–160 px e brilho de 40%. O alinhamento por 5 pontos absorve inclinações moderadas.
3. **Degradação gradual**, que a captura deve evitar: pouca luz (20%), desfoque leve, ruído e JPEG q=10 derrubam o DIR@0,50 para 0,50–0,59.
4. **Falha**: desfoque forte (r=4) e rosto muito pequeno (80 px) destroem o embedding; o rosto ainda é detectado, mas não reconhecido. **Oclusão** de olhos ou de boca/nariz derruba primeiro a **detecção** (0,75 e 0,33), porque o detector precisa dos 5 pontos de referência, e depois o reconhecimento. Pessoas de máscara praticamente não são reconhecidas.
5. **Para a captura no celular:** luz frontal, foto parada (sem movimento) e rosto ocupando pelo menos ~120 px de uma imagem de 640 px.

## 8. Contagem em multidão: base Mall (03/out/2026)

**Base:** Mall (Chen, Loy, Gong & Xiang, BMVC 2012).
- Shopping filmado por **câmera fixa elevada**, frames de 640×480 (enviados sem redução, recomprimidos em JPEG q85).
- 13–53 pessoas por frame, anotadas por **ponto na cabeça** (sem caixa).
- Foram avaliados 500 frames (1 a cada 4), porque frames consecutivos são quase idênticos.

**Script e dados:** `tools/avaliacao/avaliar_mall.py`; resultados em `avaliacao/mall_{resumo,bruto}.json`.

**Casamento:** uma caixa prevista acerta uma cabeça se o ponto estiver dentro da caixa, no terço superior. O casamento é guloso, 1:1.

| Métrica | Valor |
|---|---|
| Pessoas anotadas / previstas | 15.586 / 659 |
| Por frame (mediana): anotadas × previstas | **31 × 1** |
| **Recall** (cabeças casadas) | **4,2%** |
| Precisão (caixas casadas com uma cabeça) | 99,1% |
| MAE / viés | 29,9 / −29,9 pessoas por frame |
| Erro relativo médio | 96% |
| Detector de pessoas (mediana / p95) | 122 / 123 ms |
| Requisição completa (mediana / p95) | 446 / 677 ms |

| Densidade (pessoas/frame) | Frames | Recall | MAE |
|---|---|---|---|
| < 25 | 87 | 5,9% | 19,9 |
| 25–35 | 267 | 4,3% | 28,6 |
| 35–45 | 126 | 3,4% | 37,1 |
| ≥ 45 | 20 | 3,8% | 44,8 |

**Leituras:**
1. **O detector colapsa nesta cena, mas sem inventar pessoas** (precisão de 99%). Ele detecta só as pessoas mais próximas da câmera, na parte inferior do quadro: as caixas previstas têm altura mediana de 123 px, mínimo de 66 px.
2. **A densidade não é a causa principal.** O recall é baixo (3–6%) já com menos de 25 pessoas. A inspeção visual dos frames mostra muitas pessoas nítidas e sem oclusão, mas pequenas (estimativa visual de ~60–120 px de altura) e vistas **de cima**. Esse ângulo difere das fotos de pedestres na altura dos olhos, como as do Penn-Fudan.
   - Uma tentativa de estimar a altura em pixels pelo mapa de perspectiva da base (`pMapN`), calibrado pelas caixas detectadas, deu valores inconsistentes (mediana de 324 px num quadro de 480 px) e foi **descartada**.
3. **Delimita o escopo do porteiro.** A contagem embarcada serve para pessoas próximas e de frente para a câmera (ponto de acesso), não para monitorar multidões com câmera elevada. Para esse uso seria preciso um modelo de contagem por densidade (crowd counting) ou um detector treinado para vista elevada. Também caberia testar um limiar de score menor que 0,7, que hoje está fixo no componente.
