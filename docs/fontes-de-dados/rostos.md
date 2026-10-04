# Bases públicas de rostos para validar o porteiro IoT (ESP32-S3 / ESP-DL / MobileFaceNet)

Levantamento feito em 03/out/2026. As URLs foram testadas com `curl` (HEAD ou só os primeiros 100 bytes, nunca o arquivo inteiro). "206" significa que o servidor respondeu ao pedido parcial, ou seja, o arquivo existe e pode ser baixado. "Drive OK" significa que o link do Google Drive abre sem login e mostra o nome e o tamanho do arquivo.

Contexto do modelo: o `mfn_s8_v1` do ESP-DL (MobileFaceNet int8, 1,2 M parâmetros, 0,46 GFLOPs, entrada 112×112) tem **apenas uma métrica publicada pela Espressif: TAR@FAR=1e-4 de 90,03 % no IJB-C** (README em `espressif/esp-dl/models/human_face_recognition`). A Espressif não publica LFW, CFP, AgeDB, CALFW nem CPLFW. Por isso, qualquer número nosso nesses protocolos é contribuição original. A comparação possível é com a MobileFaceNet em float da literatura (ver seção 4).

---

## 1. Tabela-resumo (ranqueada por utilidade para o porteiro)

| # | Base | O que testa no porteiro | Tamanho | Pronta p/ baixar sem registro? | Licença |
|---|---|---|---|---|---|
| **1** | **ChokePoint** | Cenário real de portal: pessoa entrando/saindo por porta, câmeras de vigilância 800×600, pose, iluminação, borrão, multidão | 11,7 GB (25 arquivos; dá para baixar só 1 sequência, de 66 MB a 980 MB) | **SIM** (Zenodo, 206) | CC BY-NC 4.0 |
| **2** | **FEI Face Database (Brasil)** | Viés/diversidade com população brasileira, varredura de pose ~180°, expressão; 640×480 (igual à nossa entrada) | ~345 MB (originais, 4 partes) + ~12 MB (frontais alinhadas) | **SIM** (200 OK) | Uso em pesquisa, sem redistribuir |
| **3** | **CFP-FP** | Protocolo padrão de pose frontal × perfil (comparável com a literatura) | 86 MB | **SIM** (200 OK, zip sem senha) | Acadêmica (citar) |
| **4** | **CALFW + CPLFW** | Protocolo padrão de idade (CALFW) e pose (CPLFW), mesmas identidades do LFW, 6.000 pares cada | 282 MB + 264 MB | **SIM** (Google Drive OK) | Acadêmica (citar) |
| **5** | **XQLFW** | Qualidade/resolução degradada (pessoa longe, foto reduzida), protocolo de pares tipo LFW | 195 MB (bruto) / 58 MB (alinhado 112×112) | **SIM** (GitHub Releases, 200 OK) | MIT (código) + termos LFW |
| 6 | LFW View 2 (`pairs.txt`) | Verificação padrão, com 6.000 pares em 10 folds, para fechar a comparação com o 99,55 % | pairs.txt 160 kB (lfw-funneled no figshare) | **SIM** (figshare, 206; site da UMass fora do ar no teste) | Pesquisa |
| 7 | RMFRD (Real-World Masked Face) | Oclusão por máscara real (galeria sem máscara × sonda com máscara) | 610 MB (RMFD.zip) | **SIM** (Google Drive OK; também no Baidu) | Pesquisa (não declarada) |
| 8 | SCface | Câmeras de vigilância a 1,0 m, 2,6 m e 4,2 m, infravermelho noturno, mugshot como galeria | — | **NÃO**: acordo assinado por servidor da instituição e carta | Acordo de liberação |
| 9 | RFW (Racial Faces in-the-Wild) | Viés racial: 4 grupos (africano, asiático, caucasiano, indiano) | — | **NÃO**: e-mail institucional pedindo senha | Não comercial |
| 10 | AgeDB-30 | Protocolo padrão de idade (número publicado da MobileFaceNet) | — | **NÃO**: e-mail pedindo senha do zip | Não comercial |
| 11 | MLFW (Masked LFW) | Máscara sintética sobre o CALFW, com protocolo de pares | — | Não verificado (página dinâmica, link não localizado) | Acadêmica |
| 12 | Georgia Tech Face DB | Base pequena (50 pessoas × 15 fotos 640×480), iluminação e pose, para um teste de fumaça | 133 MB | **SIM** (200 OK) | Pesquisa |
| — | IJB-C (NIST) | Único benchmark com número oficial da Espressif (90,03 %) | grande | **NÃO**: pedido à NIST | Restrita |

