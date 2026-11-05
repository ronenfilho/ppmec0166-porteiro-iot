// Uma componente por trecho da narração (ids de docs/video/narracao.md).
// Os números na tela vêm dos documentos do repositório (fonte indicada em cada cena).
import React from 'react';
import {AbsoluteFill, Img, interpolate, staticFile, useCurrentFrame, useVideoConfig, Easing} from 'remotion';
import {Cena, COR, FONTE, MONO, Moldura, No, Pacote, Enlace, Medida, Cadeado, criarMarca, surgir, entre} from './comum';
import dados from './dados.json';

type P = {cena: Cena};

const useMarca = (cena: Cena) => {
  const {fps} = useVideoConfig();
  return criarMarca(cena, fps);
};

const fmt = (v: number, casas = 1) => v.toFixed(casas).replace('.', ',');

// ---------------------------------------------------------------- 01 Abertura
const Abertura: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const t = surgir(f, 4, 20);
  const nome = surgir(f, m('Eu sou'), 16);
  const ondas = [0, 1, 2].map((k) => ((f + k * 20) % 60) / 60);
  return (
    <Moldura cena={cena}>
      <AbsoluteFill style={{alignItems: 'center', justifyContent: 'center'}}>
        <svg width={600} height={160} style={{marginBottom: 30, opacity: t}}>
          {[100, 300, 500].map((x, i) => (
            <g key={x}>
              {ondas.map((o, k) => (
                <circle key={k} cx={x} cy={80} r={12 + o * 60} fill="none" stroke={COR.lora} strokeWidth={3} opacity={(1 - o) * 0.6} />
              ))}
              <circle cx={x} cy={80} r={16} fill={[COR.laser, COR.ok, COR.https][i]} />
            </g>
          ))}
        </svg>
        <div style={{fontSize: 34, letterSpacing: 4, color: COR.lora, fontWeight: 600, opacity: t}}>
          PPMEC0166 · PRINCÍPIOS DE IoT · UnB
        </div>
        <div
          style={{fontSize: 110, fontWeight: 800, marginTop: 18, opacity: t, transform: `translateY(${(1 - t) * 30}px)`}}
        >
          Porteiro IoT da sala de aula
        </div>
        <div style={{fontSize: 40, color: COR.suave, marginTop: 16, opacity: t}}>
          Vídeo de reserva da demonstração · projeto final
        </div>
        <div style={{marginTop: 70, opacity: nome, textAlign: 'center'}}>
          <div style={{fontSize: 46, fontWeight: 600}}>Ronen Rodrigues Silva Filho</div>
          <div style={{fontSize: 32, color: COR.suave, marginTop: 10}}>
            PPMEC · Programa de Pós-Graduação em Sistemas Mecatrônicos · Prof. Jones Yudi Mori Alves da Silva
          </div>
        </div>
      </AbsoluteFill>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 02 Problema
const Problema: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const cartoes = [
    {k: 'horário das suas turmas', t: 'Só no horário da turma', s: 'aluno matriculado, com tolerância de 15 min', c: COR.https},
    {k: 'pelo rosto', t: 'Rosto ou tag RFID', s: 'câmera do celular ou leitor RC522 na porta', c: COR.ok},
    {k: 'Feriados', t: 'Feriado fecha a sala', s: 'salvo exceção criada pelo professor', c: COR.erro},
    {k: 'registrado', t: 'Tudo registrado', s: 'painel web e Grafana', c: COR.mqtt},
  ];
  return (
    <Moldura cena={cena}>
      <div style={{position: 'absolute', left: 96, right: 96, top: 300, display: 'flex', gap: 36}}>
        {cartoes.map((c, i) => {
          const v = surgir(f, m(c.k), 14);
          return (
            <div
              key={c.t}
              style={{
                flex: 1,
                height: 420,
                background: COR.painel,
                borderRadius: 22,
                borderTop: `8px solid ${c.c}`,
                padding: 36,
                boxSizing: 'border-box',
                opacity: v,
                transform: `translateY(${(1 - v) * 40}px)`,
              }}
            >
              <div style={{fontSize: 90, fontWeight: 800, color: c.c, lineHeight: 1}}>{i + 1}</div>
              <div style={{fontSize: 46, fontWeight: 700, marginTop: 30, lineHeight: 1.15}}>{c.t}</div>
              <div style={{fontSize: 30, color: COR.suave, marginTop: 18, lineHeight: 1.3}}>{c.s}</div>
            </div>
          );
        })}
      </div>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 03 Arquitetura
const Arquitetura: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const vB = surgir(f, m('O nó da barreira'));
  const vP = surgir(f, m('O nó da porta'));
  const vS = surgir(f, m('O porteiro'));
  const vM = entre(f, m('ême quê tê tê', -0.6), m('ême quê tê tê', 0.6));
  const vSrv = surgir(f, m('No servidor local'));
  const vDec = surgir(f, m('não decide'));
  const vLora = entre(f, m('conversam por lora'), m('conversam por lora', 1));
  // posições
  const B = {x: 110, y: 270, w: 440, h: 170};
  const PO = {x: 110, y: 650, w: 440, h: 200};
  const S = {x: 750, y: 470, w: 440, h: 220};
  const SV = {x: 1450, y: 260, w: 400, h: 600};
  const cB = {x: B.x + B.w / 2, y: B.y + B.h};
  const cP = {x: PO.x + PO.w / 2, y: PO.y};
  const sE = {x: S.x, y: S.y + S.h / 2};
  const sD = {x: S.x + S.w, y: S.y + S.h / 2};
  const ciclo = (inicio: number, periodo: number, desloc: number) => {
    if (f < inicio) return -1;
    return inicio + Math.floor((f - inicio - desloc) / periodo) * periodo + desloc;
  };
  const per = 75;
  const t0 = Math.max(m('O porteiro'), 1);
  const pkt = (desloc: number) => ciclo(t0, per, desloc);
  return (
    <Moldura cena={cena}>
      {/* enlaces */}
      <Enlace x1={cB.x} y1={cB.y} x2={cP.x} y2={cP.y} cor={COR.lora} p={vP * vLora} tracejado rotulo="LoRa" rotuloDx={-50} rotuloDy={0} />
      <Enlace x1={B.x + B.w} y1={B.y + B.h / 2} x2={sE.x} y2={sE.y - 40} cor={COR.lora} p={vS} tracejado />
      <Enlace x1={PO.x + PO.w} y1={PO.y + PO.h / 2} x2={sE.x} y2={sE.y + 40} cor={COR.lora} p={vS} tracejado />
      <Enlace x1={sD.x} y1={sD.y} x2={SV.x} y2={sD.y} cor={COR.mqtt} p={vM} rotulo="MQTT/TLS 8883" rotuloDy={-22} />
      <div
        style={{
          position: 'absolute',
          left: 110,
          top: 216,
          fontSize: 28,
          color: COR.lora,
          fontWeight: 600,
          opacity: vLora,
          display: 'flex',
          alignItems: 'center',
          gap: 10,
        }}
      >
        <Cadeado cor={COR.lora} /> LoRa 915 MHz · AES-128-GCM
      </div>
      {/* nós */}
      <No {...B} titulo="Nó da barreira" sub={'ESP32-C3\nlaser KY-008 + LDR KY-018'} cor={COR.laser} visivel={vB} />
      <No {...PO} titulo="Nó da porta" sub={'ESP32 DevKit · RC522 · servo (trava)\nrelé · LED RGB · buzzer'} cor={COR.ok} visivel={vP} />
      <No {...S} titulo="Porteiro (gateway)" sub={'ESP32-S3 N16R8 · rosto (ESP-DL)\nregra de acesso · ponte LoRa ↔ MQTT'} cor={COR.https} visivel={vS} />
      <div
        style={{
          position: 'absolute',
          left: S.x + 40,
          top: 250,
          width: S.w - 80,
          height: 110,
          borderRadius: 16,
          border: `2px dashed ${COR.suave}`,
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'center',
          fontSize: 28,
          color: COR.suave,
          opacity: vS,
          textAlign: 'center',
        }}
      >
        Celular: foto ou vídeo
        <br />
        (JPEG até 640 px, HTTPS)
      </div>
      <Enlace x1={S.x + S.w / 2} y1={360} x2={S.x + S.w / 2} y2={S.y} cor={COR.https} p={vS} />
      <div
        style={{
          position: 'absolute',
          left: SV.x,
          top: SV.y,
          width: SV.w,
          height: SV.h,
          borderRadius: 20,
          border: `3px solid ${COR.mqtt}`,
          background: COR.painel,
          opacity: vSrv,
          padding: 26,
          boxSizing: 'border-box',
        }}
      >
        <div style={{fontSize: 34, fontWeight: 700}}>Servidor on-premise</div>
        <div style={{fontSize: 24, color: COR.suave, marginBottom: 14}}>Linux 24/7 · Docker</div>
        {['Mosquitto (TLS 8883 + ACL)', 'Central FastAPI + SQLite', 'Painel web', 'Grafana', 'API simulada de feriados'].map((s, i) => {
          const v = surgir(f, m('No servidor local') + i * 6);
          return (
            <div
              key={s}
              style={{
                fontSize: 26,
                whiteSpace: 'nowrap',
                padding: '14px 16px',
                marginTop: 12,
                borderRadius: 12,
                background: '#1D2838',
                opacity: v,
              }}
            >
              {s}
            </div>
          );
        })}
      </div>
      {/* quadros viajando */}
      {vS > 0.9 ? (
        <>
          <Pacote x1={B.x + B.w} y1={B.y + B.h / 2} x2={sE.x} y2={sE.y - 40} inicio={pkt(0)} fim={pkt(0) + 24} cor={COR.lora} rotulo="BARREIRA" />
          <Pacote x1={cB.x} y1={cB.y} x2={cP.x} y2={cP.y} inicio={pkt(0)} fim={pkt(0) + 24} cor={COR.lora} />
          <Pacote x1={sE.x} y1={sE.y + 40} x2={PO.x + PO.w} y2={PO.y + PO.h / 2} inicio={pkt(30)} fim={pkt(30) + 22} cor={COR.lora} rotulo="ABRIR" />
          <Pacote x1={PO.x + PO.w} y1={PO.y + PO.h / 2} x2={sE.x} y2={sE.y + 40} inicio={pkt(62)} fim={pkt(62) + 18} cor={COR.ok} rotulo="ACK" />
        </>
      ) : null}
      {vM > 0.9 ? (
        <Pacote x1={sD.x} y1={sD.y} x2={SV.x} y2={sD.y} inicio={pkt(40)} fim={pkt(40) + 22} cor={COR.mqtt} rotulo="evento" />
      ) : null}
      <div
        style={{
          position: 'absolute',
          left: S.x - 10,
          top: S.y + S.h + 30,
          width: S.w + 20,
          textAlign: 'center',
          fontSize: 32,
          fontWeight: 700,
          color: COR.https,
          opacity: vDec,
        }}
      >
        Quem decide o acesso é o S3
        <div style={{fontSize: 26, color: COR.suave, fontWeight: 500}}>o servidor registra, administra e mostra</div>
      </div>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 04 Barreira (medição)
const Barreira: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const {fps} = useVideoConfig();
  const m = useMarca(cena);
  // dois cortes ilustrativos do feixe pela mão
  const cortes = [
    [m('usa a diferença'), m('usa a diferença') + 50],
    [m('o feixe cortado'), m('o feixe cortado') + 55],
  ];
  const cortado = cortes.some(([a, b]) => f >= a + 6 && f <= b - 6);
  const vLivre = surgir(f, m('trezentos e vinte e seis'));
  const vCort = surgir(f, m('cento e quarenta e dois'));
  const vLim = surgir(f, m('O limiar'));
  const vFoto = surgir(f, 6, 16);
  // posição da mão (y) em cada corte
  let maoY = -300;
  for (const [a, b] of cortes) {
    if (f >= a && f <= b) maoY = interpolate(f, [a, a + 12, b - 12, b], [-300, 0, 0, 300]);
  }
  const yFeixe = 560;
  const xLaser = 330;
  const xLdr = 900;
  // gráfico do contraste: traço esquemático entre os centros das faixas medidas
  const G = {x: 1080, y: 300, w: 740, h: 520};
  const mv2y = (mv: number) => G.y + G.h - ((mv + 60) / 620) * G.h;
  const janela = 6 * fps; // últimos 6 s
  const pontos: string[] = [];
  for (let k = Math.max(0, f - janela); k <= f; k += 2) {
    const c = cortes.some(([a, b]) => k >= a + 6 && k <= b - 6);
    const base = c ? 62 : 410; // centros das faixas medidas (−19 a 142 e 326 a 495 mV)
    const ruido = Math.sin(k * 0.9) * 9 + Math.sin(k * 0.37) * 7;
    const x = G.x + ((k - (f - janela)) / janela) * G.w;
    pontos.push(`${x.toFixed(1)},${mv2y(base + ruido).toFixed(1)}`);
  }
  return (
    <Moldura cena={cena}>
      {/* foto real do módulo laser */}
      <div style={{position: 'absolute', left: 96, top: 640, opacity: vFoto}}>
        <Img src={staticFile('foto_laser_ky008.jpg')} style={{width: 170, borderRadius: 12, border: `2px solid ${COR.borda}`}} />
        <div style={{fontSize: 22, color: COR.suave, marginTop: 6}}>KY-008 do kit (foto)</div>
      </div>
      {/* batente */}
      <div style={{position: 'absolute', left: xLaser - 120, top: yFeixe - 50, width: 120, height: 100, borderRadius: 12, background: '#2B3646', border: `3px solid ${COR.laser}`, display: 'flex', alignItems: 'center', justifyContent: 'center', fontSize: 26, fontWeight: 700}}>
        laser
      </div>
      <div style={{position: 'absolute', left: xLdr, top: yFeixe - 50, width: 120, height: 100, borderRadius: 12, background: '#2B3646', border: `3px solid ${cortado ? COR.suave : COR.lora}`, display: 'flex', alignItems: 'center', justifyContent: 'center', fontSize: 26, fontWeight: 700}}>
        LDR
      </div>
      <svg style={{position: 'absolute', left: 0, top: 0}} width={1920} height={1080}>
        <line x1={xLaser} y1={yFeixe} x2={cortado ? 600 : xLdr} y2={yFeixe} stroke={COR.laser} strokeWidth={7} />
        <line x1={xLaser} y1={yFeixe} x2={cortado ? 600 : xLdr} y2={yFeixe} stroke={COR.laser} strokeWidth={22} opacity={0.25} />
      </svg>
      {/* mão */}
      <div style={{position: 'absolute', left: 560, top: yFeixe - 90 + maoY, width: 90, height: 180, borderRadius: 45, background: '#D9B79A', opacity: maoY > -290 && maoY < 290 ? 1 : 0}} />
      <div style={{position: 'absolute', left: 330, top: 380, width: 690, textAlign: 'center', fontSize: 30, color: COR.suave}}>
        ESP32-C3 · leitura a cada 100 ms
      </div>
      <div style={{position: 'absolute', left: 330, top: 690, width: 690, textAlign: 'center'}}>
        <span style={{fontSize: 56, fontWeight: 800, color: cortado ? COR.erro : COR.ok, fontFamily: MONO}}>
          {cortado ? 'CORTADO' : 'LIVRE'}
        </span>
      </div>
      {/* gráfico */}
      <svg style={{position: 'absolute', left: 0, top: 0}} width={1920} height={1080}>
        <rect x={G.x} y={G.y} width={G.w} height={G.h} fill={COR.painel} rx={14} />
        <rect x={G.x} y={mv2y(495)} width={G.w} height={mv2y(326) - mv2y(495)} fill={COR.ok} opacity={0.18 * vLivre} />
        <rect x={G.x} y={mv2y(142)} width={G.w} height={mv2y(-19) - mv2y(142)} fill={COR.erro} opacity={0.18 * vCort} />
        <line x1={G.x} x2={G.x + G.w} y1={mv2y(230)} y2={mv2y(230)} stroke={COR.lora} strokeWidth={3} strokeDasharray="12 10" opacity={vLim} />
        <polyline points={pontos.join(' ')} fill="none" stroke={COR.texto} strokeWidth={4} />
        {[0, 200, 400].map((v) => (
          <text key={v} x={G.x - 14} y={mv2y(v) + 8} fill={COR.suave} fontSize={22} textAnchor="end" fontFamily={FONTE}>
            {v}
          </text>
        ))}
        <text x={G.x} y={G.y - 16} fill={COR.texto} fontSize={28} fontWeight={600} fontFamily={FONTE}>
          Contraste (mV) = laser desligado − ligado
        </text>
        <text x={G.x + G.w - 12} y={mv2y(495) - 10} fill={COR.ok} fontSize={24} textAnchor="end" opacity={vLivre} fontFamily={FONTE}>
          livre medido: 326–495 mV
        </text>
        <text x={G.x + G.w - 12} y={mv2y(142) - 10} fill={COR.erro} fontSize={24} textAnchor="end" opacity={vCort} fontFamily={FONTE}>
          cortado medido: −19 a 142 mV
        </text>
        <text x={G.x + 12} y={mv2y(230) - 10} fill={COR.lora} fontSize={24} opacity={vLim} fontFamily={FONTE}>
          limiar 230 mV (2 leituras seguidas)
        </text>
        <text x={G.x} y={G.y + G.h + 34} fill={COR.suave} fontSize={22} fontFamily={FONTE}>
          faixas: bancada, 04/nov/2026, 30 cm, 602 amostras · traço esquemático
        </text>
      </svg>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 05 Passagem
const Passagem: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  // tempos do log da bancada (s): abre 8,3 · feixe cortado 9,7 · livre/passagem 11,7 · tranca 12,7
  const marcos = [
    {t: 8.3, q: m('a porta abre'), r: 'porta abre', c: COR.ok},
    {t: 9.7, q: m('o feixe é cortado'), r: 'feixe cortado', c: COR.erro},
    {t: 11.7, q: m('livre de novo'), r: 'feixe livre: passagem', c: COR.lora},
    {t: 12.7, q: m('Ela tranca'), r: 'tranca (1 s depois)', c: COR.https},
  ];
  const tLog = interpolate(f, marcos.map((x) => x.q), marcos.map((x) => x.t), {
    extrapolateLeft: 'clamp',
    extrapolateRight: 'clamp',
  });
  const aberta = tLog >= 8.3 && tLog < 12.7;
  const feixeCortado = tLog >= 9.7 && tLog < 11.7;
  const angulo = interpolate(tLog, [8.2, 8.5, 12.6, 12.9], [0, 90, 90, 0], {extrapolateLeft: 'clamp', extrapolateRight: 'clamp'});
  const T = {x: 160, x2: 1760, y: 790};
  const t2x = (t: number) => T.x + ((t - 7.5) / (14 - 7.5)) * (T.x2 - T.x);
  const vComp = surgir(f, m('quatro vírgula quatro'));
  return (
    <Moldura cena={cena}>
      {/* porta vista de cima: servo como trava */}
      <div style={{position: 'absolute', left: 200, top: 250, width: 640, height: 400, borderRadius: 20, background: COR.painel}} />
      <svg style={{position: 'absolute', left: 0, top: 0}} width={1920} height={1080}>
        <rect x={250} y={420} width={30} height={160} fill="#3A475A" />
        <rect x={760} y={420} width={30} height={160} fill="#3A475A" />
        <line x1={280} y1={440} x2={760} y2={440} stroke={COR.laser} strokeWidth={5} opacity={feixeCortado ? 0.15 : 0.9} />
        <text x={520} y={425} fill={COR.laser} fontSize={22} textAnchor="middle" fontFamily={FONTE}>feixe laser</text>
        <g transform={`translate(285, 580) rotate(${-angulo})`}>
          <rect x={0} y={-12} width={300} height={24} rx={8} fill={aberta ? COR.ok : COR.https} />
        </g>
        <circle cx={600} cy={330} r={30} fill={aberta ? COR.ok : '#27303D'} stroke={COR.borda} strokeWidth={3} />
        <text x={650} y={340} fill={COR.texto} fontSize={26} fontFamily={FONTE}>LED</text>
        <text x={520} y={625} fill={COR.texto} fontSize={30} fontWeight={700} fontFamily={FONTE} textAnchor="middle">
          {`Servo ${Math.round(angulo)}° · ${aberta ? 'ABERTA' : 'TRANCADA'}`}
        </text>
        {feixeCortado ? <rect x={480} y={420} width={60} height={100} rx={30} fill="#D9B79A" /> : null}
      </svg>
      {/* relógio do log */}
      <div style={{position: 'absolute', left: 980, top: 270, width: 780}}>
        <div style={{fontSize: 30, color: COR.suave}}>tempo do log da bancada</div>
        <div style={{fontSize: 120, fontWeight: 800, fontVariantNumeric: 'tabular-nums'}}>{fmt(tLog)} s</div>
        <div style={{display: 'flex', gap: 30, marginTop: 20}}>
          <Medida valor="4,4 s" rotulo="aberta, com passagem" cor={COR.ok} visivel={vComp} />
          <Medida valor="5 s" rotulo="aberta, sem passagem" cor={COR.suave} visivel={vComp} />
        </div>
      </div>
      {/* linha do tempo */}
      <svg style={{position: 'absolute', left: 0, top: 0}} width={1920} height={1080}>
        <line x1={T.x} y1={T.y} x2={T.x2} y2={T.y} stroke={COR.borda} strokeWidth={6} />
        <line x1={t2x(8.3)} y1={T.y} x2={t2x(Math.max(8.3, tLog))} y2={T.y} stroke={COR.lora} strokeWidth={10} />
        <line x1={t2x(13.3)} y1={T.y - 30} x2={t2x(13.3)} y2={T.y + 30} stroke={COR.suave} strokeWidth={3} strokeDasharray="6 6" opacity={vComp} />
        <text x={t2x(13.3)} y={T.y - 44} fill={COR.suave} fontSize={22} textAnchor="middle" opacity={vComp} fontFamily={FONTE}>
          sem passagem: 13,3 s
        </text>
        {marcos.map((x, i) => {
          const v = surgir(f, x.q, 10);
          const acima = i % 2 === 0;
          return (
            <g key={x.t} opacity={v}>
              <circle cx={t2x(x.t)} cy={T.y} r={14} fill={x.c} />
              <text x={t2x(x.t)} y={acima ? T.y - 34 : T.y + 50} fill={COR.texto} fontSize={30} fontWeight={700} textAnchor="middle" fontFamily={FONTE}>
                {fmt(x.t)} s
              </text>
              <text x={t2x(x.t)} y={acima ? T.y - 70 : T.y + 84} fill={x.c} fontSize={24} textAnchor="middle" fontFamily={FONTE}>
                {x.r}
              </text>
            </g>
          );
        })}
      </svg>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 06 Reconhecimento
const Reconhecimento: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const serie = dados.reconhecimento;
  const G = {x: 900, y: 290, w: 880, h: 500};
  const nMax = 1300;
  const n2x = (n: number) => G.x + (n / nMax) * G.w;
  const ms2y = (ms: number) => G.y + G.h - ((ms - 240) / (300 - 240)) * G.h;
  const desenho = entre(f, m('Reconhecer um rosto'), m('a busca na galeria'));
  const nAte = desenho * 1200;
  const pts = serie.filter((p) => p.N <= nAte).map((p) => `${n2x(p.N)},${ms2y(p.ms)}`);
  const vDemo = surgir(f, m('oitocentos e quarenta e seis'));
  const vPrim = surgir(f, m('duzentos e cinquenta e seis'));
  const vUlt = surgir(f, m('duzentos e oitenta e oito'));
  const etapas = ['Celular: JPEG até 640 px', 'Detector de rosto', 'MobileFaceNet (int8)', 'Galeria 4 bits · cosseno ≥ 0,50', 'Regra de acesso → ABRIR'];
  return (
    <Moldura cena={cena}>
      <div style={{position: 'absolute', left: 96, top: 280, width: 680}}>
        {etapas.map((e, i) => {
          const v = surgir(f, 8 + i * 10);
          const ativo = Math.floor(f / 12) % etapas.length === i;
          return (
            <div key={e}>
              <div
                style={{
                  fontSize: 32,
                  padding: '20px 26px',
                  borderRadius: 14,
                  background: COR.painel,
                  border: `2px solid ${ativo ? COR.https : COR.borda}`,
                  opacity: v,
                }}
              >
                {e}
              </div>
              {i < etapas.length - 1 ? <div style={{height: 26, marginLeft: 40, borderLeft: `3px solid ${COR.borda}`, opacity: v}} /> : null}
            </div>
          );
        })}
        <div style={{fontSize: 24, color: COR.suave, marginTop: 18}}>tudo no ESP32-S3; a imagem não sai do S3</div>
      </div>
      <svg style={{position: 'absolute', left: 0, top: 0}} width={1920} height={1080}>
        <rect x={G.x} y={G.y} width={G.w} height={G.h} fill={COR.painel} rx={14} />
        {[250, 270, 290].map((v) => (
          <g key={v}>
            <line x1={G.x} x2={G.x + G.w} y1={ms2y(v)} y2={ms2y(v)} stroke={COR.borda} strokeWidth={1} />
            <text x={G.x - 12} y={ms2y(v) + 8} fill={COR.suave} fontSize={22} textAnchor="end" fontFamily={FONTE}>{v}</text>
          </g>
        ))}
        {[0, 400, 800, 1200].map((n) => (
          <text key={n} x={n2x(n)} y={G.y + G.h + 34} fill={COR.suave} fontSize={22} textAnchor="middle" fontFamily={FONTE}>{n}</text>
        ))}
        <text x={G.x} y={G.y - 18} fill={COR.texto} fontSize={28} fontWeight={600} fontFamily={FONTE}>
          Reconhecer um rosto: mediana (ms) × cadastros na galeria
        </text>
        <polyline points={pts.join(' ')} fill="none" stroke={COR.https} strokeWidth={5} />
        {serie.filter((p) => p.N <= nAte).map((p) => (
          <circle key={p.N} cx={n2x(p.N)} cy={ms2y(p.ms)} r={7} fill={COR.https} />
        ))}
        <text x={n2x(10) + 14} y={ms2y(255.8) + 40} fill={COR.https} fontSize={26} fontWeight={700} opacity={vPrim} fontFamily={FONTE}>256 ms (N=10)</text>
        <text x={n2x(1200)} y={ms2y(288.2) - 22} fill={COR.https} fontSize={26} fontWeight={700} textAnchor="end" opacity={vUlt} fontFamily={FONTE}>288 ms (N=1.200)</text>
        <g opacity={vDemo}>
          <circle cx={n2x(846)} cy={ms2y(273)} r={14} fill="none" stroke={COR.lora} strokeWidth={4} />
          <text x={n2x(846) + 26} y={ms2y(273) + 46} fill={COR.lora} fontSize={26} fontWeight={700} textAnchor="middle" fontFamily={FONTE}>
            demo: 846 cadastros, ~273 ms
          </text>
        </g>
        <text x={G.x} y={G.y + G.h + 74} fill={COR.suave} fontSize={22} fontFamily={FONTE}>
          LFW no S3, galeria TurboQuant 4 bits · reconhecimento_resumo_4mb.json e roteiro-demo.md
        </text>
      </svg>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 07 API alterada
const ApiAlterada: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const tMarca = m('marca hoje como feriado');
  const tTroca = m('aponta o ésse três');
  const tFecha = m('fecha a sala');
  const tModo = m('A porta recebe o modo');
  const tStatus = m('dezenove vírgula nove');
  const tNeg = m('o aluno é negado');
  const S = {x: 120, y: 330, w: 420, h: 200};
  const PO = {x: 120, y: 690, w: 420, h: 150};
  const BA = {x: 1180, y: 270, w: 600, h: 150};
  const SIM = {x: 1180, y: 520, w: 600, h: 260};
  const trocou = f >= tTroca;
  const modo0 = f >= tFecha;
  const vCal = surgir(f, tMarca);
  const ciclo = (ini: number, per: number) => (f < ini ? -100 : ini + Math.floor((f - ini) / per) * per);
  const pBA = ciclo(10, 60);
  const pSim = ciclo(tTroca, 60);
  const vNeg = surgir(f, tNeg);
  return (
    <Moldura cena={cena}>
      <Enlace x1={S.x + S.w} y1={S.y + 60} x2={BA.x} y2={BA.y + BA.h / 2} cor={trocou ? COR.borda : COR.https} rotulo={trocou ? '' : 'HTTPS GET /{ano}'} rotuloDy={-16} />
      <Enlace x1={S.x + S.w} y1={S.y + 140} x2={SIM.x} y2={SIM.y + 90} cor={COR.https} p={entre(f, tTroca - 10, tTroca + 10)} tracejado rotulo="HTTP (LAN)" rotuloDy={36} />
      <Enlace x1={S.x + S.w / 2} y1={S.y + S.h} x2={PO.x + PO.w / 2} y2={PO.y} cor={COR.lora} tracejado rotulo="LoRa" rotuloDx={-50} rotuloDy={6} />
      <No {...S} titulo="Porteiro S3" sub="regra de acesso · modo da sala" cor={COR.https}>
        <div style={{marginTop: 14, fontSize: 30, fontWeight: 700, padding: '6px 18px', borderRadius: 10, background: modo0 ? COR.erro : COR.ok, color: '#0D131D'}}>
          {modo0 ? 'Modo 0 · sala fechada' : 'Modo 1 · aula'}
        </div>
      </No>
      <No {...PO} titulo="Nó da porta" sub={f >= tModo + 20 ? 'aplica o modo 0 assim que recebe' : 'modo 1'} cor={COR.ok} />
      <No {...BA} titulo="BrasilAPI de feriados" sub="brasilapi.com.br/api/feriados/v1/{ano}" cor={trocou ? COR.borda : COR.https} apagado={trocou ? 0.8 : 0} />
      <No {...SIM} titulo="API simulada da central" sub="mesmo formato da BrasilAPI" cor={COR.https} visivel={Math.max(0.35, vCal)}>
        <div style={{marginTop: 16, fontFamily: MONO, fontSize: 28, padding: '10px 16px', borderRadius: 10, background: '#1D2838', opacity: vCal, color: COR.erro}}>
          {'{"date": "2026-11-05", "name": "Feriado de teste"}'}
        </div>
      </No>
      {!trocou ? <Pacote x1={S.x + S.w} y1={S.y + 60} x2={BA.x} y2={BA.y + BA.h / 2} inicio={pBA} fim={pBA + 22} cor={COR.https} cadeado /> : null}
      {trocou ? <Pacote x1={SIM.x} y1={SIM.y + 90} x2={S.x + S.w} y2={S.y + 140} inicio={pSim} fim={pSim + 22} cor={COR.https} cadeado={false} rotulo="feriados" /> : null}
      <Pacote x1={S.x + S.w / 2} y1={S.y + S.h} x2={PO.x + PO.w / 2} y2={PO.y} inicio={tModo} fim={tModo + 20} cor={COR.lora} rotulo="MODO 0" />
      <Pacote x1={PO.x + PO.w / 2} y1={PO.y} x2={S.x + S.w / 2} y2={S.y + S.h} inicio={tStatus - 20} fim={tStatus} cor={COR.ok} rotulo="STATUS" />
      <div style={{position: 'absolute', left: 620, top: 600, display: 'flex', flexDirection: 'column', gap: 24}}>
        <Medida valor="0,4 s" rotulo="troca da URL → S3 no modo 0" cor={COR.erro} visivel={surgir(f, tFecha)} />
        <Medida valor="19,9 s" rotulo="porta confirma pelo STATUS (a cada 30 s)" cor={COR.lora} visivel={surgir(f, tStatus)} />
      </div>
      <div style={{position: 'absolute', left: 1180, top: 820, width: 600, fontSize: 32, fontWeight: 700, color: COR.erro, opacity: vNeg}}>
        Rosto do aluno → negado (feriado)
        <div style={{fontSize: 26, color: COR.suave, fontWeight: 500}}>salvo exceção “liberar” do professor</div>
      </div>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 08 Comando remoto
const Comando: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const nos = [
    {t: 'Painel', s: 'coordenação (admin)', c: COR.mqtt},
    {t: 'Central', s: 'FastAPI', c: COR.mqtt},
    {t: 'Broker', s: 'Mosquitto TLS 8883', c: COR.mqtt},
    {t: 'Porteiro S3', s: 'ponte MQTT ↔ LoRa', c: COR.https},
    {t: 'Nó da porta', s: 'servo · LED · buzzer', c: COR.ok},
  ];
  const W = 300;
  const gap = 60;
  const x0 = (1920 - (nos.length * W + (nos.length - 1) * gap)) / 2;
  const y = 380;
  const H = 170;
  const cx = (i: number) => x0 + i * (W + gap);
  const rotulos = ['POST /api/porta/abrir', 'porteiro/porta/comando', 'MQTT/TLS', 'LoRa ABRIR'];
  const tempos = [m('clica em abrir porta'), m('A central publica'), m('o ésse três o recebe'), m('manda o abrir pelo lora'), m('A porta confere')];
  const tAck = m('abre e confirma');
  const aberta = f >= tempos[4] && f < tAck + 90;
  const vAck = surgir(f, m('cento e trinta e cinco'));
  const vEco = surgir(f, m('Logo após um reinício'));
  const vEco2 = surgir(f, m('remontado'));
  return (
    <Moldura cena={cena}>
      {nos.map((n, i) => (
        <No key={n.t} x={cx(i)} y={y} w={W} h={H} titulo={n.t} sub={n.s} cor={n.c} visivel={surgir(f, 4 + i * 6)}>
          {i === 4 ? (
            <div style={{marginTop: 8, fontSize: 26, fontWeight: 700, color: aberta ? COR.ok : COR.suave}}>{aberta ? 'ABERTA' : 'trancada'}</div>
          ) : null}
        </No>
      ))}
      {rotulos.map((r, i) => (
        <React.Fragment key={r}>
          <Enlace x1={cx(i) + W} y1={y + H / 2} x2={cx(i + 1)} y2={y + H / 2} cor={i === 3 ? COR.lora : COR.mqtt} tracejado={i === 3} />
          <div style={{position: 'absolute', left: cx(i) + W / 2, top: y - 64 - (i % 2) * 0, width: W + gap, textAlign: 'center', fontFamily: MONO, fontSize: 22, color: i === 3 ? COR.lora : COR.mqtt, opacity: surgir(f, tempos[i])}}>
            {r}
          </div>
          <Pacote x1={cx(i) + W - 10} y1={y + H / 2} x2={cx(i + 1) + 10} y2={y + H / 2} inicio={tempos[i]} fim={tempos[i + 1]} cor={i === 3 ? COR.lora : COR.mqtt} cadeado={i >= 1} />
        </React.Fragment>
      ))}
      <Pacote x1={cx(4) + 10} y1={y + H / 2 + 40} x2={cx(3) + W - 10} y2={y + H / 2 + 40} inicio={tAck} fim={tAck + 20} cor={COR.ok} rotulo="ACK" />
      <div style={{position: 'absolute', left: 230, top: 650, display: 'flex', gap: 60, alignItems: 'flex-start'}}>
        <Medida valor="135 ms" rotulo="ABRIR por LoRa até o ACK" cor={COR.ok} visivel={vAck} />
        <div style={{opacity: vEco, fontSize: 30, background: COR.painel, borderRadius: 16, padding: '20px 30px', border: `2px solid ${COR.lora}`, lineHeight: 1.5}}>
          <div style={{fontWeight: 700, color: COR.lora}}>Logo após reiniciar o S3 (eco 0)</div>
          <div style={{fontFamily: MONO, fontSize: 26}}>ABRIR #2926 → recusado: eco antigo</div>
          <div style={{fontFamily: MONO, fontSize: 26, opacity: vEco2}}>ABRIR #2927 remontado → aceito · 255 ms no total</div>
        </div>
      </div>
      <div style={{position: 'absolute', left: 230, top: 880, fontSize: 24, color: COR.suave}}>
        Fonte: docs/seguranca.md (teste na bancada USB, 04/nov/2026). O ABRIR remoto é administrativo: não passa pela regra de turma.
      </div>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 09 Matriz de falhas
const LINHAS = [
  ['F1', 'API de feriados fora', 'detectada em 3,0 s; cache da NVS mantém o modo 1', 'BrasilAPI de volta: 2,8 s', 'a pê i de feriados'],
  ['F2', 'API alterada (hoje = feriado)', 'S3 no modo 0 em 0,4 s; porta confirma em 19,9 s', 'modo 1 em 2,8 s; porta 27,3 s', ''],
  ['F3', 'Broker MQTT parado (45 s)', 'S3 decide pela política da flash; LoRa segue', 'S3 na central em 14,8 s', 'broker parado'],
  ['F4', 'Central parada (40 s)', 'S3 e porta sem alteração', 'gravando de novo em 7,5 s', ''],
  ['F5', 'Nó da barreira parado (100 s)', 'nenhum quadro BARREIRA no S3', '1º quadro em 3,5 s', ''],
  ['F6', 'Nó da porta parado', 'porta offline no S3 em 82,3 s', 'online de novo em 2,8 s', 'Sem o nó da porta'],
  ['F7', 'Porteiro (S3) parado', 'porta em modo seguro aos 120 s', 'S3 em 4,9 s; porta sai em 12,2 s', ''],
  ['F8', 'Feixe obstruído', 'corte > 10 s vira falha (16 s e 52 s testados)', 'livre em ~200 ms', ''],
  ['F9', 'S3 reinicia (sem relógio)', 'SNTP em ~4,7 s; 1º ABRIR remontado', '—', ''],
];
const Matriz: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const ini = m('Provoquei');
  const fimLista = m('Com a a pê i') - 4;
  const passo = Math.max(4, (fimLista - ini) / LINHAS.length);
  return (
    <Moldura cena={cena}>
      <div style={{position: 'absolute', left: 96, right: 96, top: 230}}>
        <div style={{display: 'grid', gridTemplateColumns: '80px 470px 1fr 440px', fontSize: 26, color: COR.suave, padding: '0 18px 10px', fontWeight: 600}}>
          <div>#</div>
          <div>Falha provocada</div>
          <div>Medido</div>
          <div>Recuperação medida</div>
        </div>
        {LINHAS.map((l, i) => {
          const v = surgir(f, ini + i * passo, 8);
          const destaque = l[4] ? entre(f, m(l[4]), m(l[4]) + 8) - entre(f, m(l[4]) + 110, m(l[4]) + 125) : 0;
          return (
            <div
              key={l[0]}
              style={{
                display: 'grid',
                gridTemplateColumns: '80px 470px 1fr 440px',
                fontSize: 28,
                padding: '10px 18px',
                marginBottom: 5,
                borderRadius: 10,
                background: destaque > 0 ? `rgba(245,165,36,${0.22 * destaque})` : COR.painel,
                border: `2px solid ${destaque > 0.5 ? COR.lora : 'transparent'}`,
                opacity: v,
                transform: `translateX(${(1 - v) * -40}px)`,
              }}
            >
              <div style={{fontWeight: 700, color: COR.lora}}>{l[0]}</div>
              <div style={{fontWeight: 600}}>{l[1]}</div>
              <div style={{color: COR.texto}}>{l[2]}</div>
              <div style={{color: COR.ok}}>{l[3]}</div>
            </div>
          );
        })}
        <div style={{fontSize: 22, color: COR.suave, marginTop: 8}}>
          Fonte: docs/falhas.md e docs/resultados/falhas/falhas_20261105_0104.json
        </div>
      </div>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 10 Modo seguro
const ModoSeguro: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const {fps} = useVideoConfig();
  const m = useMarca(cena);
  const tPara = m('Sem nenhum quadro');
  const tSeguro = m('a porta entra em modo seguro');
  const tVolta = m('Ao religar');
  const tSai = m('a porta sai do modo seguro');
  const contador = interpolate(f, [tPara, tSeguro], [0, 120], {extrapolateLeft: 'clamp', extrapolateRight: 'clamp'});
  const volta = interpolate(f, [tVolta, tSai], [0, 12.2], {extrapolateLeft: 'clamp', extrapolateRight: 'clamp'});
  const s3Fora = f >= tPara - 10 && f < tVolta;
  const seguro = f >= tSeguro && f < tSai;
  const piscaLento = Math.floor(f / (fps * 0.5)) % 2 === 0; // LED vermelho piscando lento
  const S = {x: 140, y: 330, w: 460, h: 230};
  const yEnl = 535;
  const PO = {x: 1320, y: 330, w: 460, h: 300};
  const per = 45;
  const ultimoPkt = f < tPara - 10 ? Math.floor(f / per) * per : -100;
  const pktVolta = f >= tVolta ? tVolta + Math.floor((f - tVolta) / per) * per : -100;
  return (
    <Moldura cena={cena}>
      <Enlace x1={S.x + S.w} y1={yEnl} x2={PO.x} y2={yEnl} cor={s3Fora ? COR.borda : COR.lora} tracejado />
      <Pacote x1={S.x + S.w} y1={yEnl} x2={PO.x} y2={yEnl} inicio={ultimoPkt} fim={ultimoPkt + 22} cor={COR.lora} rotulo="MODO" />
      <Pacote x1={S.x + S.w} y1={yEnl} x2={PO.x} y2={yEnl} inicio={pktVolta} fim={pktVolta + 22} cor={COR.lora} rotulo="MODO" />
      <No {...S} titulo="Porteiro S3" sub={s3Fora ? 'parado (modo de gravação)' : 'no ar'} cor={s3Fora ? COR.borda : COR.https} apagado={s3Fora ? 1 : 0} />
      <No {...PO} titulo="Nó da porta" sub={seguro ? 'MODO SEGURO · trancada, servo reforçado' : 'normal · trancada'} cor={seguro ? COR.erro : COR.ok}>
        <svg width={120} height={120} style={{marginTop: 12}}>
          <circle cx={60} cy={60} r={44} fill={seguro && piscaLento ? COR.erro : '#27303D'} stroke={COR.borda} strokeWidth={4} />
          {seguro && piscaLento ? <circle cx={60} cy={60} r={56} fill="none" stroke={COR.erro} strokeWidth={4} opacity={0.4} /> : null}
        </svg>
      </No>
      <div style={{position: 'absolute', left: 640, top: 225, width: 640, textAlign: 'center'}}>
        <div style={{fontSize: 30, color: COR.suave}}>sem quadros do porteiro (acelerado)</div>
        <div style={{fontSize: 130, fontWeight: 800, lineHeight: 1.15, fontVariantNumeric: 'tabular-nums', color: contador >= 120 ? COR.erro : COR.texto}}>
          {Math.floor(contador)} s
        </div>
        <div style={{height: 18, background: COR.painel, borderRadius: 9, overflow: 'hidden'}}>
          <div style={{width: `${(contador / 120) * 100}%`, height: '100%', background: COR.erro}} />
        </div>
        <div style={{fontSize: 26, color: COR.suave, marginTop: 10}}>PORTA_SEM_PORTEIRO_S = 120 · medido: 112,7 s após a parada</div>
      </div>
      <div style={{position: 'absolute', left: 300, top: 690, display: 'flex', gap: 40}}>
        <Medida valor="120 s" rotulo="entra em modo seguro" cor={COR.erro} visivel={surgir(f, tSeguro)} />
        <Medida valor="4,9 s" rotulo="S3 religado de volta à rede" cor={COR.https} visivel={surgir(f, m('volta à rede'))} />
        <Medida valor={`${fmt(volta)} s`} rotulo="porta sai do modo seguro" cor={COR.ok} visivel={surgir(f, tVolta)} />
      </div>
    </Moldura>
  );
};

// ---------------------------------------------------------------- 11 Segurança e limitações
const Fechamento: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const m = useMarca(cena);
  const seg = [
    ['LoRa: AES-128-GCM, cabeçalho autenticado', 'cifragem'],
    ['Contador por origem contra repetição (NVS)', 'contador contra repetição'],
    ['Eco de recência: 4 quadros mais recentes', 'eco de recência'],
    ['Origem conferida por tipo de quadro', 'origem conferida'],
    ['MQTT: TLS 1.2 + usuário por dispositivo + ACL', 'usa tê éle ésse'],
  ];
  const lim = [
    ['Trava simulada: servo SG90; relé KY-019 sem carga', 'a trava é simulada'],
    ['Barreira única: não distingue entrada de saída', 'Uma barreira só'],
    ['Chave LoRa legível na flash (flash encryption irreversível, não habilitado)', 'a chave do lora'],
    ['LoRa testado só a ~1 m; alcance na sala real a medir', 'não foi habilitada'],
  ];
  const Coluna: React.FC<{titulo: string; cor: string; itens: string[][]; x: number}> = ({titulo, cor, itens, x}) => (
    <div style={{position: 'absolute', left: x, top: 250, width: 820}}>
      <div style={{fontSize: 42, fontWeight: 700, color: cor, marginBottom: 18}}>{titulo}</div>
      {itens.map(([t, k]) => {
        const v = surgir(f, m(k));
        return (
          <div key={t} style={{fontSize: 32, padding: '18px 24px', marginBottom: 14, borderRadius: 12, background: COR.painel, borderLeft: `6px solid ${cor}`, opacity: v, transform: `translateY(${(1 - v) * 20}px)`, lineHeight: 1.25}}>
            {t}
          </div>
        );
      })}
    </div>
  );
  return (
    <Moldura cena={cena}>
      <Coluna titulo="Segurança" cor={COR.ok} itens={seg} x={96} />
      <Coluna titulo="Limitações declaradas" cor={COR.lora} itens={lim} x={1000} />
    </Moldura>
  );
};

// ---------------------------------------------------------------- 12 Encerramento
const Encerramento: React.FC<P> = ({cena}) => {
  const f = useCurrentFrame();
  const v = surgir(f, 4, 18);
  const v2 = surgir(f, 40, 18);
  return (
    <Moldura cena={cena}>
      <AbsoluteFill style={{alignItems: 'center', justifyContent: 'center', textAlign: 'center'}}>
        <div style={{fontSize: 100, fontWeight: 800, opacity: v}}>Porteiro IoT da sala de aula</div>
        <div style={{fontSize: 60, color: COR.lora, marginTop: 20, opacity: v2}}>Obrigado</div>
        <div style={{fontSize: 32, color: COR.suave, marginTop: 50, opacity: v2}}>
          Ronen Rodrigues Silva Filho · PPMEC0166 Princípios de IoT · UnB
        </div>
      </AbsoluteFill>
    </Moldura>
  );
};

export const COMPONENTES: Record<string, React.FC<P>> = {
  'cena-001': Abertura,
  'cena-002': Problema,
  'cena-003': Arquitetura,
  'cena-004': Barreira,
  'cena-005': Passagem,
  'cena-006': Reconhecimento,
  'cena-007': ApiAlterada,
  'cena-008': Comando,
  'cena-009': Matriz,
  'cena-010': ModoSeguro,
  'cena-011': Fechamento,
  'cena-012': Encerramento,
};
