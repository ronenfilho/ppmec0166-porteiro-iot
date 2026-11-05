# Proposta: porteiro IoT da sala de aula

- **Disciplina:** PPMEC0166 - Tópicos Avançados em Sistemas Mecatrônicos 3 (Princípios de IoT), UnB
- **Professor:** Jones Yudi Mori Alves da Silva
- **Aluno:** Ronen Rodrigues Silva Filho
- **Entrega:** 10/dez/2026

Documentos relacionados: [arquitetura](arquitetura.md), [protocolos](protocolos.md), [materiais e pinagem](materiais.md), [especificação da sala de aula](sala-de-aula.md) e [segurança](seguranca.md).

## 1. Problema

Uma sala de aula deve receber os alunos só no horário das suas turmas. Hoje o controle é manual: alguém abre a sala, e quem chega entra. O sistema proposto decide, na porta, quem entra e quando:

- o aluno se identifica pelo rosto (câmera do celular) ou por uma tag RFID;
- a entrada só é liberada no horário de uma turma em que ele está matriculado, com tolerância;
- feriados bloqueiam a sala, salvo exceção criada pelo professor;
- tudo é registrado e fica visível num painel e num dashboard.

## 2. Usuários e contexto

| Perfil | O que faz |
|---|---|
| **Coordenação** (admin) | Cria professores, cadastra rostos e tags, vê todos os acessos, troca a fonte de feriados, abre a porta remotamente |
| **Professor** | Gerencia só as suas turmas: carrega a lista de alunos exportada do SIGAA (CSV), define os horários semanais e cria exceções (liberar num feriado ou fora do horário; bloquear uma aula cancelada) |
| **Aluno** | Entra pelo rosto ou pela tag, só no horário da sua turma |

Contexto de operação:

- Uma sala, uma porta. Fuso `America/Sao_Paulo` (UTC−3).
- O SIGAA não tem API pública; a carga de alunos é por CSV exportado pelo professor.
- O servidor é on-premise (máquina Linux 24/7 do autor). Os nós de campo falam LoRa entre si, e só o gateway usa Wi-Fi.
- Não há câmera dedicada: o celular faz o papel de câmera remota. A inferência e a decisão ficam no gateway.

## 3. Visão da solução

Quatro elementos (detalhe em [arquitetura.md](arquitetura.md)):

| Elemento | Hardware | Papel |
|---|---|---|
| **Nó da barreira** (nó remoto) | ESP32-C3 SuperMini + laser KY-008 + LDR KY-018 + shield LoRa T-Higrow | Mede o contraste de luz no batente e envia o estado do feixe (livre, cortado, falha) por LoRa, origem 3 |
| **Nó da porta** (borda) | ESP32 DevKit V1 + shield LoRa T-Higrow (SX1276, 915 MHz) + servo SG90 + relé KY-019 + LED RGB KY-016 + buzzer KY-012 + leitor RFID RC522 | Lê a tag, aciona a trava, sinaliza e decide localmente com base no feixe e no modo da sala, origem 2 |
| **Gateway (porteiro)** | ESP32-S3 N16R8 + shield LoRa T-Higrow | Reconhecimento facial e contagem de pessoas no próprio chip, decisão de acesso pela política, relógio SNTP, consulta HTTPS de feriados, ponte LoRa ↔ MQTT/TLS, origem 1 |
| **Servidor central** | Linux 24/7 (Docker) | Mosquitto (TLS 8883 + ACL), central FastAPI + SQLite, painel web, Grafana, API simulada de feriados |

## 4. Requisitos do enunciado e como o projeto atende

