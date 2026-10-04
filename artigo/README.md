# Artigo (IEEE, dupla coluna)

Compilar: `tectonic artigo.tex` (gera `artigo.pdf`). Mesmo modelo do artigo de PPMEC0070.

| Arquivo | Conteúdo |
|---|---|
| `artigo.tex` | Preâmbulo, título/autor, `\input` das seções, bibliografia |
| `secoes/00-resumo.tex` | Abstract (inglês) + Resumo (português) + palavras-chave |
| `secoes/01..07-*.tex` | Introdução, trabalhos relacionados, sistema, metodologia, resultados, discussão, conclusão |
| `referencias.bib` | Referências comuns (verificadas) |
| `refs-*.bib` | Referências acrescentadas por seção (chaves com prefixo da seção) |
| `figuras/` + `scripts/` | Figuras geradas a partir de `docs/resultados/` (scripts versionados, nada desenhado à mão) |

Regra: todo número do texto vem de `docs/resultados/` — nenhum número inventado.
