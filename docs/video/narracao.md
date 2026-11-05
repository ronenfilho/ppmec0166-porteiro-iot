# Cena 01 — Abertura

Olá. Este é o vídeo de reserva do projeto final de Princípios de ai ôu tí: o porteiro ai ôu tí da sala de aula. Eu sou Ronen Rodrigues Silva Filho, aluno do programa de pós-graduação em Sistemas Mecatrônicos, da ú ene bê.

# Cena 02 — Problema

O problema é simples. Uma sala de aula deve receber os alunos só no horário das suas turmas, e hoje quem chega entra. O sistema decide, na própria porta, quem entra e quando: pelo rosto, na câmera do celular, ou por uma tag érre éfe i dê. Feriados fecham a sala, salvo exceção criada pelo professor, e tudo fica registrado num painel.

# Cena 03 — Arquitetura

A arquitetura tem três nós de campo, que conversam por lora, a novecentos e quinze megahertz, com cifragem autenticada. O nó da barreira, um ESP trinta e dois cê três, mede o feixe de laser no batente. O nó da porta, um ESP trinta e dois Dev Kit, lê a tag e aciona a trava, o LED e o bâzer. O porteiro, um ESP trinta e dois ésse três, reconhece o rosto, decide o acesso e faz a ponte entre o lora e o ême quê tê tê. No servidor local ficam o broker, a central, o painel e o Grafana. O servidor registra, mas não decide.

# Cena 04 — Medição da barreira

A variável física medida é a luz no sensor de luz, o éle dê érre. A cada cem milissegundos, o cê três lê o sensor com o laser ligado e desligado, e usa a diferença, o contraste, que não depende da luz ambiente. Na bancada, com seiscentas e duas amostras, o feixe livre ficou entre trezentos e vinte e seis e quatrocentos e noventa e cinco milivolts, e o feixe cortado, abaixo de cento e quarenta e dois. O limiar é de duzentos e trinta milivolts.

# Cena 05 — Cenário A: passagem

Primeiro cenário: funcionamento normal. O rosto é reconhecido e a porta abre. Um segundo e quatro décimos depois, o feixe é cortado. Dois segundos depois, ele fica livre de novo, e a porta conta uma passagem. Ela tranca um segundo depois disso: quatro vírgula quatro segundos após abrir, em vez de esperar os cinco segundos da abertura.

# Cena 06 — Cenário A: reconhecimento facial

O reconhecimento facial roda no próprio ésse três, com o Mobile Face Net da biblioteca é ésse pê dê éle. Reconhecer um rosto leva cerca de duzentos e cinquenta e seis milissegundos com dez cadastros, e duzentos e oitenta e oito com mil e duzentos: a busca na galeria quase não pesa. Com a base da demonstração, de oitocentos e quarenta e seis cadastros, foram cerca de duzentos e setenta e três milissegundos.

# Cena 07 — Cenário B: API alterada

Segundo cenário: á pê í alterada. A coordenação marca hoje como feriado na á pê í simulada da central e aponta o ésse três para ela. O ésse três consulta a nova fonte e fecha a sala em quatro décimos de segundo. A porta recebe o modo pelo lora na hora, mas o painel só confirma pelo status da porta, que sai a cada trinta segundos: no teste, dezenove vírgula nove segundos. Daí em diante, o aluno é negado com o motivo feriado, salvo exceção do professor.

# Cena 08 — Cenário C: comando remoto

Terceiro cenário: comando remoto. No painel, a coordenação clica em abrir porta. A central publica o comando no broker, o ésse três o recebe por ême quê tê tê e manda o abrir pelo lora. A porta confere a origem, o contador e a recência, abre e confirma em cento e trinta e cinco milissegundos. Logo após um reinício do ésse três, o primeiro abrir é recusado por eco antigo e remontado, em duzentos e cinquenta e cinco milissegundos no total.

# Cena 09 — Cenário D: matriz de falhas

Quarto cenário: falhas. Provoquei nove falhas nas placas e no servidor reais e medi o comportamento. Com a a pê i de feriados fora, vale a lista guardada na memória. Com o broker parado, o ésse três continua decidindo pela política guardada na flash, e volta à central em catorze vírgula oito segundos. Sem o nó da porta, ela aparece desligada em oitenta e dois segundos.

# Cena 10 — Cenário D: modo seguro

O caso mais importante é o porteiro fora. Sem nenhum quadro do ésse três por cento e vinte segundos, a porta entra em modo seguro: tranca, reforça o servo e pisca o LED vermelho. Ao religar, o ésse três volta à rede em quatro vírgula nove segundos, e a porta sai do modo seguro em doze vírgula dois segundos.

# Cena 11 — Segurança e limitações

Na segurança, o lora usa cifragem á é ésse, com contador contra repetição, eco de recência e origem conferida por tipo de quadro. O ême quê tê tê usa tê éle ésse, com controle de acesso por tópico. As limitações: a trava é simulada por um servo, e o relé está sem carga. Uma barreira só não distingue entrada de saída. E a chave do lora fica legível na flash, porque a cifragem da flash é irreversível e não foi habilitada.

# Cena 12 — Encerramento

Esse foi o porteiro ai ôu tí da sala de aula. Obrigado.
