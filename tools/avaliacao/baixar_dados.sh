#!/usr/bin/env bash
# Baixa as bases públicas da avaliação (marco 6) para dados/ (fora do git).
set -euo pipefail
cd "$(dirname "$0")/../../dados"

# LFW — Labeled Faces in the Wild (Huang et al., 2007). Site oficial (vis-www.cs.umass.edu) fora do ar em out/2026;
# espelho do figshare usado pelo scikit-learn (fetch_lfw_people).
[ -d lfw ] || { curl -fL -o lfw.tgz https://ndownloader.figshare.com/files/5976018 && tar xzf lfw.tgz && rm lfw.tgz; }

# Penn-Fudan Database for Pedestrian Detection and Segmentation (Wang et al., 2007).
[ -d PennFudanPed ] || { curl -fL -o PennFudanPed.zip https://www.cis.upenn.edu/~jshi/ped_html/PennFudanPed.zip && unzip -q PennFudanPed.zip && rm PennFudanPed.zip; }

# COCO 2017 (Lin et al., 2014): só as anotações de instâncias de val2017; as imagens são baixadas sob demanda.
[ -f coco/instances_val2017.json ] || {
  mkdir -p coco && curl -fL -o coco/ann.zip http://images.cocodataset.org/annotations/annotations_trainval2017.zip &&
  unzip -q -j coco/ann.zip annotations/instances_val2017.json -d coco && rm coco/ann.zip; }
echo "ok: $(ls)"