**Não recomendadas** (só para citar no texto): MS-Celeb-1M, MegaFace, VGGFace2 (cópias não oficiais), DukeMTMC e derivados como MeGlass. Ver a seção 3.

---

## 2. Fichas

### 2.1 ChokePoint ⭐ (a que mais se parece com o porteiro)
- **Conteúdo:** 48 sequências de vídeo, 64.204 imagens de rosto, 54 sujeitos (Portal 1 com 25 pessoas e Portal 2 com 29). Três câmeras AXIS P1343 instaladas acima de portas, 30 fps, 800×600. Cada sequência mostra pessoas **entrando (E) ou saindo (L)** pelo portal. P1E, P1L e P2L são internas e P2E é externa. Há variação de iluminação, pose, nitidez e desalinhamento, e duas sequências (S5) têm multidão com oclusão contínua. O `groundtruth` traz as posições dos olhos e a identidade, e o README lista a câmera mais frontal de cada sequência (ex: `P1E_S1_C1`).
- **Download verificado:** `https://zenodo.org/records/815657` (API: `https://zenodo.org/api/records/815657/files/<arquivo>/content`). O teste de `Still.tar.xz` retornou 206. Tamanhos: `P1E.tar.xz` 66 MB, `P1L.tar.xz` 92 MB, `P2E.tar.xz` 86 MB, `P2L.tar.xz` 89 MB (rostos já recortados, pelo tamanho), `P1E_S1.tar.xz` 385 MB (quadros completos), `Still.tar.xz` 295 MB, `groundtruth.tar.xz` 0,46 MB, total de 11,7 GB.
- **Registro:** não. **Licença:** CC BY-NC 4.0, uso acadêmico permitido.
- **Ética:** voluntários filmados com consentimento (NICTA). Sem problemas conhecidos.
- **Teste no porteiro:** identificação em conjunto aberto **vídeo → galeria**. O cadastro usa 1 quadro frontal (ou um `Still`) por pessoa de um portal. As sondas são os quadros das câmeras de outra sequência ou dia. Para medir a rejeição de desconhecidos, as pessoas do outro portal não são cadastradas. As métricas são DIR@FAR com limiar 0,5, a **taxa de detecção do MSR+MNP em 800×600** e a decisão por pessoa (votação em N quadros), que é exatamente o fluxo da porta.
- **Referência:** Y. Wong, S. Chen, S. Mau, C. Sanderson, B. C. Lovell. *Patch-based Probabilistic Image Quality Assessment for Face Selection and Improved Video-based Face Recognition*. CVPR Workshops (Biometrics), 2011. DOI 10.1109/CVPRW.2011.5981881.

### 2.2 FEI Face Database ⭐ (brasileira)
- **Conteúdo:** 200 pessoas (100 homens e 100 mulheres), 14 fotos cada, 2.800 imagens coloridas 640×480. Fundo branco e rotação de perfil de até ~180°, com fotos neutras e sorrindo. Os voluntários são alunos e funcionários da FEI (São Bernardo do Campo/SP), com 19 a 40 anos, coletados em 2005–2006. Também há 400 frontais alinhadas manualmente e 46 landmarks.
- **Download verificado:** `https://fei.edu.br/~cet/facedatabase.html` (200). `originalimages_part1..4.zip` têm ~84–87 MB cada, e o teste em `part1` retornou 200 com 86.857.988 bytes. `frontalimages_manuallyaligned_part1.zip` tem 6,2 MB e também retornou 200.
- **Registro:** não. **Termos:** "permission to use but not distribute or reproduce this database is granted to all researchers". Não se pode republicar as imagens; no artigo, usar só as amostras ilustrativas da própria FEI.
- **Ética/viés:** é a principal base brasileira pública. Limitações: faixa etária estreita (19–40), população universitária paulista, sem rótulo de cor/raça e ambiente controlado. Ela serve para mostrar o desempenho do modelo numa população brasileira, mas não permite uma análise fina por raça.
- **Teste no porteiro:** (a) **curva de acurácia × ângulo de pose**, cadastrando a foto frontal neutra e testando cada um dos outros 13 ângulos. Isso mostra até que rotação o porteiro reconhece. (b) Expressão (neutro × sorrindo). (c) Distribuição de scores genuínos e impostores na população brasileira e FAR/FRR no limiar 0,5, comparados com os do LFW. (d) FAR/FRR separados por sexo (balanceado 100/100).
- **Referência:** C. E. Thomaz, G. A. Giraldi. *A new ranking method for Principal Components Analysis and its application to face image analysis*. Image and Vision Computing 28(6):902–913, 2010.

