#!/usr/bin/env python3
"""Monta o vídeo de reserva da apresentação (PPMEC0166, porteiro IoT).

Fluxo completo (cada etapa pode rodar sozinha com --etapa):

  0. narração (fora deste script, pela skill narracao-local, voz do Ronen, 100% local):
       N="/usr/bin/python3 <AI-Voice-Studio>/pipeline/narrar.py"
       $N novo ppmec0166-video-reserva --video dados/video/placeholder_400s.mp4 --roteiro docs/video/narracao.md
       $N gerar ppmec0166-video-reserva --motor qwen3
     O vídeo provisório só serve para criar o projeto; os tempos reais vêm da etapa 3.
  1. dados:  mede cada WAV e grava remotion/src/cenas.json (duração de cada cena = fala + folgas)
             e remotion/src/dados.json (latências do reconhecimento, tiradas de docs/resultados).
  2. render: Remotion -> dados/video/video_mudo.mp4 (1920x1080, 30 fps, sem áudio).
  3. narrar: grava o roteiro com os tempos de cada fala, recria o projeto da narração sobre o vídeo
             mudo e roda o `montar` da skill (limpeza da voz, -16 LUFS, MP4 com AAC).
             Copia o resultado para dados/video/porteiro-iot-video-reserva.mp4.

Uso: .venv/bin/python docs/video/montar_video.py [--etapa dados|render|narrar|tudo]
"""
import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
REMOTION = REPO / "docs/video/remotion"
SAIDA = REPO / "dados/video"
STUDIO = Path("/Users/ronen/Workspace/Planejamento/Pessoal/AI-Voice-Studio")
NARRAR = ["/usr/bin/python3", str(STUDIO / "pipeline/narrar.py")]
PROJETO = "ppmec0166-video-reserva"
MOTOR = "qwen3"
FOTO_LASER = SAIDA / "imagens/foto_laser_ky008.jpg"  # recorte da foto do kit enviada pelo Ronen

LEAD_S = 0.6  # silêncio antes da fala em cada cena
TAIL_S = 1.0  # respiro depois da fala
TAIL_FINAL_S = 2.5
FPS = 30  # igual ao da composição (remotion/src/Root.tsx)

# Bloco do roteiro (docs/roteiro-demo.md), título e legenda curta de cada cena.
META = {
    "cena-001": ("", "", ""),
    "cena-002": ("Problema", "Quem entra na sala, e quando", "Entrada só no horário da turma, decidida na porta"),
    "cena-003": ("Arquitetura", "3 nós LoRa + servidor on-premise", "LoRa 915 MHz cifrado entre os nós · MQTT/TLS até o servidor"),
    "cena-004": ("Medição", "Barreira de laser no batente", "Contraste = laser desligado − ligado · limiar 230 mV"),
    "cena-005": ("A · Cenário normal", "Passagem pela barreira", "Com passagem, a porta tranca 4,4 s após abrir (sem passagem: 5 s)"),
    "cena-006": ("A · Cenário normal", "Reconhecimento facial no ESP32-S3", "Mediana por rosto: 256 ms (N=10) a 288 ms (N=1.200)"),
    "cena-007": ("B · API alterada", "Hoje vira feriado na API simulada", "S3 fecha a sala em 0,4 s · porta confirma no STATUS (19,9 s)"),
    "cena-008": ("C · Comando remoto", "Abrir a porta pelo painel", "Painel → central → broker → S3 → LoRa → porta · ACK em 135 ms"),
    "cena-009": ("D · Falha", "Matriz de falhas medida (05/nov/2026)", "9 falhas provocadas nas placas e no servidor reais"),
    "cena-010": ("D · Falha", "Porteiro (S3) fora: modo seguro", "Modo seguro aos 120 s · saída 12,2 s após religar o S3"),
    "cena-011": ("Fechamento", "Segurança e limitações", "AES-128-GCM no LoRa · TLS e ACL no MQTT · atuação simulada"),
    "cena-012": ("", "", ""),
}


def projeto_narracao():
    return STUDIO / "projetos" / PROJETO