| Requisito | Como o projeto atende | Onde |
|---|---|---|
| Medir uma variável física | Tensão no LDR com o laser ligado e desligado, a cada 100 ms; contraste em mV. Bancada: livre 326–495 mV, cortado −19 a 142 mV, limiar 230 mV | [no-barreira](../firmware/no-barreira/README.md) |
| Comunicar por LoRa | SX1276 a 915 MHz, SF7, BW 125 kHz, CR 4/5; enlace AES-128-GCM com anti-repetição e recência, três origens | [protocolos.md](protocolos.md) |
| MQTT, banco e visualização | Mosquitto com TLS e ACL; SQLite na central; painel web e Grafana (acessos, motivos, barreira) | [servidor/README.md](../servidor/README.md) |
| ESP32 consumindo serviço web; contexto externo muda a lógica local | O S3 consulta em HTTPS a BrasilAPI de feriados. Data de feriado faz a regra local negar a turma (motivo `feriado`) e muda o modo da sala | [sala-de-aula.md](sala-de-aula.md), [protocolos.md](protocolos.md) |
| Cenário alterado da API | A coordenação troca a URL para a API simulada da central e marca um dia como feriado; o S3 consulta de novo e passa a negar | [arquitetura.md](arquitetura.md) |
| Decidir na borda | Nó da porta: indicação por modo, tranca 1 s após a passagem, modo seguro sem o gateway. Nó da barreira: estados com histerese. Gateway: regra de acesso por pessoa, sem depender do servidor | [arquitetura.md](arquitetura.md) |
| Atuar com segurança | Servo como trava (0° trancada, 90° aberta), porta aberta por 5 s, modo seguro trancado; ABRIR só com quadro autêntico, novo e recente | [no-porta](../firmware/no-porta/README.md) |
| Segurança com verificação de eficácia e limites | Modelo de ameaça, proteções LoRa e MQTT, testes na placa (eco antigo recusado, quadro de outro transmissor recusado) e riscos remanescentes | [seguranca.md](seguranca.md) |
| Comportamento em falha | Falha segura no gateway (sem relógio, sem política, sem feriados, sem rede) e no nó da porta (sem gateway, sem barreira) | [sala-de-aula.md](sala-de-aula.md), [s3-porteiro](../firmware/s3-porteiro/README.md) |
| Comando remoto | Botão no painel → `porteiro/porta/comando` → S3 → ABRIR por LoRa | [arquitetura.md](arquitetura.md) |
| Atuação simulada com limitação explícita | O servo SG90 simula a fechadura; o relé clica, mas está sem carga | seção 6 |

## 5. Componentes e justificativas

