# Bases públicas para validar a CONTAGEM DE PESSOAS do porteiro IoT (ESP32-S3 + pedestrian_detect PICO int8)

Levantamento de 03/out/2026. Os links foram verificados com `curl` (HEAD, ou Range nos bytes 0-99, sem baixar os arquivos inteiros). "206" significa que o servidor aceitou o Range, ou seja, o arquivo está acessível de fato. Os tamanhos vêm do `Content-Length`/`content-range` ou da API do host.

Contexto do porteiro: o caso típico tem de 1 a 10 pessoas numa foto com até 640 px. O ponto fraco já medido é a pessoa com menos de 100 px de altura (recall de 0,25 no COCO). Por isso, bases em 640x480 ou 768x576 com câmera fixa valem mais que as de 1920x1080, que, reduzidas para 640, encolhem as pessoas abaixo desse limiar.

## 1. Tabela-resumo (ranqueada por utilidade para o porteiro)

| # | Base | Cena | Anotação | Tamanho (verificado) | Pronta p/ baixar sem registro? | Licença |
|---|---|---|---|---|---|---|
| 1 | **2DMOT2015 / MOT15** (traz PETS09-S2L1 e TUD-Stadtmitte/Campus) | câmera fixa, praça e calçada, 3 a 10 pessoas, 640x480 e 768x576 | caixa por pessoa por frame (CSV MOT) | 1,31 GB (HTTP 200) | **Sim** | CC BY-NC-SA 3.0 (acadêmico ok) |
| 2 | **ChokePoint** | **porta/portal real** (entrada e saída), câmera fixa acima da porta, 800x600 | olhos por pessoa e frame (XML) → contagem por frame | GT 0,46 MB + sequência avulsa de 144 a 980 MB (HTTP 206) | **Sim** (Zenodo) | CC BY-NC 4.0 |
| 3 | **Mall dataset** | shopping, webcam fixa, **640x480**, 13 a 53 pessoas/frame | ponto na cabeça de cada pessoa + contagem por frame (.mat) | **92 MB** (HTTP 200) | **Sim** | só pesquisa, não comercial |
| 4 | **WiderPerson** (val) | cenas variadas "in the wild", de densa a muito densa, com oclusão | caixa (pedestre / parcialmente visível / ciclista / multidão) | val no HF: 71 MB (206); zip oficial: 1,02 GB (GDrive, 206) | **Sim** | sem licença explícita; uso de pesquisa |
| 5 | **MOT17Det** | 7 sequências de treino com GT; 02/04/09 com câmera fixa; 04 à noite e em vista elevada; 1920x1080 | caixa + visibilidade | 1,95 GB (HTTP 200) | **Sim** | CC BY-NC-SA 3.0 |
| 6 | CrowdHuman (val) | multidão, média de 22,6 pessoas/img, oclusão pesada | caixa visível, caixa completa e caixa de cabeça (.odgt) | 2,49 GB + odgt 23 MB (HF, 206) | Sim (espelho HF); GDrive oficial dá 404 | CC BY-NC 4.0 |
| 7 | ExDark (classe People) | **pouca luz/noite**, 7.363 imgs, 12 classes | caixa por objeto | conversão Roboflow no HF (dronefreak/ExDark, YOLO); tamanho total não medido | Sim (espelho HF) | original: não comercial; conversão Roboflow: CC BY 4.0 |
| 8 | Caltech Pedestrian | câmera em veículo (não fixa), 640x480 | caixa (.vbb) | 11,8 GB, sem subconjunto (206) | Sim, mas grande | CC BY 4.0 |
| – | MOT20 | multidão extrema, 1920x1080 | caixa | 5,0 GB (200) | Sim | CC BY-NC-SA 3.0 |
| ✗ | INRIA Person | — | — | site oficial fora do ar (curl 000); espelhos HF só têm recortes pos/neg, sem caixa | **Indisponível** | — |
| ✗ | Oxford Town Centre | — | — | **retirada pelos autores em jun/2020** (site 404) | **Não usar** (questão ética) | — |
| ✗ | CityPersons / EuroCity Persons / NightOwls | — | — | sites ativos (200) | **Exigem cadastro** | não comercial |

