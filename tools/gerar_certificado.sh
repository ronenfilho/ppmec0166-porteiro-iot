#!/usr/bin/env bash
# Gera o certificado autoassinado (ECDSA P-256, 10 anos) do HTTPS do porteiro.
# Os navegadores só liberam a câmera ao vivo (getUserMedia, aba "Porteiro") em páginas HTTPS.
# Saída em firmware/s3-porteiro/main/certs/ (fora do git; rode este script antes do primeiro build).
set -euo pipefail
cd "$(dirname "$0")/../firmware/s3-porteiro/main/certs"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 3650 \
  -keyout prvtkey.pem -out servercert.pem -subj "/CN=porteiro.local" \
  -addext "subjectAltName=DNS:porteiro.local,IP:192.168.4.1"
echo "ok: $(pwd)/servercert.pem e prvtkey.pem"
