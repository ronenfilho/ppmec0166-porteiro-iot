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
| `porteiro/porta/sensor` | S3 (repassando a barreira) | central | não | `{"ts":<epoch ou null>,"estado":"livre","luz_mv":405,"contraste_mv":424,"cortes":12,"ultimo_ms":1600,"uptime_s":3600,"rssi_dbm":-60}`. `estado`: `livre`, `cortado` ou `falha`. Um por quadro BARREIRA (a cada mudança e a cada 30 s) |
| `porteiro/porta/status` | S3 | central | sim | como antes, mais `modo` e `passagens` (contadas pela porta) |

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

Três nós com a mesma chave: porteiro (S3, origem 1), porta (DevKit, origem 2) e **barreira (ESP32-C3, origem 3)**.

| Tipo | Sentido | Dados |
|---|---|---|
| `ENLACE_MODO = 7` | porteiro → porta | `[modo u8]`: 0 = **sala fechada** (fora do horário, feriado ou aula cancelada), 1 = **aula em andamento** (alguma turma no horário ou em exceção de liberar), 2 = **sem política/relógio** (falha segura). Enviado quando o modo muda e a cada 60 s. Sem ACK. |
| `ENLACE_BARREIRA = 8` | barreira → todos | `enlace_barreira_t`: `estado` u8 (0 livre, 1 cortado, 2 falha), `luz_mv` u16, `contraste_mv` u16, `cortes` u16, `ultimo_ms` u16, `uptime_s` u32. Enviado a cada mudança de estado e a cada 30 s. Sem ACK. A porta e o S3 recebem o mesmo quadro. |
| `ENLACE_STATUS = 3` | porta → porteiro | como antes, mais `passagens` u16 e `modo` u8 (o modo que a porta aplica) |

O modo da sala ignora as pessoas: é "existe alguma turma liberando a sala agora?". Quem decide a entrada continua sendo a regra por pessoa.

## Decisões locais

| Nó | Situação | Decisão local |
|---|---|---|
| Barreira | contraste abaixo de 230 mV em 2 leituras seguidas | feixe **cortado**: envia BARREIRA na hora |
| Barreira | contraste de volta acima de 230 mV em 2 leituras | feixe **livre**: envia BARREIRA com a duração do corte |
| Barreira | cortado por mais de 10 s | **falha** (laser desalinhado, apagado ou obstruído): continua medindo e volta a livre quando o feixe volta |
| Porta | feixe cortado com a porta fechada | modo 1: LED azul piscando ("aproxime o rosto ou a tag"); modo 0: LED vermelho e um bip curto ("sala fechada"); modo 2: LED vermelho piscando lento |
| Porta | porta aberta, feixe cortado e depois livre | **passagem**: tranca 1 s depois, sem esperar os 5 s da abertura; conta `passagens` |
| Porta | barreira em falha ou sem quadros da barreira por 90 s | desliga as decisões que dependem dela (a porta continua abrindo e trancando pelo tempo) |
| Porta | nenhum quadro do porteiro por 2 min | modo seguro: porta trancada, LED vermelho piscando lento; continua aceitando um ABRIR válido |

## Medição: barreira de laser (KY-008 + KY-018) no ESP32-C3

- O laser fica de um lado do batente, apontado para o LDR do outro lado. A cada 100 ms, o C3 mede a tensão no LDR com o laser ligado e, 20 ms depois, com o laser desligado. **Contraste** = desligado − ligado. Usar o contraste, e não a tensão absoluta, torna a detecção independente da luz ambiente, e desligar o laser a cada leitura verifica que o LDR responde.
- Medido na bancada (04/nov/2026, 30 cm, 602 amostras): feixe livre com contraste de **326–495 mV**; feixe cortado com **−19 a 142 mV**. Limiar: **230 mV**. As 3 passagens de mão foram detectadas, sem falso alarme.
- Pinos no C3 SuperMini: laser (S) no GPIO0, LDR (S) no GPIO1 (ADC1, canal 1), LDR (+) no 3V3. Tudo em 3,3 V, sem divisor. LoRa: SCK 4, MISO 5, MOSI 6, CS 7, RST 10.
- **Limitação:** uma barreira só não distingue entrada de saída nem conta duas pessoas juntas.