### 2.3 CFP (Celebrities in Frontal-Profile), protocolo CFP-FP
- **Conteúdo:** 500 celebridades com 10 fotos frontais e 4 de perfil cada (7.000 imagens). O protocolo FF/FP usa 10 splits de 350 pares "same" e 350 "diff".
- **Download verificado:** `http://www.cfpw.io/cfp-dataset.zip` (200, 86.312.557 bytes). Inspecionei só o diretório central no final do zip: **sem criptografia**, e os pares ficam em `cfp-dataset/Protocol/Split/FP/01..10/{same,diff}.txt`.
- **Registro:** não. **Licença:** acadêmica, citando o artigo.
- **Ética:** imagens de celebridades coletadas da web, prática comum na época e sem retratação conhecida.
- **Teste no porteiro:** verificação frontal × perfil (10 folds, acurácia). Mostra quanto o desempenho cai quando a pessoa passa de lado pela câmera. Comparável com a MobileFaceNet da literatura (seção 4).
- **Referência:** S. Sengupta, J.-C. Chen, C. Castillo, V. M. Patel, R. Chellappa, D. W. Jacobs. *Frontal to Profile Face Verification in the Wild*. IEEE WACV, 2016.

### 2.4 CALFW (Cross-Age LFW) e CPLFW (Cross-Pose LFW)
- **Conteúdo:** as mesmas identidades e os mesmos 10 folds do LFW, com 3.000 pares positivos e 3.000 negativos em cada base. No CALFW os pares positivos têm grande diferença de idade; no CPLFW, grande diferença de pose. Nas duas, os pares negativos têm o **mesmo sexo e a mesma raça**, o que torna os impostores mais difíceis. Imagens alinhadas e não alinhadas.
- **Download verificado:** CALFW em `https://drive.google.com/file/d/1_cYgy7VFCy6JqkR8EvOxCVS02jHN1ozm` (`calfw.zip`, 282 MB, Drive OK, download direto retornou 200). CPLFW em `https://drive.google.com/file/d/1aInOZtuvKkiV-Gtitcv1-daZshL-8PAE` (`cplfw.zip`, 264 MB, Drive OK). As páginas são `http://www.whdeng.cn/CALFW/index.html` e `/CPLFW/index.html`, que só respondem por HTTP (o HTTPS recusa a conexão). Há espelho no Baidu.
- **Registro:** não. **Licença:** acadêmica, citando a referência.
- **Teste no porteiro:** (a) **CALFW:** robustez ao envelhecimento, ou seja, uma pessoa cadastrada há anos. (b) **CPLFW:** pose sem controle. Como são as mesmas pessoas do LFW, dá para isolar o efeito de idade e pose em relação ao LFW que já avaliamos. Os impostores do mesmo sexo e raça também estressam o limiar 0,5.
- **Referências:** T. Zheng, W. Deng, J. Hu. *Cross-Age LFW*. arXiv:1708.08197, 2017. T. Zheng, W. Deng. *Cross-Pose LFW*. BUPT Tech. Report 18-01, 2018.

