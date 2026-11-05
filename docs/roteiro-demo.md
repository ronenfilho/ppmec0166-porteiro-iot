# Roteiro da apresentação e da demonstração (15 min)

Apresentação do projeto final de PPMEC0166, entrega em 10/dez/2026. Os quatro cenários pedidos no enunciado (normal, API alterada, comando remoto e falha) são feitos ao vivo, com um vídeo de reserva gravado antes.

## Tempo

| Min | Parte | Conteúdo | Material |
|---|---|---|---|
| 0–2 | Problema | Entrada de alunos na sala só no horário da turma; professor carrega a lista do SIGAA; feriado fecha a sala, com exceção do professor | [proposta.md](proposta.md) |
| 2–5 | Arquitetura | 3 nós LoRa (barreira C3, porta DevKit, porteiro S3) + servidor on-premise (Mosquitto TLS, central, Grafana). Quem decide o quê | [arquitetura.md](arquitetura.md) |
| 5–11 | Demonstração | Cenários A a D abaixo | placas, celular, painel |
| 11–13 | Segurança e falhas | Enlace AES-GCM com anti-repetição, recência e origem por tipo; MQTT com TLS e ACL. Matriz de falhas com os tempos medidos | [seguranca.md](seguranca.md), [falhas.md](falhas.md) |
| 13–15 | Limitações e perguntas | Atuação simulada (servo como trava, relé sem carga), barreira única, chave LoRa sem flash encryption | [proposta.md](proposta.md) |

## Preparação (no dia, 30 min antes)

1. **Montagem:** S3, DevKit da porta e C3 da barreira ligados. Laser alinhado no LDR, a 20–30 cm. O fio do VIN até a linha + da protoboard **preso com fita** (alimenta o servo e o relé).
2. **Rede:** o S3 na rede do local. Sem o Wi-Fi do local, usar o AP próprio `porteiro-iot` para a página de captura (a parte de servidor fica no vídeo).
3. **Painel aberto** no notebook: portal da central (aba Dispositivos) e Grafana, com login da coordenação.
4. **Turma de demonstração:** uma turma com horário que inclua o momento da apresentação e você como aluno (vínculo pela tela da turma, "Adicionar pessoa"). Conferir no cartão do Porteiro: modo da sala **1 (aula)**.
5. **Celular:** página do porteiro aberta (`https://porteiro.local` ou `https://192.168.4.1`), aba Porteiro, certificado aceito.
6. **Reserva:** vídeo dos quatro cenários no notebook, fora da rede.

## Cenários

### A. Normal (2 min)

1. Aproximar o rosto na aba Porteiro do celular. **Esperado:** faixa verde "Acesso liberado — nome", porta abre (LED verde, bip, servo a 90°).
2. Passar a mão pelo feixe com a porta aberta. **Esperado:** a porta tranca 1 s depois da passagem, antes dos 5 s.
3. Encostar a tag RFID. **Esperado:** decisão no S3 pela política, porta abre.
4. Mostrar no painel: o acesso com motivo `horario` e a turma, a passagem contada na aba Porta, o corte do feixe no Grafana.

Números para citar: reconhecimento cerca de 273 ms no S3 (846 cadastros); ABRIR por LoRa confirmado em 135 ms; passagem trancou a porta 4,4 s após abrir, contra 5 s sem passagem.

### B. API alterada (2 min)

1. No portal (Feriados e exceções), marcar **hoje** como feriado na API simulada e trocar a fonte para "API simulada da central".
2. **Esperado:** o S3 consulta a URL nova e fecha a sala (modo 0) em menos de 1 s; a porta recebe o modo pelo LoRa. Medido: S3 em 0,4 s; o painel mostra a porta no modo 0 em até 30 s (vem no STATUS dela).
3. Tentar entrar pelo rosto. **Esperado:** "negado — feriado"; cortar o feixe dá LED vermelho e um bip ("sala fechada").
4. Como professor, criar uma **exceção de liberar** para agora: a entrada volta a ser liberada (motivo `excecao`).
5. Voltar a fonte para a BrasilAPI e apagar o feriado de teste.

### C. Comando remoto (1 min)

1. No portal, aba Dispositivos → Porta → **Abrir porta**.
2. **Esperado:** a central publica o comando; o S3 manda o ABRIR por LoRa; a porta abre e confirma (ACK). O cartão da Porta mostra a abertura.

### D. Falha (1 min)

Escolher um, conforme o tempo:
- **Porteiro fora:** desligar o cabo do S3. A porta entra em **modo seguro** aos 120 s (LED vermelho piscando, porta trancada) — longo para ao vivo, então mostrar no vídeo e citar o número medido. Religar: a porta sai do modo seguro em cerca de 12 s.
- **Barreira fora (ao vivo):** tapar o laser por mais de 10 s. O painel mostra "Falha: laser desalinhado ou obstruído", e a porta deixa de contar passagens. Destapar: volta a "Feixe livre".
- **Broker fora:** mostrar que a tag continua abrindo a porta, decidida no S3 pela política da flash, com o S3 aparecendo offline na central.

## Vídeo de reserva

Gravar os quatro cenários na ordem acima, com o painel e as placas no mesmo quadro (celular na mão para o rosto, notebook atrás). Incluir o modo seguro completo (2 min acelerados). Duração alvo: 5 min. Guardar no notebook e no Drive da disciplina.
