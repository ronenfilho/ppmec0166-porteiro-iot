# Product

<!-- impeccable:product-schema 1 -->

## Platform

web

## Users

Um único administrador, o autor do projeto: técnico, que monta, opera e demonstra o sistema. Usa o painel para cadastrar pessoas, associar tags RFID, excluir cadastros, acompanhar os acessos e verificar se os dispositivos estão no ar. A demonstração para o professor da disciplina (PPMEC0166, Princípios de IoT, UnB) também acontece por este painel. Detalhes técnicos (ids, RSSI, versões, latências) são bem-vindos.

## Product Purpose

Porteiro IoT: controle de acesso por reconhecimento facial e por tag RFID. Um ESP32-S3 reconhece o rosto na própria placa e comanda, por rádio LoRa autenticado, o nó da porta (ESP32 DevKit com servo, relé, LED RGB, buzzer e leitor RC522). O servidor central (FastAPI, SQLite, Mosquitto e Grafana, no servidor Linux do autor) é a fonte da verdade dos cadastros e do histórico. O painel da central é onde o administrador faz tudo isso funcionar. Sucesso: cadastrar alguém em segundos, com a foto tirada na hora; saber num relance quem entrou, o que foi negado e se a porta e o porteiro estão no ar.

## Positioning

A decisão acontece na borda: o S3 reconhece sem nuvem e abre a porta mesmo com o servidor fora, e a central guarda só o que o administrador consentiu cadastrar. O painel mostra essa cadeia real (porteiro → rádio → porta), não um controle de acesso genérico.

## Operating Context

- Acesso pela tailnet do autor: `https://decode-optiplex-7010.tail9ca988.ts.net:8443`, com login HTTP Basic.
- Usado no computador e no celular. A câmera do navegador funciona porque a página é servida em HTTPS.
- A análise histórica fica no Grafana (`:8444`). O painel liga para ele em vez de duplicá-lo.

## Capabilities and Constraints

- API existente (`servidor/central/app.py`): `GET /api/saude`, `GET/POST /api/pessoas`, `GET /api/pessoas/{id}/foto`, `DELETE /api/pessoas/{id}`, `POST /api/pessoas/{id}/tags`, `DELETE /api/tags/{uid}`, `GET /api/eventos`, `GET /api/nos`.
- O cadastro exige uma foto com exatamente um rosto e o **consentimento explícito** da pessoa (LGPD, dado biométrico). Com rosto parecido com alguém já cadastrado (cosseno ≥ 0,50), a API devolve 409, e o cadastro só segue com `forcar=true`.
- A foto fica cifrada no servidor; os dispositivos recebem só o vetor. Excluir apaga foto, vetor e tags e retira a pessoa dos dispositivos. Os eventos ficam, anonimizados.
- Os eventos têm método (`face` ou `rfid`), resultado (`liberado` ou `negado`), similaridade, latência, nó e, para cadastros que só existem no S3, `nome_local`.
- Nós conhecidos: `porteiro-s3` (tipo `s3`) e `porta` (tipo `porta-lora`, com o estado da porta e do enlace LoRa no campo `status`).
- Página única, estática, servida pelo próprio FastAPI, sem etapa de build. Pode carregar bibliotecas de CDN; não há bundler.

## Brand Commitments

- Idioma: português do Brasil.
- O termo de consentimento do cadastro é obrigatório e precisa estar visível antes de salvar.
- Linguagem visual: o padrão de mercado para painéis administrativos, executado com seriedade, tendo Linear e Vercel como régua de acabamento (escolha do autor em 31/out/2026). Nada de ironia nem de excentricidade escondida.

## Evidence on Hand

- Cadastros e eventos reais no banco da central. Hoje há uma pessoa cadastrada no servidor e centenas de cadastros de teste (LFW) que só existem no S3.
- Não há logotipo, marca ou identidade visual definidos.

## Product Principles

1. A tarefa vem primeiro: cadastrar, conferir acessos e checar dispositivos sem caçar nada.
2. Estado verdadeiro e visível: online, offline, liberado, negado e "só no porteiro" nunca podem ficar ambíguos.
3. Privacidade explícita: consentimento antes de salvar, exclusão clara e sem surpresas.
4. Técnico sem ser hostil: os detalhes ficam à mão para quem opera, sem poluir a leitura principal.