### 2.5 XQLFW (Cross-Quality LFW)
- **Conteúdo:** subconjunto do LFW com pares de qualidade muito diferente: imagens degradadas (resolução reduzida, borrão) contra imagens boas. O protocolo de 6.000 pares segue o LFW.
- **Download verificado (GitHub Releases, 200):** `https://github.com/Martlgap/xqlfw/releases/download/1.0/xqlfw.zip` (195 MB), `.../xqlfw_aligned_112.zip` (58 MB, já em 112×112 como a entrada da MFN) e `.../xqlfw_pairs.txt` (161 kB). Há também `xqlfw_scores.txt`.
- **Registro:** não. **Licença:** código MIT; as imagens herdam os termos do LFW.
- **Teste no porteiro:** quanto o reconhecimento piora quando o rosto ocupa poucos pixels, como em foto reduzida para ≤640 px ou pessoa longe da câmera. Também permite escolher a distância mínima, ou o tamanho mínimo de rosto, que o porteiro deve exigir.
- **Referência:** M. Knoche, S. Hörmann, G. Rigoll. *Cross-Quality LFW: A Database for Analyzing Cross-Resolution Image Face Recognition in Unconstrained Environments*. IEEE FG 2021.

### 2.6 LFW, protocolo de verificação View 2 (`pairs.txt`)
- **Conteúdo:** 6.000 pares em 10 folds (3.000 do mesmo e 3.000 de pessoas diferentes). Já temos as imagens; falta só rodar esse protocolo para comparar com a literatura.
- **Download verificado:** o site original `vis-www.cs.umass.edu/lfw/` **não respondeu** (timeout em HTTP e HTTPS em 03/out/2026). O espelho oficial do scikit-learn no figshare funciona: `https://ndownloader.figshare.com/files/5976006` (`pairs.txt`, 206; a primeira linha é `10 300`) e `https://ndownloader.figshare.com/files/5976015` (`lfwfunneled.tgz`, 206).
- **Registro:** não. **Licença:** pesquisa.
- **Teste no porteiro:** acurácia de verificação em 10 folds, além do TAR no limiar fixo 0,5. Coloca o int8 do ESP32 lado a lado com os 99,55 % da MobileFaceNet em float.
- **Referência:** G. B. Huang, M. Ramesh, T. Berg, E. Learned-Miller. *Labeled Faces in the Wild*. UMass Tech. Report 07-49, 2007.

### 2.7 RMFRD (Real-World Masked Face Recognition Dataset)
- **Conteúdo:** RMFRD reúne 525 pessoas, com ~5.000 fotos com máscara e ~90.000 sem máscara, tiradas da web. Há também a SMFRD, com máscara simulada sobre LFW/WebFace.
- **Download verificado:** `https://github.com/X-zhangyang/Real-World-Masked-Face-Dataset`. O Google Drive `https://drive.google.com/open?id=1UlOk6EtiaXTHylRUx2mySgvJX9ycoeBp` (`RMFD.zip`, 610 MB, Drive OK) e a pasta `raw` (`id=1kZAIiv34Iav9Vt8BB101FXo4KoEClpx9`) abrem sem login. Há espelhos no Baidu com senha publicada no README.
- **Registro:** não. **Licença:** não declarada explicitamente; tratar como uso só acadêmico.
- **Ética:** fotos de pessoas (em grande parte figuras públicas chinesas) tiradas da web, sem consentimento explícito. Usar só para estatística agregada e não publicar rostos.
- **Teste no porteiro:** cadastro sem máscara e sonda com máscara, medindo a queda de TAR e o aumento de FRR no limiar 0,5. Testa também se o detector MSR+MNP ainda encontra o rosto com máscara.
- **Referência:** Z. Wang et al. *Masked Face Recognition Dataset and Application*. arXiv:2003.09093, 2020 (versão em IEEE T-BIOM 2023).

### 2.8 SCface (exige acordo)
- **Conteúdo:** 130 pessoas e 4.160 imagens. Cinco câmeras de vigilância de qualidades diferentes a **4,2 m, 2,6 m e 1,0 m**, duas câmeras de visão noturna IR e mugshots de alta qualidade (visível e IR), com 9 poses de -90° a +90°. São 115 homens e 15 mulheres, todos caucasianos, de 20 a 75 anos.
- **Acesso:** gratuito, mas **exige carta em papel timbrado e o "SCface Database Release Agreement" assinado por servidor efetivo (não aluno)**, enviados por e-mail ao Prof. Mislav Grgic (FER, Zagreb). Página: `https://www.scface.org/` (200).
- **Teste no porteiro:** cadastro por mugshot e sonda por câmera de vigilância em cada distância, o que dá o alcance útil do porteiro e o teste IR noturno. É o melhor complemento ao ChokePoint, se o orientador puder assinar.
- **Referência:** M. Grgic, K. Delac, S. Grgic. *SCface – surveillance cameras face database*. Multimedia Tools and Applications 51(3):863–879, 2011.

