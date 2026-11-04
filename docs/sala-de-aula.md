# Porteiro da sala de aula — especificação e contratos (v3, 04/nov/2026)

## Problema e usuários

O porteiro **restringe a entrada de alunos numa sala de aula aos horários das turmas**. Usuários:

| Perfil | O que faz |
|---|---|
| **Coordenação (admin)** | Cria os professores, cadastra rostos e tags, vê tudo, abre a porta remotamente |
| **Professor** | Gerencia as **suas turmas**: carrega a lista de alunos exportada do SIGAA, define os horários semanais e cria **exceções** (liberar a sala num feriado ou fora do horário; ou bloquear uma aula cancelada) |
| **Aluno** | Entra pelo rosto (página do porteiro) ou pela tag RFID, **só no horário da sua turma** |

## Regra de acesso (decidida no gateway, o ESP32-S3)

Para a pessoa `p` no instante `t`, no fuso `America/Sao_Paulo` (UTC−3, sem horário de verão):

1. `p` está em `livres` (professores e coordenação) → **liberado**, motivo `livre`.
2. Para cada turma que contém `p`:
   - uma exceção `bloquear` cobre `t` → essa turma não libera (motivo `aula_cancelada`);
   - uma exceção `liberar` cobre `t` → **liberado**, motivo `excecao`;
   - a data de `t` é **feriado** (lista que o próprio S3 consultou na API) → essa turma não libera (motivo `feriado`);
   - um horário semanal da turma cobre `t`, com tolerância de `antes` min antes e `depois` min depois → **liberado**, motivo `horario`.
3. Nenhuma turma liberou → **negado**, com o motivo mais específico encontrado (`aula_cancelada` > `feriado` > `fora_do_horario`). `sem_turma` se `p` não está em nenhuma turma; `desconhecido` se o rosto ou a tag não são reconhecidos.
4. **Falha segura:**
   - **sem relógio válido** (SNTP ainda não sincronizou) → só `livres` entram; os demais ficam negados com motivo `sem_relogio`;
   - **sem política** → usa a última guardada na flash; sem nenhuma, todos ficam negados com motivo `sem_politica` (inclusive `livres`, que vêm na própria política);
   - **sem feriados** (API fora e sem cache) → trata o dia como **não feriado** e registra `feriados_ok=false` no evento. Escolha consciente: o horário da turma continua valendo; a falha fica visível no painel.

## Contrato MQTT (novos e alterados)

| Tópico | Publica | Assina | Retido | Conteúdo |
|---|---|---|---|---|
| `porteiro/politica` | central | S3 | sim | ver abaixo |
| `porteiro/contexto/config` | central | S3 | sim | `{"feriados_url": "https://brasilapi.com.br/api/feriados/v1/{ano}"}` — `{ano}` é substituído. Trocar a URL é o **cenário alterado da API** (aponta para a API simulada da central) |
| `porteiro/contexto/feriados` | S3 | central | sim | `{"ano":2026,"url":"...","ok":true,"consultado_em":<epoch>,"feriados":[{"date":"2026-11-20","name":"Dia da Consciência Negra"}]}` |
| `porteiro/eventos` | S3 | central | não | acrescenta `motivo`, `turma_id` (ou null), `uid` (RFID), `feriados_ok`; agora vale para `metodo` `face` **e** `rfid` |
| `porteiro/porta/sensor` | S3 (repassando o nó) | central | não | `{"ts":<epoch>,"distancia_cm":87,"presenca":true,"aproximacoes":12,"passagens":9,"modo":1}` |
| `porteiro/porta/status` | S3 | central | sim | como antes, mais `modo` |

**O RFID passa a ser decidido no S3**, pela política e pela tabela de tags. O S3 deixa de publicar `porteiro/rfid/leitura`, e a central deixa de publicar `porteiro/rfid/decisao`, `porteiro/rfid/autorizadas` e o `ABRIR` por RFID. A central só registra. O `ABRIR` remoto (`porteiro/porta/comando`, publicado pelo painel) continua.

### `porteiro/politica`

```json
{
  "versao": 17,
  "gerado_em": 1793750400,
  "sala": "Sala de aula",
  "tolerancia_min": {"antes": 15, "depois": 15},
  "livres": [1, 2],
  "tags": {"04A1B2C3": 7},
  "turmas": [
    {
      "id": 3,
      "codigo": "PPMEC0166 - T03",
      "nome": "Tópicos Avançados em Sistemas Mecatrônicos 3",
      "professor": "Jones Yudi Mori",
      "horarios": [{"dia": 2, "inicio": "10:00", "fim": "11:50"}, {"dia": 4, "inicio": "10:00", "fim": "11:50"}],
      "pessoas": [7, 8, 9],
      "excecoes": [{"data": "2026-11-20", "inicio": "10:00", "fim": "11:50", "tipo": "liberar"}]
    }
  ]
}
```

- `dia`: 0 = domingo … 6 = sábado. Horas no fuso de Brasília.
- Uma turma pode trazer `tolerancia_min` própria, que substitui a global só para ela. A central só envia o campo quando o professor muda a tolerância da turma.
- `pessoas` e `livres` são ids de `pessoas` da central, os mesmos dos cadastros retidos `porteiro/cadastros/<id>`.
- Tamanho esperado: uma turma de 60 alunos ocupa ~0,5 KB; o S3 aceita até 16 KB.

## Contrato LoRa (enlace v2, tipos novos)

| Tipo | Sentido | Dados |
|---|---|---|
| `ENLACE_SENSOR = 6` | porta → porteiro | `enlace_sensor_t`: `distancia_cm` u16 (0xFFFF = sem leitura), `presenca` u8, `aproximacoes` u16, `passagens` u16, `modo` u8 (o modo que a porta está aplicando). Enviado a cada mudança de presença e a cada 15 s com presença; sem presença, junto do ritmo do STATUS. |
| `ENLACE_MODO = 7` | porteiro → porta | `[modo u8]`: 0 = **sala fechada** (fora do horário, feriado ou aula cancelada), 1 = **aula em andamento** (alguma turma no horário ou em exceção de liberar), 2 = **sem política/relógio** (falha segura). Enviado quando o modo muda e a cada 60 s. Sem ACK. |

O modo da sala ignora as pessoas: é "existe alguma turma liberando a sala agora?". Quem decide a entrada continua sendo a regra por pessoa.

## Decisões locais do nó da porta (borda)

| Situação | Decisão local |
|---|---|
| Aproximação (distância < `PORTA_PRESENCA_CM`, padrão 80 cm, por 2 leituras) | modo 1: LED azul piscando ("aproxime o rosto ou a tag"); modo 0: LED vermelho e um bip curto ("sala fechada"); modo 2: LED vermelho piscando lento |
| Porta aberta e passagem detectada (presença que some depois de aparecer) | tranca **1 s depois da passagem**, sem esperar os 3 s; conta `passagens` |
| Presença por mais de 30 s sem ABRIR | registra (o porteiro publica) e não aciona nada |
| Nenhum quadro do porteiro por 2 min | modo seguro: porta trancada, LED vermelho piscando lento; continua aceitando um ABRIR válido |

## Medição: HC-SR04 (kit do carrinho)

- Distância por ultrassom, em cm, mediana de 5 leituras a cada 200 ms.
- Alimentação de 5 V. **O pino ECHO é de 5 V: usar divisor de tensão (1 kΩ + 2 kΩ) para 3,3 V** no GPIO do ESP32.
- Sem o sensor ligado (ECHO sem resposta), o nó marca `distancia_cm = 0xFFFF` e desliga as decisões que dependem dele.
