// Tema, utilitários de tempo e componentes reaproveitados pelas cenas.
import React from 'react';
import {AbsoluteFill, interpolate, spring, useCurrentFrame, useVideoConfig, Easing} from 'remotion';

export const COR = {
  fundo: '#0D131D',
  painel: '#151E2B',
  borda: '#2A3749',
  texto: '#E9EEF5',
  suave: '#93A1B5',
  lora: '#F5A524', // quadros LoRa
  mqtt: '#A48BFA', // MQTT/TLS
  https: '#38BDF8', // HTTP/HTTPS
  ok: '#34D399',
  erro: '#F87171',
  laser: '#FF3434',
};

export const FONTE = '"Avenir Next", "Helvetica Neue", Helvetica, Arial, sans-serif';
export const MONO = '"SF Mono", Menlo, monospace';

export type Cena = {
  id: string;
  bloco: string;
  titulo: string;
  legenda: string;
  texto: string; // narração exatamente como foi falada
  lead_s: number; // silêncio antes da fala
  audio_s: number; // duração do WAV da fala
  dur_s: number; // duração da cena
  inicio_s: number; // início da cena no vídeo
};

/** Quadro (relativo à cena) em que a narração chega a uma palavra-chave.
 * Estimado pela posição do trecho no texto: a fala tem ritmo quase constante. */
export const criarMarca = (cena: Cena, fps: number) => (chave: string, ajuste_s = 0) => {
  const i = cena.texto.indexOf(chave);
  if (i < 0) throw new Error(`[${cena.id}] palavra-chave ausente na narração: "${chave}"`);
  const frac = i / cena.texto.length;
  return Math.round((cena.lead_s + frac * cena.audio_s + ajuste_s) * fps);
};

export const surgir = (frame: number, inicio: number, dur = 12) =>
  interpolate(frame, [inicio, inicio + dur], [0, 1], {
    extrapolateLeft: 'clamp',
    extrapolateRight: 'clamp',
    easing: Easing.out(Easing.cubic),
  });

export const entre = (frame: number, a: number, b: number) =>
  interpolate(frame, [a, b], [0, 1], {extrapolateLeft: 'clamp', extrapolateRight: 'clamp'});

export const useMola = (inicio: number) => {
  const frame = useCurrentFrame();
  const {fps} = useVideoConfig();
  return spring({frame: frame - inicio, fps, config: {damping: 16, stiffness: 120}});
};

/** Fundo, cabeçalho (bloco + título) e legenda fixa da cena. */
export const Moldura: React.FC<{cena: Cena; children: React.ReactNode}> = ({cena, children}) => {
  const frame = useCurrentFrame();
  const {fps} = useVideoConfig();
  const fim = Math.round(cena.dur_s * fps);
  const opac = interpolate(frame, [0, 10, fim - 10, fim], [0, 1, 1, 0], {
    extrapolateLeft: 'clamp',
    extrapolateRight: 'clamp',
  });
  const legenda = surgir(frame, 8, 14);
  return (
    <AbsoluteFill style={{backgroundColor: COR.fundo, fontFamily: FONTE, color: COR.texto}}>
      <AbsoluteFill style={{opacity: opac}}>
        {cena.titulo ? (
          <div style={{position: 'absolute', left: 96, top: 64, right: 96}}>
            <div style={{fontSize: 30, letterSpacing: 3, color: COR.lora, fontWeight: 600, textTransform: 'uppercase'}}>
              {cena.bloco}
            </div>
            <div style={{fontSize: 64, fontWeight: 700, marginTop: 6, lineHeight: 1.1}}>{cena.titulo}</div>
          </div>
        ) : null}
        <AbsoluteFill>{children}</AbsoluteFill>
        {cena.legenda ? (
          <div
            style={{
              position: 'absolute',
              left: 0,
              right: 0,
              bottom: 52,
              display: 'flex',
              justifyContent: 'center',
              opacity: legenda,
              transform: `translateY(${(1 - legenda) * 20}px)`,
            }}
          >
            <div
              style={{
                fontSize: 38,
                fontWeight: 500,
                padding: '14px 34px',
                borderRadius: 14,
                background: 'rgba(21,30,43,0.92)',
                border: `1px solid ${COR.borda}`,
                maxWidth: 1600,
                textAlign: 'center',
              }}
            >
              {cena.legenda}
            </div>
          </div>
        ) : null}
        <div style={{position: 'absolute', right: 40, top: 30, fontSize: 22, color: COR.suave}}>
          PPMEC0166 · Porteiro IoT
        </div>
      </AbsoluteFill>
    </AbsoluteFill>
  );
};