| Escolha | Justificativa |
|---|---|
| **LoRa entre os nós de campo** | Os nós da porta e da barreira não precisam de Wi-Fi nem de credenciais de rede. O enlace é ponto a ponto com o gateway e independe da rede da universidade. Quadros curtos (16 a 28 B) cabem no LoRa com folga. Medido a cerca de 1 m: ABRIR confirmado em cerca de 128 ms, RSSI −33 dBm, SNR 9,5 dB. |
| **Decisão de acesso no S3 (gateway), não no servidor** | A porta continua funcionando com o servidor ou o broker fora: a política e os feriados ficam guardados na flash do S3. O veredito também não é calculado no celular de quem quer entrar. Desde nov/2026 o RFID também é decidido no S3; o servidor só registra. |
| **Inferência no S3, não no celular** | A base biométrica não se espalha pelos aparelhos, e a imagem nunca sai do S3. O S3 N16R8 tem 8 MB de PSRAM, que comportam os modelos do ESP-DL. |
| **ESP-DL MobileFaceNet + detector MSR+MNP** | Modelos dedicados e quantizados em int8 para o S3. Medido: detectar rosto 41 ms, reconhecer cerca de 252 ms por rosto, consulta típica ≈ 0,49 s no S3 e 1,0 s ponta a ponta no iPhone ([marco 2](resultados/marco2.md), [marco 3](resultados/marco3.md)). |
| **Galeria TurboQuant 4 bits** | Substitui os 2.048 B por cadastro da base do ESP-DL por 256 B de código, mais norma e nome: cerca de 7× mais cadastros na PSRAM, com DIR@FPIR1% de 0,889 contra 0,892 do float32 no LFW ([galeria_tq.hpp](../firmware/s3-porteiro/main/galeria_tq.hpp)). |
| **Limiar de similaridade 0,50** | Mantém FPIR ≤ 1% até 1.200 cadastros no LFW; 0,40 chega a 7% de falso aceite com N=1.200 ([marco 6](resultados/marco6-avaliacao.md)). |
| **Barreira de laser no batente (KY-008 + KY-018)** | Funciona em 3,3 V, direto no C3, sem divisor, com módulos do kit disponível. A medida é o contraste entre laser desligado e ligado, o que a torna independente da luz ambiente; desligar o laser a cada leitura também confirma que o LDR responde. |
| **Barreira num 3º nó (ESP32-C3)** | O batente fica longe do nó da porta. O C3 tem o ADC e o SPI para o rádio, e o mesmo enlace LoRa das outras placas. |
| **RFID RC522 no nó da porta** | Alternativa ao rosto, com o leitor na própria porta. Lê UIDs de 4, 7 e 10 bytes. |
| **Servo SG90 como trava** | Atuador mecânico visível na demonstração, alimentado pelos 5 V da USB. Recebe pulso só por 0,6 s a cada movimento. |
| **BrasilAPI de feriados** | API pública, em HTTPS e JSON, sem chave. Formato simples (`[{date, name, type}]`) que a API simulada da central reproduz. |
| **SNTP** | A regra depende de hora e dia da semana. Sem relógio válido, o S3 entra em falha segura. |
| **MQTT com TLS e ACL** | Cada cliente só publica e assina os seus tópicos; nada sem TLS sai da máquina do servidor. Retidos levam a política, os cadastros e a URL de feriados ao S3 ao reconectar. |
| **FastAPI + SQLite + Grafana** | Um processo e um arquivo de banco; o Grafana lê o mesmo SQLite, sem segundo banco. |
| **Servidor on-premise** | Os dados biométricos (embeddings, fotos cifradas) não vão para nuvem de terceiros. |

## 6. Limitações declaradas

| Limitação | Efeito | Observação |
|---|---|---|
| **Atuação simulada** | O servo SG90 representa a fechadura; o relé KY-019 clica, mas não tem carga ligada | Permitido pelo enunciado, desde que explícito |
| **Barreira única** | Não distingue entrada de saída nem conta duas pessoas juntas | Exigiria duas barreiras em sequência |
| **Contagem de pessoas** | Conta pessoas próximas da câmera; perde pessoas pequenas (recall 0% abaixo de 50 px) e colapsa em multidão vista de cima (recall 4,2% na base Mall) | [marco 6](resultados/marco6-avaliacao.md) |
| **Reconhecimento** | Oclusão (máscara, olhos) e desfoque forte derrubam a detecção e o reconhecimento; falha segura (nenhum falso aceite nas 15 degradações testadas) | [marco 6 §7.3](resultados/marco6-avaliacao.md) |
| **Chave LoRa e senha MQTT legíveis na flash** | Quem tem a placa extrai as credenciais | *Flash encryption* não habilitado porque queima eFuses de forma irreversível ([seguranca.md](seguranca.md)) |
| **Chave LoRa única** | A mesma chave nas três placas, sem rotação | Mitigado pela checagem de origem por tipo de quadro |
| **UID MIFARE clonável** | O RC522 lê só o UID | Cartões com autenticação criptográfica resolveriam |
| **API simulada em HTTP** | Na LAN, a resposta pode ser forjada | Dado público e só de leitura; é o próprio cenário alterado |
| **Sem feriados** (API fora e sem cache) | O dia é tratado como normal | Escolha consciente: o horário continua valendo; o evento leva `feriados_ok=false` |
| **ABRIR remoto não passa pela regra** | O botão da coordenação abre a porta a qualquer hora | É um comando administrativo, restrito ao perfil admin no painel e à ACL do broker |
| **Sem câmera dedicada** | Depende do celular e de HTTPS com certificado autoassinado para o vídeo ao vivo | |
| **Alcance LoRa** | Testado só com as placas a cerca de 1 m | Alcance na sala real: a medir |
