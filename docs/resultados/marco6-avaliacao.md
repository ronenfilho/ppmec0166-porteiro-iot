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
| **COCO** (com pessoas + vazias) | 230 / 584 | 0,95 | 0,25 | 0,39 | 1,90 | −1,89 | 39% | 67% |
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