### 2.9 RFW, Racial Faces in-the-Wild (exige e-mail)
- **Conteúdo:** 4 subconjuntos (africano, asiático, caucasiano, indiano), cada um com ~3.000 identidades, ~10.000 imagens e 6.000 pares de verificação. É o protocolo padrão para discutir viés racial.
- **Acesso:** **e-mail de conta institucional** para Mei Wang (wangmei1@bnu.edu.cn), com o assunto e o texto exigidos na página `http://www.whdeng.cn/RFW/testing.html`, para receber a senha. Só para fins não comerciais.
- **Ética:** as imagens são **um subconjunto do MS-Celeb-1M** (a própria página avisa da sobreposição), base retratada em 2019. Pode ser usada como benchmark de viés, mas o texto deve registrar essa origem.
- **Teste no porteiro:** FAR e FRR por grupo étnico no limiar 0,5, ou seja, se o mesmo limiar é justo para todos. Complementa a FEI na discussão de viés.
- **Referência:** M. Wang, W. Deng, J. Hu, X. Tao, Y. Huang. *Racial Faces in-the-Wild: Reducing Racial Bias by Information Maximization Adaptation Network*. ICCV 2019.

### 2.10 AgeDB / AgeDB-30 (exige e-mail)
- **Conteúdo:** 16.488 imagens de 568 pessoas com idades de 1 a 101 anos, coletadas manualmente. O protocolo AgeDB-30 usa pares com 30 anos de diferença em 10 folds de 600 pares. É o único protocolo, além do LFW, com número no artigo original da MobileFaceNet (96,07 %).
- **Acesso:** zip no Dropbox protegido por senha, que é pedida por e-mail a s.moschoglou@imperial.ac.uk. Uso só não comercial. Página: `https://ibug.doc.ic.ac.uk/resources/agedb/` (200).
- **Observação:** circulam cópias pré-processadas (`agedb_30.bin`) junto dos pacotes de treino do InsightFace, mas elas vêm dos pacotes derivados do MS1M e contornam a senha. Melhor pedir pelo canal oficial.
- **Referência:** S. Moschoglou et al. *AgeDB: the first manually collected, in-the-wild age database*. CVPR Workshops, 2017.

### 2.11 MLFW (Masked LFW)
- Máscaras sintéticas aplicadas sobre o CALFW, com 6.000 pares e 3 combinações (máscara × sem máscara, etc.). Os modelos SOTA perdem de 4 % a 10 % de acurácia. A página `http://www.whdeng.cn/mlfw/` responde (206), mas carrega o conteúdo via JavaScript, e **não consegui localizar nem verificar o link de download**. Por isso fica como alternativa ao RMFRD com status "não verificado".
- **Referência:** C. Wang, H. Fang, Y. Zhong, W. Deng. *MLFW: A Database for Face Recognition on Masked Faces*. arXiv:2109.05804, 2021.

### 2.12 Georgia Tech Face Database
- 50 pessoas, 15 fotos coloridas 640×480 cada (1999), com variação de pose, expressão e iluminação. `https://www.anefian.com/research/gt_db.zip` (200, 133 MB), sem registro. Serve só como teste rápido de conjunto aberto pequeno, sem protocolo comparável. Referência: A. V. Nefian, Georgia Tech Face Database, 1999.

### 2.13 Outras citadas sem verificação de download
- **IJB-C (NIST):** é o único benchmark com número da Espressif para o `mfn_s8_v1` (TAR@FAR=1e-4 de 90,03 %), mas exige pedido à NIST. Vale citar como referência do fornecedor.
- **BFW (Balanced Faces in the Wild)**, **DiveFace**, **Chicago Face Database**: bases demográficas balanceadas que exigem formulário. Não verificadas aqui.
- **Extended Yale B** (iluminação): o link clássico `vision.ucsd.edu/~leekc/ExtYaleDatabase/` retorna **404**. Base sem fonte oficial ativa.

