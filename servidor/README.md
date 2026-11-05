# Servidor do porteiro (cadastro web + broker MQTT)

Camada de servidor do porteiro IoT. A página de cadastro gera os embeddings fora do ESP e os distribui por MQTT aos nós.
Ver o backlog da entrega no repositório de planejamento (`projeto/backlog-entrega.md`, etapas 0 e 1) e a especificação da sala de aula em [`docs/sala-de-aula.md`](../docs/sala-de-aula.md).

Servidor de destino: Linux 24/7 do autor (Ubuntu 24.04, Docker, Tailscale), em `~/Workspace/porteiro-iot/`.

## `central/`: servidor central (etapa 1 + sala de aula, nov/2026)

FastAPI + SQLite + ponte MQTT, em Docker no servidor (`porteiro-central`, `--network host`, `--restart unless-stopped`).
A especificação e os contratos da sala de aula estão em [`docs/sala-de-aula.md`](../docs/sala-de-aula.md).

- **Acesso ao painel:** `https://decode-optiplex-7010.tail9ca988.ts.net:8443`, só pela tailnet (`tailscale serve`), com login HTTP Basic por usuário.
- **Ouve:** o uvicorn fica em 127.0.0.1:8090. A API simulada de feriados tem um listener próprio na rede local (ver abaixo).
- **Fala com o broker:** pelo listener local 127.0.0.1:1883, com o usuário `servidor`.

| Arquivo | O que faz |
|---|---|
| `app.py` | API e página: usuários e permissões, pessoas (com matrícula), tags, turmas, horários, alunos do SIGAA, exceções, feriados, API simulada, status da sala, eventos, sensor, nós e `/api/saude` |
| `banco.py` | SQLite (esquema abaixo). A migração só acrescenta tabelas e colunas: o banco de produção abre sem perder dados |
| `politica.py` | Monta o JSON de `porteiro/politica` e tem a **regra de referência** do S3 (`decidir`, `avaliar_sala`), usada no painel e nos testes |
| `sigaa.py` | Leitura do CSV da lista de participantes exportada do SIGAA |
| `senhas.py` | Hash de senha com `hashlib.scrypt` (n=2^14, r=8, p=1) e sal aleatório de 16 B |
| `simulada.py` | API simulada de feriados (formato da BrasilAPI) e o listener HTTP mínimo da rede local |
| `fotos.py` | Foto reencodada como a página do celular (≤ 640 px, q85) e cifrada em repouso (Fernet) |
| `embeddings.py` | Embedding gerado no servidor (modo B): `PipelineEsp` com ONNX Runtime. Exige exatamente um rosto |
| `mqtt.py` | Contrato MQTT, detalhado abaixo |
| `estatico/index.html` | Painel (HTML + JS puro): visão geral com a regra e o status da sala, turmas, feriados e exceções, acessos; e, para a coordenação, professores, pessoas e dispositivos |

### Perfis e permissões

| Perfil | Pode |
|---|---|
| **Coordenação** (`admin`) | Tudo: professores, pessoas (rosto, matrícula), tags, dispositivos, abrir a porta, URL de feriados, API simulada, todas as turmas e todos os acessos |
| **Professor** | Só as próprias turmas: criar, editar, horários, carregar alunos do SIGAA, exceções, excluir; vê os acessos e o status só dessas turmas. Recebe 403 em turma de outro professor e em tudo da coordenação |

- O admin do `.env` (`CENTRAL_ADMIN_USUARIO`/`CENTRAL_ADMIN_SENHA`) continua valendo: vira uma linha de `usuarios` com perfil `admin` e `senha_hash` nulo (a senha continua sendo a do `.env`).
- Os demais usuários são criados pela coordenação no painel, com senha guardada como hash scrypt. Cada um troca a própria senha em "Trocar minha senha".
- Um usuário pode ser **vinculado a uma pessoa** (rosto/tag): essa pessoa entra em `livres` e passa a qualquer hora.

### Modelo de dados

