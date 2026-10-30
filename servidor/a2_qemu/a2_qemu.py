"""X1/A2 (docs/protocolo-experimentos.md): o mesmo binário de extração do ESP32-S3 rodando no QEMU da Espressif.

1. Sorteia as fotos (semente fixa) entre as que a placa já extraiu (placa_mbf_parcial.jsonl) e reencoda cada uma
   como a página do celular, gerando os mesmos bytes de JPEG que a placa recebeu.
2. Empacota o lote na partição "fotos" (0x800000) da imagem de flash de 16 MB do firmware qemu-extrator.
3. Roda o QEMU (máquina esp32s3, PSRAM octal) e lê as linhas "@EMB" da UART0.
4. Compara com a placa: igualdade bit a bit dos float32, cosseno e tempo.

Uso: python a2_qemu.py --jsonl placa_mbf_parcial.jsonl --lfw dados/lfw --build firmware/qemu-extrator/build \
         --qemu <qemu-system-xtensa> [--n 200] [--semente 0] [--saida a2.json]
"""
import argparse
import base64
import io
import json
import struct
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageOps

OFFSET_FOTOS = 0x410000
TAM_FOTOS = 0x3F0000
EFUSE_S3 = bytes.fromhex(
    "00000000000000000000000000000000000000000000000000000000000000000000000000000c00" + "00" * 84)


def preparar_jpeg(caminho):
    img = ImageOps.exif_transpose(Image.open(caminho)).convert("RGB")
    k = min(1.0, 640 / max(img.size))
    if k < 1.0:
        img = img.resize((round(img.width * k), round(img.height * k)), Image.BILINEAR)
    buf = io.BytesIO()
    img.save(buf, "JPEG", quality=85)
    return buf.getvalue()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jsonl", required=True)
    ap.add_argument("--lfw", required=True)
    ap.add_argument("--build", required=True)
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--python-idf", default=sys.executable, help="Python com o esptool (o do ESP-IDF)")
    ap.add_argument("--n", type=int, default=200)
    ap.add_argument("--semente", type=int, default=0)
    ap.add_argument("--timeout", type=int, default=7200)
    ap.add_argument("--saida", default="a2_resultado.json")
    args = ap.parse_args()
    build = Path(args.build).resolve()

    regs = [json.loads(l) for l in open(args.jsonl)]
    regs = [r for r in regs if r.get("emb")]
    rng = np.random.default_rng(args.semente)
    regs = [regs[i] for i in sorted(rng.choice(len(regs), size=min(args.n, len(regs)), replace=False))]

    lote = bytearray(b"FOTO" + struct.pack("<I", len(regs)))
    for r in regs:
        j = preparar_jpeg(Path(args.lfw) / r["foto"])
        lote += struct.pack("<I", len(j)) + j + b"\0" * ((-len(j)) % 4)
    assert len(lote) <= TAM_FOTOS, f"lote de {len(lote)} B não cabe na partição"

    flash = build / "qemu_flash_a2.bin"
    subprocess.check_call([args.python_idf, "-m", "esptool", "--chip=esp32s3", "merge_bin", f"--output={flash}",
                           "--fill-flash-size=16MB", "@flash_args"], cwd=build, stdout=subprocess.DEVNULL)
    img = bytearray(flash.read_bytes())
    img[OFFSET_FOTOS:OFFSET_FOTOS + len(lote)] = lote
    flash.write_bytes(img)
    efuse = build / "qemu_efuse.bin"
    if not efuse.exists():
        efuse.write_bytes(EFUSE_S3)

    cmd = [args.qemu, "-M", "esp32s3", "-m", "8M", "-nographic",
           "-drive", f"file={flash},if=mtd,format=raw",
           "-drive", f"file={efuse},if=none,format=raw,id=efuse",
           "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
           "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
           "-global", "driver=ssi_psram,property=is_octal,value=true",
           ]
    t0 = time.time()
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True,
                            errors="replace")
    saidas, log = {}, []
    t_primeira = None
    for linha in proc.stdout:
        if linha.startswith("@EMB "):
            d = json.loads(linha[5:])
            saidas[d["i"]] = d
            if t_primeira is None:
                t_primeira = time.time() - t0
            print(f"\r{len(saidas)}/{len(regs)}", end="", flush=True, file=sys.stderr)
        elif linha.startswith("@FIM") or linha.startswith("@ERR"):
            log.append(linha.strip())
            break
        else:
            log.append(linha.rstrip())
            if any(s in linha for s in ("Guru Meditation", "abort()", "Backtrace")):
                print("\n".join(log[-30:]), file=sys.stderr)
        if time.time() - t0 > args.timeout:
            break
    t_total = time.time() - t0
    proc.kill()

    iguais, cos, tempos_emu, sem = 0, [], [], 0
    detalhes = []
    for i, r in enumerate(regs):
        d = saidas.get(i)
        if not d or not d.get("rostos"):
            sem += 1
            continue
        h, w = d["altura"], d["largura"]
        f = min(d["rostos"], key=lambda f: np.hypot((f["box"][0] + f["box"][2]) / 2 - w / 2,
                                                   (f["box"][1] + f["box"][3]) / 2 - h / 2))
        e_q = np.frombuffer(base64.b64decode(f["emb"]), "<f4")
        e_p = np.frombuffer(base64.b64decode(r["emb"]), "<f4")
        igual = bool(np.array_equal(e_q.view("<u4"), e_p.view("<u4")))
        iguais += igual
        cos.append(float(e_q @ e_p / np.linalg.norm(e_q) / np.linalg.norm(e_p)))
        tempos_emu.append(d["tempo_ms"])
        detalhes.append(dict(foto=r["foto"], igual=igual, cos=cos[-1], kp=f["kp"], box=f["box"]))
    c = np.array(cos) if cos else np.array([np.nan])
    res = dict(n=len(regs), respondidas=len(saidas), sem_rosto_ou_resposta=sem, bit_a_bit=iguais,
               frac_bit_a_bit=iguais / max(1, len(cos)), cos_mediana=float(np.median(c)), cos_min=float(np.min(c)),
               frac_cos_ge_0999=float(np.mean(c >= 0.999)), tempo_total_s=t_total,
               tempo_boot_ate_1a_foto_s=t_primeira,
               tempo_por_foto_s=(t_total - (t_primeira or 0)) / max(1, len(saidas) - 1),
               tempo_esp_timer_ms_mediana=float(np.median(tempos_emu)) if tempos_emu else None,
               semente=args.semente, log_final=log[-5:], detalhes=detalhes)
    Path(args.saida).write_text(json.dumps(res, indent=2, ensure_ascii=False))
    print("\n" + json.dumps({k: v for k, v in res.items() if k != "detalhes"}, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
