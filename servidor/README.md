# Servidor do porteiro (cadastro web + broker MQTT)

Camada de servidor do porteiro IoT. A página de cadastro gera os embeddings fora do ESP e os distribui por MQTT aos nós.
Ver o backlog da entrega no repositório de planejamento (`projeto/backlog-entrega.md`, etapas 0 e 1).

Servidor de destino: Linux 24/7 do autor (Ubuntu 24.04, Docker, Tailscale), em `~/Workspace/porteiro-iot/`.

## `central/`: servidor central (MVP, etapa 1)

FastAPI + SQLite + ponte MQTT, em Docker no servidor (`porteiro-central`, `--network host`, `--restart unless-stopped`).

- **Acesso:** `https://decode-optiplex-7010.tail9ca988.ts.net:8443`, só pela tailnet (`tailscale serve`), com login HTTP Basic.
- **Ouve:** o uvicorn fica em 127.0.0.1:8090.
- **Fala com o broker:** pelo listener local 127.0.0.1:1883, com o usuário `servidor`.

| Arquivo | O que faz |
|---|---|
| `app.py` | API e página: cadastro com foto, consentimento e tag opcional; listagem, foto, exclusão em cascata, tags, eventos, nós e `/api/saude` |
| `banco.py` | SQLite com o esquema da §4 do backlog: pessoas, fotos, embeddings, tags, nós e eventos. A exclusão anonimiza os eventos |
| `fotos.py` | Foto reencodada como a página do celular (≤ 640 px, q85) e cifrada em repouso (Fernet) |
| `embeddings.py` | Embedding gerado no servidor (modo B): `PipelineEsp` com ONNX Runtime. Exige exatamente um rosto |
| `mqtt.py` | Contrato da §9 do backlog, detalhado abaixo |
| `estatico/index.html` | Página de cadastro e acompanhamento: pessoas, dispositivos e últimos acessos |

**Contrato MQTT implementado em `mqtt.py`:**
- **Cadastros:** retidos em `porteiro/cadastros/<id>`, com `{id, nome, versao_modelo, emb}`. O `emb` são 512 float32 em base64. Mensagem vazia = exclusão.
- **Republicação:** todos os cadastros são republicados ao conectar, e retidos órfãos são limpos.
- **RFID:** decisão em `porteiro/rfid/decisao`, lista de tags autorizadas retida em `porteiro/rfid/autorizadas`, e `ABRIR` em `porteiro/porta/comando` a cada acesso liberado.
- **Registro:** assina `porteiro/eventos`, `porteiro/rfid/leitura` e `porteiro/+/status` e grava no banco.
- **Cadastro feito no S3:** chega por `porteiro/cadastros/novo` com nome, embedding, foto, `id_local` e consentimento.
  - O servidor grava com origem `s3`.
  - Depois republica o retido com `origem_no` e `id_local`, e o nó de origem só mapeia o id global.
  - O broker aceita mensagens de até 400 KB por causa da foto.

Antes de cadastrar, o servidor compara a foto com a galeria. Se a pessoa parecer já cadastrada (cosseno ≥ 0,50), devolve 409, e o cadastro só segue com `forcar=true`.

Configuração em `~/Workspace/porteiro-iot/central.env` no servidor (permissão 600, fora do Git):
- `CENTRAL_ADMIN_SENHA`
- `CENTRAL_CHAVE_FOTOS`
- `MQTT_*`

Os dados (SQLite e fotos cifradas) ficam em `~/Workspace/porteiro-iot/dados-central/`.

```bash
# implantar (no servidor)
cd ~/Workspace/porteiro-iot/servidor && docker build -t porteiro-central .
docker rm -f porteiro-central; docker run -d --name porteiro-central --restart unless-stopped --network host \
  --user 1000:1000 --env-file ../central.env -v ~/Workspace/porteiro-iot/dados-central:/dados porteiro-central
# testes (no Mac, com o LFW em ../dados/lfw)
.venv/bin/python -m pytest tests -q
```

## `grafana/`: dashboard de acessos (etapa 3)

Grafana 11.6 em Docker no servidor (`porteiro-grafana`, `--restart unless-stopped`).

- **Acesso:** `https://decode-optiplex-7010.tail9ca988.ts.net:8444`, só pela tailnet, com login próprio. A senha fica em `~/Workspace/porteiro-iot/grafana.env`, fora do Git.
- **Fonte de dados:** o plugin `frser-sqlite-datasource` lê o mesmo SQLite da central, sem um segundo banco.
- **Provisionamento:** datasource e dashboard ficam versionados em `grafana/provisioning/`. O dashboard não é editável pela interface: para mudar, edite o JSON e reinicie o contêiner.

| Painel | O que mostra |
|---|---|
| Indicadores | Acessos, liberados e negados no período; pessoas e tags ativas; latência média do reconhecimento no S3 |
| Acessos por dia | Barras empilhadas por método (face × RFID) e resultado (liberado × negado) |
| Acessos por pessoa | Ranking com face, RFID, liberados, negados e último acesso |
| Linha do tempo | Eventos individuais: hora, pessoa, método, resultado, similaridade, pessoas na cena, latência e nó |
| Saúde dos nós | Estado (status retido + LWT), versão, cadastros, sincronizados, último reset e PSRAM livre |
| Mapa de calor | Acessos por hora do dia × dia da semana |
| Ocupação | Pessoas na cena (`pedestrian_detect`) nas consultas que geraram evento |
| Negados e desconhecidos por dia | Rostos desconhecidos e tags negadas |