| Tabela | Campos principais |
|---|---|
| `pessoas` | id, nome, **matricula** (única quando preenchida), ativo, consentimento_em. Fotos, embeddings e tags como antes |
| `usuarios` | login, nome, email, perfil `admin`/`professor`, senha_hash, pessoa_id, ativo |
| `turmas` | codigo (SIGAA, único), nome, professor_id, tolerancia_antes, tolerancia_depois |
| `horarios` | turma_id, dia (0 = domingo … 6 = sábado), inicio, fim (HH:MM, Brasília) |
| `alunos` | turma_id, matricula, nome, email. Vínculo com `pessoas` **pela matrícula** |
| `excecoes` | turma_id, data, inicio, fim, tipo `liberar`/`bloquear`, motivo, criado_por |
| `feriados` | data, nome, ano, url, consultado_em: cache do que o S3 publicou |
| `feriados_simulados` | data, nome, tipo: a API simulada |
| `leituras_sensor` | ts; barreira de laser: estado (`livre`/`cortado`/`falha`), luz_mv, contraste_mv, cortes, ultimo_ms, rssi_dbm. `presenca` (1 = feixe cortado) e `aproximacoes` (= cortes) continuam preenchidas |
| `eventos` | como antes, mais **motivo**, **turma_id**, **uid** e **feriados_ok**; `metodo` `face` ou `rfid` |
| `contexto` | chave/valor: `politica_versao`, `politica_publicada`, `feriados_url`, `feriados_status` |

### Endpoints

Login HTTP Basic em tudo, menos `/api/saude` e `GET /api/simulada/feriados/{ano}`. (C) = só coordenação.

| Método e caminho | O que faz |
|---|---|
| `GET /api/eu`, `PUT /api/eu/senha` | Usuário logado; troca da própria senha |
| `GET/POST /api/usuarios`, `PUT/DELETE /api/usuarios/{id}` (C) | Professores e coordenação; `pessoa_id` vincula o rosto/tag |
| `GET/POST /api/pessoas`, `PUT/DELETE /api/pessoas/{id}`, `GET /api/pessoas/{id}/foto` (C) | Cadastro com foto, consentimento, tag e **matrícula** |
| `POST /api/pessoas/{id}/tags`, `DELETE /api/tags/{uid}` (C) | Tags RFID |
| `GET/POST /api/turmas`, `GET/PUT/DELETE /api/turmas/{id}` | Turmas (o professor só vê e altera as dele) |
| `PUT /api/turmas/{id}/horarios` | Substitui os horários semanais |
| `GET /api/turmas/{id}/alunos`, `DELETE /api/turmas/{id}/alunos/{matricula}` | Alunos, com `tem_rosto` e `tem_tag` |
| `POST /api/turmas/{id}/alunos/sigaa` | Upload do CSV (`arquivo`, `substituir`); devolve o relatório |
| `POST /api/turmas/{id}/alunos` (C) | Vincula uma pessoa cadastrada sem CSV: `{pessoa_id, matricula?}`. Usa a matrícula da pessoa (409 se o corpo trouxer outra); sem matrícula, grava a do corpo (409 se já for de outra pessoa) ou gera a interna `P<id com 4 dígitos>` (ex. `P0007`). 201 com o aluno como no `GET`; 200 com `ja_estava: true` se ela já estava na turma |
| `GET /api/excecoes`, `POST /api/turmas/{id}/excecoes`, `DELETE /api/excecoes/{id}` | Exceções (a partir de hoje; `?todas=true` para o histórico) |
| `GET /api/feriados` | Próximos feriados do cache, URL atual e estado da última consulta do S3 |
| `GET /api/contexto`, `PUT /api/contexto` (C) | `feriados_url`; o PUT publica `porteiro/contexto/config` |
| `GET /api/simulada/feriados/{ano}` | **Sem login.** API simulada, formato BrasilAPI `[{date, name, type}]` |
| `GET/POST /api/simulada/feriados`, `DELETE /api/simulada/feriados/{data}`, `POST /api/simulada/feriados/copiar` (C) | Edita a simulada; `copiar` semeia com o cache real |
| `GET /api/politica`, `POST /api/politica/publicar` (C) | Política atual; republica com versão nova |
| `GET /api/sala/agora` | Modo da sala (1 aula em andamento, 0 fechada) e o motivo por turma, próxima aula, porteiro online, última leitura da barreira, `porta` (`modo` e `passagens` do status da porta) |
| `GET /api/eventos` | Acessos (professor: só das turmas dele) |
| `GET /api/sensor`, `GET /api/nos`, `POST /api/porta/abrir` (C) | Leituras da barreira de laser, nós, ABRIR remoto |

