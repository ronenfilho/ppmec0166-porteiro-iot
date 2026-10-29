# Servidor do porteiro (cadastro web + broker MQTT)

Camada de servidor do porteiro IoT. A página de cadastro gera os embeddings fora do ESP e os distribui por MQTT aos nós.
Ver o backlog da entrega no repositório de planejamento (`projeto/backlog-entrega.md`, etapa 0).

Servidor de destino: Linux 24/7 do autor (Ubuntu 24.04, Docker, Tailscale), em `~/Workspace/porteiro-iot/`.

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

```bash
python3 -m venv .venv && .venv/bin/pip install -r servidor/requirements.txt
cd servidor/s1 && ../../.venv/bin/python s1_avaliacao.py --jsonl ../../dados/placa_mbf_parcial.jsonl --lfw ../../dados/lfw
```

## Broker Mosquitto (S2)

Roda em Docker no servidor (`porteiro-mosquitto`, `--network host`, `--restart unless-stopped`). A configuração fica em `~/Workspace/porteiro-iot/mosquitto/`, fora do Git:

- **Porta 8883 (TLS 1.2)** com CA própria. O certificado vale para o IP da rede local, o IP e o nome da tailnet e `localhost`.
- **Porta 1883 só em 127.0.0.1**, para serviços locais e um eventual túnel.
- **Sem acesso anônimo.** Cada cliente tem um usuário e uma ACL:

| Usuário | Lê | Publica |
|---|---|---|
| `servidor` | `porteiro/#` | `porteiro/#` |
| `porteiro-s3` | `porteiro/cadastros/#` | `porteiro/porteiro-s3/status`, `porteiro/eventos` |
| `atuador` | `porteiro/eventos` | `porteiro/atuador/status` |

As senhas ficam em `mosquitto/senhas.env` no servidor (permissão 600). A CA pública (`certs/ca.crt`) é a que vai para o firmware.