## 2. Fichas

### 2.1 2DMOT2015 (MOT15), com PETS09-S2L1
- **Conteúdo:** 22 sequências (11 de treino com GT). As que interessam ao porteiro são **PETS09-S2L1** (795 frames, 768x576, câmera fixa elevada, de ~4 a 8 pessoas, cruzamentos e oclusões), **TUD-Stadtmitte** (179 frames, 640x480, câmera fixa à altura do olho, ~5 a 10 pessoas) e **TUD-Campus** (71 frames, 640x480). Também traz ETH (câmera móvel) e KITTI.
- **Anotação:** `gt/gt.txt` em CSV MOT: frame, id, x, y, w, h, conf…
- **URL:** https://motchallenge.net/data/2DMOT2015.zip, HTTP 200, 1.313.257.228 bytes.
- **Registro:** não precisa. **Licença:** CC BY-NC-SA 3.0, uso acadêmico ok.
- **Teste que habilita:** contagem por frame em sequência de câmera fixa com resolução nativa ≤ 768 px, ou seja, sem o encolhimento do COCO. Mede o MAE da contagem e o recall por faixa de altura (<100 / 100–200 / >200 px).
- **Referência:** Leal-Taixé, Milan, Reid, Roth, Schindler, "MOTChallenge 2015", arXiv:1504.01942 (2015). PETS: Ferryman & Shahrokni, PETS 2009. Obs.: o site oficial do PETS 2009 (Reading/Binghamton) e o GT do Milan (milanton.de) estão fora do ar (404). **O MOT15 é hoje a forma viável de obter o PETS09-S2L1.**

### 2.2 ChokePoint (NICTA)
- **Conteúdo:** 2 portais (P1 interno; P2 com entrada externa e saída interna), 3 câmeras acima da porta, 800x600 a 30 fps, 48 sequências e 64.204 imagens de rosto, 25 a 29 pessoas cruzando a porta **uma por vez**. **P2E_S5 e P2L_S5 são o cenário "lotado"**, com oclusão contínua.
- **Anotação:** `groundtruth.tar.xz` traz a posição dos olhos de cada pessoa por frame (XML). A contagem por frame sai do número de pessoas anotadas. Limitação: só conta quem está com o rosto visível. Não há caixa de corpo.
- **URL:** `https://zenodo.org/records/815657/files/<arquivo>?download=1`, HTTP 206. Tamanhos pela API do Zenodo: groundtruth 0,46 MB; P2E_S5 181 MB; P2L_S5 144 MB; P1E_S1 385 MB; total ~11,7 GB. Dá para baixar só as sequências necessárias.
- **Registro:** não precisa. **Licença:** CC BY-NC 4.0, pede citar NICTA e Wong et al. 2011.
- **Teste que habilita:** **o cenário real do porteiro**, com pessoa entrando pela porta e câmera fixa. Mede (a) a taxa de acerto da contagem de 1 pessoa em P1E_S1/P2E_S1 e (b) a contagem com oclusão em P2E_S5. Atenção: a pessoa aparece grande (perto da câmera), então o teste avalia o porteiro no "melhor caso" geométrico.
- **Referência:** Wong, Chen, Mau, Sanderson, Lovell, "Patch-based Probabilistic Image Quality Assessment for Face Selection and Improved Video-based Face Recognition", IEEE CVPR Workshops (2011).

### 2.3 Mall dataset (CUHK)
- **Conteúdo:** 2.000 frames de 640x480 de uma webcam fixa de shopping, mais de 60.000 pessoas anotadas (de 13 a 53 por frame). Tem reflexos em vitrine e oclusão por pessoas paradas.
- **Anotação:** ponto na cabeça de cada pessoa e contagem por frame (`mall_gt.mat`). Não há caixa.
- **URL:** https://personal.ie.cuhk.edu.hk/~ccloy/files/datasets/mall_dataset.zip, HTTP 200, **91.833.998 bytes**.
- **Registro:** não precisa. **Licença:** só pesquisa, não comercial, com citação.
- **Teste que habilita:** erro de contagem (MAE/MAPE) num frame **já em 640 px**, de densidade média a alta. Como há pontos de cabeça, dá para casar cada detecção com uma cabeça (ponto dentro da caixa) e calcular precisão/recall sem caixa no GT. Este é o teste de limite superior de densidade.
- **Referência:** Chen, Loy, Gong, Xiang, "Feature Mining for Localised Crowd Counting", BMVC (2012).