### Carga de alunos do SIGAA

O SIGAA não tem API pública, então o professor exporta a lista de participantes da turma e envia o CSV no painel (o passo a passo está na própria tela).

- **Formato aceito:**
  - separador `;` ou `,`;
  - UTF-8 (com ou sem BOM) ou Latin-1;
  - linhas de título antes do cabeçalho;
  - colunas detectadas pelo nome: `Matrícula`/`Matricula`, `Nome`/`Discente`, `E-mail`/`Email`;
  - linhas vazias são ignoradas; linhas sem matrícula, com matrícula inválida ou repetida vão para `ignorados`.
- **Upsert por matrícula:** reenviar não duplica. Com `substituir=true`, quem não está no arquivo sai da turma.
- **Relatório:** `novos`, `atualizados`, `sem_alteracao`, `ignorados` (linha e motivo), `ausentes_no_arquivo`, `sem_rosto` e `sem_tag`.
- Exemplo: [`tests/sigaa_exemplo.csv`](tests/sigaa_exemplo.csv) (Latin-1, `;`, com título).
- O aluno entra quando existe uma pessoa com a **mesma matrícula** (cadastro de rosto pela coordenação). A tag é opcional e fica ligada à pessoa.
- Sem CSV, a coordenação também vincula uma pessoa já cadastrada direto no painel: "Adicionar pessoa" na tela da turma ou "Turmas" na lista de Pessoas (`POST /api/turmas/{id}/alunos`).

### Contrato MQTT implementado em `mqtt.py`

| Tópico | Sentido | Retido | Conteúdo |
|---|---|---|---|
| `porteiro/cadastros/<id>` | central → S3 | sim | `{id, nome, versao_modelo, emb}`; vazio = exclusão. Republicados ao conectar; retidos órfãos são limpos |
| `porteiro/cadastros/novo` | S3 → central | não | Cadastro feito na página do S3 (origem `s3`); a central republica o retido com `origem_no` e `id_local` |
| `porteiro/politica` | central → S3 | sim | Política do contrato. `versao` cresce a cada mudança (turmas, horários, alunos, exceções, pessoas, tags, usuários). Ao reconectar, republica a versão atual |
| `porteiro/contexto/config` | central → S3 | sim | `{"feriados_url": "…/{ano}"}` |
| `porteiro/contexto/feriados` | S3 → central | sim | Consulta do S3. Com `ok=true`, substitui o cache do ano; com `ok=false`, mantém o cache e registra a falha |
| `porteiro/eventos` | S3 → central | não | Rosto **e** RFID, com `motivo`, `turma_id`, `uid` e `feriados_ok`. A central só registra. Sem relógio no S3 (ts < 2020), vale a hora da central |
| `porteiro/porta/sensor` | S3 → central | não | Barreira de laser (ESP32-C3), repassada pelo S3 a cada mudança do feixe e a cada 30 s: `{ts, estado, luz_mv, contraste_mv, cortes, ultimo_ms, uptime_s, rssi_dbm}`, `estado` = `livre`, `cortado` ou `falha`. Grava em `leituras_sensor`; campos ausentes ou nulos ficam nulos, `ts` nulo vale a hora da central. |
| `porteiro/+/status` | nós → central | sim | Estado dos nós (o da porta traz `modo` e `passagens`, as passagens pela porta aberta contadas pela porta) |
| `porteiro/porta/comando` | central → S3 | não | `ABRIR`, só pelo botão do painel |

- **Decisão de RFID saiu da central:** o S3 decide pela política (campo `tags`).
  - A central não assina mais `porteiro/rfid/leitura`.
  - Também não publica mais `porteiro/rfid/decisao`, `porteiro/rfid/autorizadas` nem o `ABRIR` por RFID.
  - Ao conectar, ela apaga o retido antigo de `porteiro/rfid/autorizadas`.
