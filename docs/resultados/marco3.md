# Marco 3 — Webserver, página de captura e API (03/out/2026)

**Resultado: aprovado.** A API passou em 17/17 verificações. No **iPhone** (Safari, foto da câmera em HEIC), a página reconheceu corretamente 2 pessoas cadastradas em **~1,0 s ponta a ponta**, abaixo da meta de 3 s.

Falta repetir no Android.

## O que foi implementado

| Rota | Função |
|---|---|
| `GET /` | Página de captura. Reduz a foto para ≤ 640 px no navegador, respeitando a orientação EXIF, envia e desenha as caixas: pessoas em azul, rosto reconhecido em verde com nome e similaridade, desconhecido em vermelho. |
| `POST /api/consulta[?limiar=]` | JPEG cru (≤ 256 KB). Devolve: pessoas (caixas), rostos (caixa, id, nome, similaridade, reconhecido), tempos por etapa e memória. |
| `POST /api/cadastro?nome=` | Header `X-Admin-Token`. Exige exatamente 1 rosto. Guarda só o embedding. |
| `GET /api/cadastros` · `DELETE /api/cadastros?id=N\|todos=1` | Listagem e exclusão. A exclusão também exige o token. |
| `GET /api/status` | Uptime, total de cadastros, limiar e memória. |

### Decisões de implementação

- **Todos os rostos são reconhecidos, e não só o maior.** `HumanFaceRecognizer::recognize()` reconhece apenas o maior rosto e tem o limiar fixo em 0,5. O porteiro usa diretamente o extrator `HumanFaceFeat` e a `dl::recognition::DataBase`. Assim:
  - cada rosto detectado é comparado com a base;
  - o limiar é configurável (`CONFIG_PORTEIRO_LIMIAR_PADRAO` ou `?limiar=` por requisição);
  - a similaridade do mais próximo é devolvida **mesmo abaixo do limiar**, o que é necessário para a curva FAR×FRR do marco 6.
- **Contorno de bug do esp-dl 3.3.13.** `DataBase::query_feat` devolve a **posição** (1-based) do embedding na lista, e não o id. No fonte, a linha com `it->id` está comentada. Depois de uma exclusão, posição e id divergem e o nome sairia errado. Como a lista fica sempre em ordem crescente de id, o porteiro converte a posição *i* no *i*-ésimo id do mapa `id → nome` (`porteiro.cpp`, `id_da_posicao`). O teste 5 valida esse caso.
- **Uma requisição por vez.** Um mutex serializa consulta, cadastro e exclusão, então só existe uma imagem decodificada em memória (lição do marco 2). O httpd já atende em uma única tarefa.
- **Base persistente na flash** (FAT): `face.db` com os embeddings e `nomes.txt` com o mapa `id;nome`. No boot, se os dois divergirem, a base é limpa.
- **BSP da S3-EYE removido.** Saíram da árvore de dependências os drivers de câmera, LCD, áudio e LEDs. A pilha Wi-Fi/lwIP passou para a PSRAM (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`).
- **Wi-Fi com fallback.** Se a rede de `secrets.h` não conectar em 20 s, o S3 sobe o próprio AP `porteiro-iot` (`192.168.4.1`) em vez de reiniciar. Serve de plano B para a apresentação.
  - O ESP32-S3 **só opera em 2,4 GHz**. Em roteadores dual-band, configurar a rede de 2,4 GHz; o computador ou celular pode estar na de 5 GHz, porque as duas ficam na mesma LAN.
- O benchmark do marco 2 virou opcional (`CONFIG_PORTEIRO_RUN_BENCHMARK`) e usa uma base separada (`bench.db`).

## Teste da API (`tools/teste_api.py`, a partir de um Mac na mesma LAN)

Saída completa: [marco3-teste-api.txt](marco3-teste-api.txt).

| Grupo | Verificações |
|---|---|
| Status e página | `GET /api/status` 200 · página servida |
| Segurança e validação | cadastro sem token → 401 · upload > 256 KB → 413 · corpo que não é JPEG → 422 |
| Cadastro | 3 cadastros → 201 (ids 1, 2, 3) · foto sem rosto frontal → 422 "nenhum rosto na foto" · listagem com 3 |
| Consulta | `musk2` → Elon (id 3, sim 0,797) · cena de rua → 3 pessoas, 0 rostos · `?limiar=0.95` → `musk2` não reconhecido |
| Exclusão | excluir id 1 → 204 · **depois disso, `musk2` continua Elon com id 3** (sem o contorno sairia "Bill") · id inexistente → 404 |

### Latência pela rede (10 repetições, Wi-Fi doméstico 2,4 GHz)

| Foto | Inferência no S3 (mediana) | Requisição completa: rede + S3 (mediana / máx) |
|---|---|---|
| `musk2.jpg` 300×300, 1 rosto | 439,4 ms | 565,3 / 610,2 ms |
| `pedestrian.jpg` 640×480, 3 pessoas | 236,4 ms | 571,6 / 587,1 ms |
| Cadastro (300×300) | — | ~900–1000 ms (inclui gravação na flash) |

- A rede (upload + resposta) acrescenta ~130 ms para um JPEG de 24 KB e ~335 ms para um de ~70 KB.
- Inferência de `musk2` = pessoas sobre 300×300 + detecção de rosto + reconhecimento.

## Teste no celular: iPhone (03/out/2026)

Duas pessoas cadastradas pela própria página, com consentimento e várias fotos de frente cada. Depois, uma selfie das duas juntas na aba Consultar.

| Item | Valor |
|---|---|
| Foto enviada | 480×640 (retrato, orientação EXIF aplicada pelo navegador), JPEG de 115 KB gerado a partir do HEIC da câmera |
| Pessoas detectadas | **2** (correto) |
| Rostos | **2 reconhecidos**: similaridades 0,84 e 0,87, limiar 0,5. Nenhum desconhecido. |
| Tempo no S3 | decode 89 · pessoas 120 · rostos 49 · reconhecer 510 (2 × ~255) = **768 ms** |
| **Ponta a ponta** (do toque até o resultado na tela, inclui redução no navegador e rede) | **1.024 ms** |

- O reconhecimento cresce linearmente com o número de rostos (~255 ms cada). Pela medição, uma foto com 4 rostos fica em ~1,3 s no S3.
- A captura de tela do teste não foi versionada porque mostra rostos de pessoas reais. O relatório usa só os números.

## Memória com rede ativa

| Momento | RAM interna livre | PSRAM livre (maior bloco) |
|---|---|---|
| Boot + Wi-Fi + httpd, modelos ainda não carregados | 136 KB | 6.041 KB (6.016) |
| Após o teste (3 modelos carregados, base com 2) | **95 KB** | 4.716 KB (4.352) |

A PSRAM tem folga grande. A **RAM interna caiu para ~95 KB** com Wi-Fi e httpd ativos, contra ~235 KB no benchmark sem rede. Isso ainda é suficiente, mas vale vigiar quando o cliente MQTT entrar (marco 5).

## Pendente neste marco

- [x] Teste da página no **iPhone**: ok, 2/2 reconhecidos, 1,0 s ponta a ponta.
- [ ] Teste da página no **Android**.