### 2.4 WiderPerson
- **Conteúdo:** 13.382 imgs com ~400 mil anotações (8.000 de treino, 1.000 de validação, 4.382 de teste sem GT). Cenas variadas, fora do trânsito, muitas densas e com oclusão.
- **Anotação:** `[classe, x1, y1, x2, y2]`, com classes 1 = pedestre, 2 = ciclista, 3 = parcialmente visível, 4 = região ignorada, 5 = multidão.
- **URL oficial:** Google Drive `1I7OjhaomWqd8Quf7o5suwLloRlY0THbp` (WiderPerson.zip, 1.016.827.091 bytes, 206), link da página http://www.cbsr.ia.ac.cn/users/sfzhang/WiderPerson/. **Subconjunto pronto:** https://huggingface.co/datasets/finedet/widerperson/resolve/main/data/validation-00000-of-00001.parquet (71 MB, 206; COCO xywh). Atenção: o espelho HF **descartou as regiões "ignore"**, então detecções nessas regiões vão contar como falso positivo.
- **Registro:** não precisa. **Licença:** não declarada; pesquisa acadêmica.
- **Teste que habilita:** curva de erro de contagem × densidade (agrupar as imagens em 1–5, 6–10, 11–30 e >30 pessoas) e efeito de oclusão (classe 3).
- **Referência:** Zhang, Xie, Wan, Xia, Li, Guo, "WiderPerson: A Diverse Dataset for Dense Pedestrian Detection in the Wild", IEEE TMM (2019).

### 2.5 MOT17Det
- **Conteúdo:** as mesmas 14 sequências do MOT16/17 (7 de treino com GT). Câmera fixa em 02 (praça), 04 (rua de pedestres **à noite, vista elevada**) e 09 (rua, ponto de vista baixo). As demais têm câmera móvel. São 1920x1080 (05 e 06 em 640x480), com de 8 a 45 caixas/frame.
- **Anotação:** caixa com flag de visibilidade (`gt.txt`).
- **URL:** https://motchallenge.net/data/MOT17Det.zip, HTTP 200/206, 1.952.547.113 bytes. Só os rótulos (9,7 MB) estão em MOT17Labels.zip.
- **Registro:** não precisa. **Licença:** CC BY-NC-SA 3.0.
- **Teste que habilita:** pouca luz (MOT17-04) e oclusão, filtrando o GT por visibilidade ≥ 0,5. Reduzir para 640 px torna as pessoas pequenas, o que serve de teste de estresse do limite de 100 px.
- **Referência:** Milan, Leal-Taixé, Reid, Roth, Schindler, "MOT16: A Benchmark for Multi-Object Tracking", arXiv:1603.00831 (2016).

### 2.6 CrowdHuman (val)
- **Conteúdo:** 4.370 imgs de validação (15.000 de treino), média de 22,6 pessoas/img e oclusão pesada.
- **Anotação:** `.odgt` (JSON por linha) com `fbox` (corpo inteiro), `vbox` (parte visível) e `hbox` (cabeça), mais flags de ignore.
- **URL:** https://huggingface.co/datasets/sshao0516/CrowdHuman/resolve/main/CrowdHuman_val.zip (2.488.658.160 bytes, 206) e `annotation_val.odgt` (23 MB, 206). Os links GDrive da página oficial (crowdhuman.org) deram 404 no teste.
- **Registro:** não precisa (espelho HF sem gate). **Licença:** CC BY-NC 4.0; os termos oficiais proíbem redistribuição.
- **Teste que habilita:** caso-limite de multidão e oclusão, para mostrar onde o PICO satura. Fica abaixo do limite de 2 GB só se usar um subconjunto (o zip é único).
- **Referência:** Shao et al., "CrowdHuman: A Benchmark for Detecting Human in a Crowd", arXiv:1805.00123 (2018).