def etapa_dados():
    pasta = projeto_narracao()
    roteiro = json.loads((pasta / "roteiro.json").read_text(encoding="utf-8"))
    estado = json.loads((pasta / f"estado_{MOTOR}.json").read_text(encoding="utf-8"))
    cenas, cursor = [], 0.0
    for i, seg in enumerate(roteiro):
        e = estado.get(seg["id"], {})
        if not e.get("ok"):
            sys.exit(f"{seg['id']} sem áudio válido: rode o gerar da skill antes.")
        # mede o WAV de novo (não confia só no estado)
        audio = float(subprocess.run(
            ["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", e["arquivo"]],
            capture_output=True, text=True, check=True).stdout)
        tail = TAIL_FINAL_S if i == len(roteiro) - 1 else TAIL_S
        dur = round(round((LEAD_S + audio + tail) * FPS) / FPS, 4)  # múltiplo exato de um quadro
        bloco, titulo, legenda = META[seg["id"]]
        cenas.append({"id": seg["id"], "bloco": bloco, "titulo": titulo, "legenda": legenda,
                      "texto": seg["texto"], "lead_s": LEAD_S, "audio_s": round(audio, 3),
                      "dur_s": dur, "inicio_s": round(cursor, 3), "wav": e["arquivo"]})
        cursor += dur
    (REMOTION / "src/cenas.json").write_text(json.dumps(cenas, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")

    # Latência do reconhecimento por tamanho da galeria (LFW, no S3, partição FAT de 4 MB).
    rec = json.loads((REPO / "docs/resultados/avaliacao/reconhecimento_resumo_4mb.json").read_text(encoding="utf-8"))
    serie = [{"N": p["N"], "ms": round(p["reconhecer_por_rosto_ms"]["mediana"], 1)} for p in rec["pontos"]]
    dados = {
        "reconhecimento": serie,
        "fonte_reconhecimento": "docs/resultados/avaliacao/reconhecimento_resumo_4mb.json",
        # docs/roteiro-demo.md: "reconhecimento cerca de 273 ms no S3 (846 cadastros)"
        "demo": {"N": 846, "ms": 273},
    }
    (REMOTION / "src/dados.json").write_text(json.dumps(dados, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")

    (REMOTION / "public").mkdir(exist_ok=True)
    if FOTO_LASER.exists():
        shutil.copy2(FOTO_LASER, REMOTION / "public/foto_laser_ky008.jpg")
    else:
        print(f"AVISO: {FOTO_LASER} não existe; a cena da barreira vai sem a foto do laser.")
    print(f"{len(cenas)} cenas, {cursor:.1f} s ({cursor / 60:.2f} min)")
    for c in cenas:
        print(f"  {c['id']}  início {c['inicio_s']:7.2f} s  cena {c['dur_s']:6.2f} s  fala {c['audio_s']:6.2f} s")


def etapa_render():
    SAIDA.mkdir(parents=True, exist_ok=True)
    subprocess.run(["npx", "remotion", "render", "src/index.ts", "VideoReserva", str(SAIDA / "video_mudo.mp4"),
                    "--muted", "--concurrency=6"], cwd=REMOTION, check=True)


def etapa_narrar():
    cenas = json.loads((REMOTION / "src/cenas.json").read_text(encoding="utf-8"))
    roteiro = [{"id": c["id"], "inicio": round(c["inicio_s"] + c["lead_s"], 3),
                "fim": round(c["inicio_s"] + c["dur_s"], 3), "texto": c["texto"]} for c in cenas]
    caminho = SAIDA / "roteiro_temporizado.json"
    caminho.write_text(json.dumps(roteiro, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    # Recria só o roteiro e o vídeo do projeto; os WAVs já gerados (mesmos ids) são reaproveitados.
    subprocess.run([*NARRAR, "novo", PROJETO, "--video", str(SAIDA / "video_mudo.mp4"), "--roteiro", str(caminho),
                    "--sobrescrever"], check=True)
    subprocess.run([*NARRAR, "montar", PROJETO, "--motor", MOTOR], check=True)
    saida = projeto_narracao() / "saida"
    shutil.copy2(saida / f"video_narrado_{MOTOR}.mp4", SAIDA / "porteiro-iot-video-reserva.mp4")
    shutil.copy2(saida / f"narracao_{MOTOR}.wav", SAIDA / "narracao.wav")
    shutil.copy2(saida / f"relatorio_{MOTOR}.md", SAIDA / "relatorio_narracao.md")
    destino = SAIDA / "audio_por_trecho"
    destino.mkdir(exist_ok=True)
    for c in cenas:
        shutil.copy2(c["wav"], destino / Path(c["wav"]).name)
    print(f"MP4 final: {SAIDA / 'porteiro-iot-video-reserva.mp4'}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--etapa", default="tudo", choices=["dados", "render", "narrar", "tudo"])
    a = p.parse_args()
    if a.etapa in ("dados", "tudo"):
        etapa_dados()
    if a.etapa in ("render", "tudo"):
        etapa_render()
    if a.etapa in ("narrar", "tudo"):
        etapa_narrar()


if __name__ == "__main__":
    main()