- **Tolerância:** a global vai em `tolerancia_min` (`CENTRAL_TOLERANCIA_ANTES`/`_DEPOIS`, padrão 15).
  - Uma turma com tolerância diferente leva também `tolerancia_min` dentro do objeto da turma. É um campo opcional, e o S3 deve preferir esse valor ao global.
- **Exceções:** a política só leva exceções de ontem em diante, para o JSON ficar pequeno.
  - Teste com 4 turmas de 60 alunos e 240 tags: abaixo de 16 KB. A central registra um erro no log se passar do limite.

Antes de cadastrar, o servidor compara a foto com a galeria. Se a pessoa parecer já cadastrada (cosseno ≥ 0,50), devolve 409, e o cadastro só segue com `forcar=true`.

### Feriados e o cenário alterado da API

1. **O S3 consome o serviço web:** ele lê a `feriados_url` retida em `porteiro/contexto/config`, consulta a API (padrão BrasilAPI `https://brasilapi.com.br/api/feriados/v1/{ano}`) e publica o resultado em `porteiro/contexto/feriados`. A central só guarda o cache e mostra no painel ("consultados pelo porteiro na BrasilAPI em …").
2. **API simulada:**
   - A central serve `GET /api/simulada/feriados/{ano}` no **mesmo formato** da BrasilAPI.
   - A coordenação edita as datas no painel, por exemplo "Marcar amanhã como feriado" ou "Copiar os feriados reais".
   - Depois troca a fonte para "API simulada da central". A central publica a nova URL, o S3 consulta de novo e passa a tratar o dia como feriado.
3. **Como o S3 alcança a simulada:**
   - O S3 não roda Tailscale, e o uvicorn só ouve em 127.0.0.1.
   - Por isso, com `CENTRAL_SIMULADA_PORTA` definida, a central abre um listener HTTP mínimo em `0.0.0.0:<porta>` que responde **só** `GET /api/simulada/feriados/{ano}`, sem login e sem nada do painel. Como o contêiner roda com `--network host`, a porta fica na LAN do servidor.
   - No `central.env`:
     ```
     CENTRAL_SIMULADA_PORTA=8095
     CENTRAL_SIMULADA_URL=http://<IP-LAN-do-servidor>:8095/api/simulada/feriados/{ano}
     ```
     O IP é o mesmo do `MQTT_URI` do `secrets.h` do S3.
   - Se o servidor tiver firewall ativo, liberar só a LAN: `sudo ufw allow from 192.168.0.0/24 to any port 8095 proto tcp`.
   - **Limitação:** a simulada na LAN é **HTTP sem TLS**. O dado é público e só de leitura, então é aceitável para a demonstração, mas alguém na rede local pode forjar a resposta, o que é o próprio "cenário alterado". O firmware precisa aceitar `http://` para essa URL (a BrasilAPI continua em HTTPS).
4. **Sem feriados** (API fora e sem cache): o S3 trata o dia como normal e manda `feriados_ok=false` no evento. O painel marca esses acessos com "sem feriados" e avisa quando a última consulta falhou.

### Configuração e execução

Configuração em `~/Workspace/porteiro-iot/central.env` no servidor (permissão 600, fora do Git):
- `CENTRAL_ADMIN_USUARIO` (padrão `admin`), `CENTRAL_ADMIN_SENHA`
- `CENTRAL_CHAVE_FOTOS`
- `MQTT_*`
- opcionais:
  - `CENTRAL_SALA` (padrão "Sala de aula");
  - `CENTRAL_TOLERANCIA_ANTES` e `CENTRAL_TOLERANCIA_DEPOIS` (padrão 15);
  - `CENTRAL_SIMULADA_PORTA` e `CENTRAL_SIMULADA_URL`.

Os dados (SQLite e fotos cifradas) ficam em `~/Workspace/porteiro-iot/dados-central/`. O banco atual é migrado sozinho na primeira subida (só `CREATE TABLE IF NOT EXISTS` e `ALTER TABLE ADD COLUMN`). Mesmo assim, faça uma cópia do `central.sqlite3` antes.