---

## 3. Bases NÃO recomendadas (só citar)
- **MS-Celeb-1M** (Microsoft, retirada em 2019), **MegaFace** (desativada em 2020), **DukeMTMC** (retirada em 2019) e **VGGFace2** (o site oficial de Oxford saiu do ar; as cópias não oficiais não têm termos válidos). Foram coletadas sem consentimento e retiradas por questões éticas e de privacidade. Derivados como **MS1M-ArcFace/MS1MV2**, **MeGlass** (óculos, derivado da MegaFace) e parte do RFW herdam esse problema. No texto, vale observar que a maioria das MobileFaceNet publicadas (provavelmente inclusive a da Espressif, que não divulga os dados de treino) foi treinada com dados derivados do MS1M. Esse é um ponto legítimo de discussão ética e de viés.

---

## 4. Números publicados da MobileFaceNet (float) para comparação

| Fonte | Params / FLOPs | LFW | CFP-FP | AgeDB-30 | CALFW | CPLFW | IJB-C (TAR@1e-4) |
|---|---|---|---|---|---|---|---|
| Chen et al., *MobileFaceNets*, CCBR 2018 (arXiv:1804.07573), treino MS1M refinado | 0,99 M / 440 MFLOPs | **99,55** | — | **96,07** | — | — | — |
| A mesma, treinada só no CASIA-WebFace (mesmo artigo) | 0,99 M | 99,28 | — | 93,05 | — | — | — |
| MobileFaceNet (variante 2,0 M) na tabela do EdgeFace (George et al., IEEE T-BIOM 2024; card HF `Idiap/EdgeFace-XXS`) | 2,0 M / 933 MFLOPs | 99,70 | 96,90 | 97,60 | 95,20 | 89,22 | 94,7 |
| **Espressif `mfn_s8_v1` (int8, ESP32-S3)** | 1,2 M / 460 MFLOPs | — | — | — | — | — | **90,03** |

O `mfn_s8_v1` tem tamanho parecido com a MobileFaceNets original (0,99 M / 440 MFLOPs), então a comparação justa é com a primeira linha. A queda esperada vem da quantização int8 e do nosso pré-processamento (redução para ≤640 px e detector embarcado).

---

## 5. Recomendação final: o que baixar já

1. **ChokePoint (Zenodo, sem registro).** Começar só por `P1E.tar.xz` (66 MB), `P2E.tar.xz` (86 MB), `Still.tar.xz` (295 MB) e `groundtruth.tar.xz`. **Teste:** identificação em conjunto aberto no cenário de porta. Cadastrar 1 imagem frontal por pessoa do Portal 1 e usar como sondas os quadros de entrada (P1E) e as pessoas do Portal 2 como desconhecidos. Medir DIR e FAR no limiar 0,5, a taxa de detecção do MSR+MNP e a decisão por votação em N quadros. Esse é o resultado mais próximo do uso real do porteiro.
2. **FEI Face Database (sem registro, brasileira).** As 4 partes das originais somam ~345 MB. **Teste:** cadastrar a frontal neutra e medir acurácia por ângulo de pose (os 14 ângulos), por expressão e por sexo, mais a distribuição de scores genuínos e impostores no limiar 0,5. Comparar com o LFW para a discussão de viés com população brasileira.
3. **CFP-FP + CALFW + CPLFW (sem registro, ~630 MB no total), mais o `pairs.txt` do LFW pelo figshare.** **Teste:** os protocolos padrão de verificação em 10 folds (acurácia), rodados com o mesmo pipeline int8, de forma embarcada ou emulada no PC. Gera uma tabela direta contra a tabela da seção 4: LFW (99,55), CFP-FP (96,90), CALFW (95,20) e CPLFW (89,22).

Em paralelo, se o orientador assinar: pedir **SCface** (alcance por distância e IR) e **RFW** (viés racial) com e-mail institucional da UnB, e **AgeDB** para fechar o AgeDB-30 contra os 96,07 % do artigo original.