### 2.7 ExDark (classe People)
- **Conteúdo:** 7.363 imgs de pouca luz (10 condições, do crepúsculo à escuridão), 12 classes, uma delas `People`.
- **Anotação:** caixa por objeto. No espelho HF (conversão Roboflow), está em YOLO com train/valid/test.
- **URL:** repositório oficial https://github.com/cs-chan/Exclusively-Dark-Image-Dataset (200), com download via link externo. Espelho em https://huggingface.co/datasets/dronefreak/ExDark (sem gate). Tamanho total não medido.
- **Registro:** não precisa. **Licença:** termos originais permitem uso acadêmico não comercial; a conversão Roboflow declara CC BY 4.0.
- **Teste que habilita:** **noite/pouca luz**, com recall de contagem em imagens só da classe People.
- **Referência:** Loh & Chan, "Getting to Know Low-light Images with The Exclusively Dark Dataset", CVIU 178 (2019).

### 2.8 Caltech Pedestrian
- **Conteúdo:** ~10 h de vídeo de 640x480 gravado de carro em trânsito urbano (sets 00–10), com pedestres pequenos.
- **Anotação:** `.vbb` (caixa + oclusão).
- **URL:** `https://data.caltech.edu/records/f6rph-90m20/files/data_and_labels.zip?download=1` (206, **11,8 GB**, sem subconjunto separado); CaltechPedestrians.zip tem 52 MB e só traz o código.
- **Registro:** não precisa. **Licença:** CC BY 4.0.
- **Teste que habilita:** pedestres pequenos. A câmera é móvel e o cenário veicular, então a relevância para o porteiro é baixa. **Não recomendada.**
- **Referência:** Dollár, Wojek, Schiele, Perona, "Pedestrian Detection: A Benchmark", CVPR (2009).

### 2.9 Descartadas ou bloqueadas
- **INRIA Person:** `pascal.inrialpes.fr/data/human/INRIAPerson.tar` não responde (curl 000). Os espelhos no HF (ex.: marcelarosalesj/inria-person) só têm imagens pos/neg, sem caixas.
- **Oxford Town Centre:** os autores retiraram a base em jun/2020 (exposing.ai) e a página da Oxford dá 404. Não usar, porque a base foi retirada por questões de privacidade.
- **PETS 2009 (site oficial):** Binghamton dá 404 e Reading não responde. Usar o PETS09-S2L1 de dentro do MOT15 (2.1).
- **CityPersons** (precisa de conta Cityscapes), **EuroCity Persons** e **NightOwls**: todas exigem cadastro e aceite de termos.
- **MOT20:** são 5 GB de multidão extrema; redundante com CrowdHuman/Mall.

## 3. Recomendação final: baixar já

1. **ChokePoint (`groundtruth.tar.xz` + `P1E_S1` 385 MB + `P2E_S5` 181 MB).** Teste: "pessoa na porta". A cada N frames, comparar a contagem do porteiro com a contagem do GT (olhos anotados). Métricas: acerto exato da contagem e MAE, separados entre o cenário de 1 pessoa (P1E_S1) e o lotado (P2E_S5). É o que mais se parece com a aplicação real.
2. **2DMOT2015 (1,31 GB): PETS09-S2L1 + TUD-Stadtmitte.** Teste: contagem por frame em câmera fixa, com 3 a 10 pessoas e resolução nativa ≤ 768 px. Métricas: MAE da contagem, precisão/recall (IoU 0,5) e recall por faixa de altura, para confirmar o limite de 100 px fora do COCO.
3. **Mall (92 MB).** Teste: erro de contagem vs. densidade em frames já em 640x480 (13 a 53 pessoas), casando cada detecção com uma cabeça anotada. Isso documenta o ponto em que o porteiro satura.

Opcional, para pouca luz: **MOT17-04** (de dentro do MOT17Det, 1,95 GB) ou a classe People do **ExDark** (espelho HF). Rodar o mesmo protocolo e reportar a queda de recall em relação às cenas diurnas.