/** Caixa de um nó (placa ou serviço). */
export const No: React.FC<{
  x: number;
  y: number;
  w: number;
  h: number;
  titulo: string;
  sub?: string;
  cor?: string;
  visivel?: number;
  apagado?: number; // 0..1: escurece o nó (falha)
  children?: React.ReactNode;
}> = ({x, y, w, h, titulo, sub, cor = COR.https, visivel = 1, apagado = 0, children}) => (
  <div
    style={{
      position: 'absolute',
      left: x,
      top: y,
      width: w,
      height: h,
      borderRadius: 18,
      background: COR.painel,
      border: `3px solid ${cor}`,
      opacity: visivel * (1 - 0.7 * apagado),
      transform: `scale(${0.85 + 0.15 * visivel})`,
      filter: apagado > 0 ? `grayscale(${apagado})` : undefined,
      display: 'flex',
      flexDirection: 'column',
      alignItems: 'center',
      justifyContent: 'center',
      textAlign: 'center',
      padding: 12,
      boxSizing: 'border-box',
      boxShadow: `0 0 ${30 * visivel}px ${cor}33`,
    }}
  >
    <div style={{fontSize: 34, fontWeight: 700, lineHeight: 1.15}}>{titulo}</div>
    {sub ? <div style={{fontSize: 24, color: COR.suave, marginTop: 6, lineHeight: 1.25, whiteSpace: 'pre-line'}}>{sub}</div> : null}
    {children}
  </div>
);

/** Cadeado simples (quadro cifrado). */
export const Cadeado: React.FC<{tam?: number; cor?: string}> = ({tam = 26, cor = '#0D131D'}) => (
  <svg width={tam} height={tam} viewBox="0 0 24 24">
    <rect x="5" y="10" width="14" height="11" rx="2" fill={cor} />
    <path d="M8 10V7a4 4 0 0 1 8 0v3" stroke={cor} strokeWidth="2.6" fill="none" />
  </svg>
);

/** Pacote viajando de (x1,y1) a (x2,y2) entre os quadros inicio e fim. */
export const Pacote: React.FC<{
  x1: number;
  y1: number;
  x2: number;
  y2: number;
  inicio: number;
  fim: number;
  cor: string;
  rotulo?: string;
  cadeado?: boolean;
}> = ({x1, y1, x2, y2, inicio, fim, cor, rotulo, cadeado = true}) => {
  const frame = useCurrentFrame();
  if (frame < inicio || frame > fim + 6) return null;
  const p = interpolate(frame, [inicio, fim], [0, 1], {
    extrapolateLeft: 'clamp',
    extrapolateRight: 'clamp',
    easing: Easing.inOut(Easing.quad),
  });
  const op = interpolate(frame, [fim, fim + 6], [1, 0], {extrapolateLeft: 'clamp', extrapolateRight: 'clamp'});
  const x = x1 + (x2 - x1) * p;
  const y = y1 + (y2 - y1) * p;
  return (
    <div style={{position: 'absolute', left: x - 24, top: y - 24, opacity: op}}>
      <div
        style={{
          width: 48,
          height: 48,
          borderRadius: 24,
          background: cor,
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'center',
          boxShadow: `0 0 24px ${cor}`,
        }}
      >
        {cadeado ? <Cadeado /> : null}
      </div>
      {rotulo ? (
        <div
          style={{
            position: 'absolute',
            top: 54,
            left: 24,
            transform: 'translateX(-50%)',
            whiteSpace: 'nowrap',
            fontFamily: MONO,
            fontSize: 24,
            fontWeight: 600,
            color: cor,
          }}
        >
          {rotulo}
        </div>
      ) : null}
    </div>
  );
};

/** Linha (enlace) entre dois pontos, desenhada progressivamente. */
export const Enlace: React.FC<{
  x1: number;
  y1: number;
  x2: number;
  y2: number;
  cor: string;
  p?: number;
  tracejado?: boolean;
  rotulo?: string;
  rotuloDx?: number;
  rotuloDy?: number;
}> = ({x1, y1, x2, y2, cor, p = 1, tracejado, rotulo, rotuloDx = 0, rotuloDy = -18}) => {
  const xe = x1 + (x2 - x1) * p;
  const ye = y1 + (y2 - y1) * p;
  return (
    <svg style={{position: 'absolute', left: 0, top: 0}} width={1920} height={1080}>
      <line
        x1={x1}
        y1={y1}
        x2={xe}
        y2={ye}
        stroke={cor}
        strokeWidth={5}
        strokeDasharray={tracejado ? '14 12' : undefined}
        strokeLinecap="round"
        opacity={0.85}
      />
      {rotulo && p > 0.95 ? (
        <text
          x={(x1 + x2) / 2 + rotuloDx}
          y={(y1 + y2) / 2 + rotuloDy}
          fill={cor}
          fontSize={26}
          fontWeight={600}
          fontFamily={FONTE}
          textAnchor="middle"
        >
          {rotulo}
        </text>
      ) : null}
    </svg>
  );
};

/** Selo com valor medido. */
export const Medida: React.FC<{valor: string; rotulo: string; cor?: string; visivel?: number}> = ({
  valor,
  rotulo,
  cor = COR.ok,
  visivel = 1,
}) => (
  <div
    style={{
      opacity: visivel,
      transform: `translateY(${(1 - visivel) * 24}px)`,
      background: COR.painel,
      border: `2px solid ${cor}`,
      borderRadius: 16,
      padding: '16px 28px',
      textAlign: 'center',
    }}
  >
    <div style={{fontSize: 64, fontWeight: 700, color: cor, lineHeight: 1}}>{valor}</div>
    <div style={{fontSize: 26, color: COR.suave, marginTop: 8}}>{rotulo}</div>
  </div>
);
