# Novas bases públicas para testes e validação (levantamento de 03/out/2026)

Levantamento feito para ampliar a avaliação além de LFW, Penn-Fudan e COCO. Os links foram verificados por HEAD e pelos primeiros bytes; nenhum arquivo foi baixado por inteiro nesse levantamento.

- [rostos.md](rostos.md): 12 bases de rostos, com tabela ranqueada, fichas, bases não recomendadas (retiradas por questões éticas) e números publicados da MobileFaceNet para comparação.
- [pessoas.md](pessoas.md): bases para contagem de pessoas, com tabela ranqueada, fichas e descartadas.

## Prioridades recomendadas

| Prioridade | Base | Sem registro | Teste no porteiro |
|---|---|---|---|
| 1 | **ChokePoint** (Zenodo, CC BY-NC 4.0) | ✅ | **Cenário de porta real**: reconhecimento em conjunto aberto com quadros de entrada no portal e contagem de quem passa pela porta |
| 2 | **FEI Face Database** (Brasil) | ✅ | Acurácia por ângulo de pose, expressão e sexo, com população brasileira (discussão de viés) |
| 3 | **CFP-FP, CALFW, CPLFW + `pairs.txt` do LFW** | ✅ | Protocolos padrão de verificação (10 folds), comparáveis com a MobileFaceNet publicada |
| 4 | **2DMOT2015** (PETS09, TUD) | ✅ | Contagem em câmera fixa com 1–10 pessoas: MAE e recall por altura |
| 5 | **Mall** | ✅ | Saturação da contagem com a densidade (13–53 pessoas, 640×480) |
| — | **Teste de robustez sintético** (LFW degradado) | — (dados locais) | Pouca luz, desfoque, JPEG, ruído, rosto pequeno, rotação, oclusão: `tools/avaliacao/avaliar_robustez.py` |

Bases que exigem pedido institucional (SCface, RFW, AgeDB, IJB-C) ficam como possibilidade se o orientador apoiar.