O período vem das variáveis globais `${__from:date:seconds}` e `${__to:date:seconds}`. A macro `$__unixEpochFrom()` do plugin não é expandida no backend.

```bash
docker run -d --name porteiro-grafana --restart unless-stopped --user 1000:1000 -p 127.0.0.1:3000:3000 \
  --env-file ~/Workspace/porteiro-iot/grafana.env -e TZ=America/Sao_Paulo -e GF_INSTALL_PLUGINS=frser-sqlite-datasource \
  -e GF_USERS_ALLOW_SIGN_UP=false -v ~/Workspace/porteiro-iot/grafana-dados:/var/lib/grafana \
  -v ~/Workspace/porteiro-iot/servidor/grafana/provisioning/datasources:/etc/grafana/provisioning/datasources:ro \
  -v ~/Workspace/porteiro-iot/servidor/grafana/provisioning/dashboards:/etc/grafana/provisioning/dashboards:ro \
  -v ~/Workspace/porteiro-iot/dados-central:/dados grafana/grafana-oss:11.6.0
```

## `s1/`: embeddings do servidor compatíveis com os da placa

O servidor reproduz o pipeline de reconhecimento da placa a partir dos próprios modelos do firmware (`modelos/*.espdl`, copiados de `firmware/s3-porteiro/managed_components`):

| Arquivo | O que faz |
|---|---|
| `ler_espdl.py` | Lê o formato EDL2 do ESP-DL (FlatBuffers; `gen/` foi gerado com `flatc --python` a partir do `espdl.fbs` do ESP-DL). |
| `mfn_esp.py` | Executa os grafos int8 em NHWC (Conv com ReLU fundida, PRelu, Add, Concat) re-quantizando cada tensor no expoente do modelo. Desfaz o layout de filtro do ESP-PPQ para o S3 (blocos de 16 canais de saída). |
| `pipeline_esp.py` | Detector MSR (160×120) + MNP (48×48), redimensionamento e warp por vizinho mais próximo como no `ImageTransformer`, alinhamento de similaridade (Umeyama) com o gabarito 112×112, entrada BGR e normalização (x − 127,5)/127,5. |
| `s1_avaliacao.py` | Teste funcional: galeria gerada no servidor, consultas geradas na placa (LFW, 22/out) e decisões no limiar 0,50 do porteiro. |

Armadilhas encontradas (cada uma derrubava o cosseno servidor × placa para cerca de 0):
1. **Layout dos filtros:** as dimensões gravadas dizem HWIO, mas a memória está em `(N/16, H, W, C, 16)` (depthwise: `(C/16, H, W, 16)`), e o resto que não fecha 16 fica sem bloco.
2. **ReLU fundida:** no MSR, a ativação vem como atributo da Conv.
3. **Ordem de cor:** a entrada é BGR (`rgb_swap=true` no `ImagePreprocessor`).

Por padrão, o pipeline roda com ONNX Runtime sobre os `modelos/*.onnx` (variante P4 do [protocolo](../docs/protocolo-experimentos.md)), sem PyTorch. Os `.onnx` são gerados uma vez a partir dos `.espdl` por `x2/exportar_onnx.py`. O executor int8 em PyTorch (`mfn_esp.py`, com `backend="torch"`) fica para os experimentos.

```bash
uv venv .venv && uv pip install -r requirements.txt        # produção (~180 MB)
uv pip install -r requirements-dev.txt                     # experimentos e testes (inclui torch e onnx)
cd s1 && ../.venv/bin/python s1_avaliacao.py --jsonl ../../dados/placa_mbf_parcial.jsonl --lfw ../../dados/lfw
```

## Broker Mosquitto (S2)

Roda em Docker no servidor (`porteiro-mosquitto`, `--network host`, `--restart unless-stopped`). A configuração fica em `~/Workspace/porteiro-iot/mosquitto/`, fora do Git:

- **Porta 8883 (TLS 1.2)** com CA própria. O certificado vale para o IP da rede local, o IP e o nome da tailnet e `localhost`.
- **Porta 1883 só em 127.0.0.1**, para serviços locais e um eventual túnel.
- **Sem acesso anônimo.** Cada cliente tem um usuário e uma ACL:

| Usuário | Lê | Publica |
|---|---|---|
| `servidor` | `porteiro/#` | `porteiro/#` |
| `porteiro-s3` | `porteiro/cadastros/#`, `porteiro/porta/comando`, `porteiro/rfid/decisao`, `porteiro/rfid/autorizadas` | `porteiro/porteiro-s3/status`, `porteiro/eventos`, `porteiro/cadastros/novo`, `porteiro/porta/status`, `porteiro/rfid/leitura` |
| `atuador` | `porteiro/eventos` | `porteiro/atuador/status` (do plano antigo, nó WROOM por MQTT; sem uso desde a etapa 4) |

As senhas ficam em `mosquitto/senhas.env` no servidor (permissão 600). A CA pública (`certs/ca.crt`) é a que vai para o firmware.
