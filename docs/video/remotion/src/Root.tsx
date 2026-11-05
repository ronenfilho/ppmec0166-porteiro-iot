import React from 'react';
import {Composition, Series} from 'remotion';
import cenasJson from './cenas.json';
import {Cena} from './comum';
import {COMPONENTES} from './cenas';

// cenas.json é gerado por docs/video/montar_video.py a partir da duração de cada WAV da narração.
const FPS = 30;
const cenas = cenasJson as Cena[];
const quadros = (c: Cena) => Math.round(c.dur_s * FPS);

const Video: React.FC = () => (
  <Series>
    {cenas.map((c) => {
      const Comp = COMPONENTES[c.id];
      return (
        <Series.Sequence key={c.id} durationInFrames={quadros(c)} name={`${c.id} ${c.bloco}`}>
          <Comp cena={c} />
        </Series.Sequence>
      );
    })}
  </Series>
);

export const Root: React.FC = () => (
  <Composition
    id="VideoReserva"
    component={Video}
    durationInFrames={cenas.reduce((s, c) => s + quadros(c), 0)}
    fps={FPS}
    width={1920}
    height={1080}
  />
);