```bash
# implantar (no servidor)
cp ~/Workspace/porteiro-iot/dados-central/central.sqlite3 ~/Workspace/porteiro-iot/dados-central/central.sqlite3.bak
cd ~/Workspace/porteiro-iot/servidor && docker build -t porteiro-central .
docker rm -f porteiro-central; docker run -d --name porteiro-central --restart unless-stopped --network host \
  --user 1000:1000 --env-file ../central.env -v ~/Workspace/porteiro-iot/dados-central:/dados porteiro-central
# rodar no Mac, sem broker, com dados temporários
CENTRAL_DADOS=/tmp/central-teste CENTRAL_CHAVE_FOTOS=$(.venv/bin/python -c "from cryptography.fernet import Fernet; print(Fernet.generate_key().decode())") \
  CENTRAL_ADMIN_SENHA=teste MQTT_SENHA=x CENTRAL_SIMULADA_PORTA=8095 .venv/bin/python -m uvicorn central.app:app --port 8090
```

### Testes

```bash
cd servidor && uv venv .venv && uv pip install -r requirements-dev.txt   # uma vez
.venv/bin/python -m pytest tests -q
```

- `tests/test_sala.py` (sem LFW e sem ONNX, com extrator falso) cobre:
  - permissões professor × coordenação, hash de senha e usuário desativado;
  - importação do SIGAA (Latin-1/`;` com título, UTF-8/`,`, upsert, `substituir`, relatório);
  - formato da política do contrato, versão crescente e retida, limite de 16 KB, publicação a cada mudança;
  - regra de referência (livre, horário ±15, exceções, feriado, aula cancelada, prioridade de motivos, sem relógio) e status da sala;
  - exceções, cache de feriados vindo do S3, API simulada (no app e no listener da LAN) e troca de URL;
  - eventos com motivo/`uid`/`feriados_ok`, leituras da barreira de laser (payload completo, sem estado e com campos nulos), status da porta com `passagens` e migração de um banco antigo.
- `tests/test_central.py` exige o LFW em `../dados/lfw` e cobre cadastro, duplicata, exclusão em cascata e a ponte MQTT.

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
| Acessos negados por motivo | Barras por dia com o motivo informado pelo S3 (fora do horário, feriado, aula cancelada, sem turma, desconhecido, sem relógio) |
| Acessos por turma | Liberados no horário, por exceção, negados, negados em feriado e alunos distintos que entraram |
| Barreira de laser: estado do feixe | Linha do tempo do feixe: livre, alguém na porta (cortado) ou falha |
| Barreira de laser: contraste | `contraste_mv` ao longo do tempo, com o limiar de 230 mV |
| Cortes do feixe por hora | `MAX − MIN` do contador de cortes em cada hora (acumulado desde o boot da barreira) |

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
| `porteiro-s3` | `porteiro/cadastros/#`, `porteiro/porta/comando`, `porteiro/politica`, `porteiro/contexto/config` | `porteiro/porteiro-s3/status`, `porteiro/eventos`, `porteiro/cadastros/novo`, `porteiro/porta/status`, `porteiro/porta/sensor`, `porteiro/contexto/feriados` |
| `atuador` | `porteiro/eventos` | `porteiro/atuador/status` (do plano antigo, nó WROOM por MQTT; sem uso desde a etapa 4) |

**Sala de aula (nov/2026): linhas a acrescentar na ACL do servidor**

O arquivo `mosquitto/acl` fica fora do Git. Acrescente no bloco `user porteiro-s3`:

```
topic read porteiro/politica
topic read porteiro/contexto/config
topic write porteiro/contexto/feriados
topic write porteiro/porta/sensor
```

- **Linhas que podem sair do bloco `porteiro-s3`:** o RFID agora é decidido no S3.
  ```
  topic read porteiro/rfid/decisao
  topic read porteiro/rfid/autorizadas
  topic write porteiro/rfid/leitura
  ```
- **Usuário `servidor`:** nada a acrescentar, desde que a ACL seja `topic readwrite porteiro/#`. Se estiver por tópico, acrescente:
  ```
  topic write porteiro/politica
  topic write porteiro/contexto/config
  topic read porteiro/contexto/feriados
  topic read porteiro/porta/sensor
  ```
- Depois de editar, recarregue o broker: `docker kill -s HUP porteiro-mosquitto`.

As senhas ficam em `mosquitto/senhas.env` no servidor (permissão 600). A CA pública (`certs/ca.crt`) é a que vai para o firmware.
