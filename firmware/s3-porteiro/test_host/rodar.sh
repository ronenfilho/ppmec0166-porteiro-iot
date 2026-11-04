#!/bin/sh
# Compila e roda o teste de host da regra de acesso. Precisa do ESP-IDF só pelo cJSON (IDF_PATH ou ~/esp/esp-idf).
set -e
cd "$(dirname "$0")"
IDF="${IDF_PATH:-$HOME/esp/esp-idf}"
CJ="$IDF/components/json/cJSON"
OUT="${TMPDIR:-/tmp}/teste_politica"
cc -O1 -c "$CJ/cJSON.c" -o "$OUT-cjson.o"
c++ -std=c++17 -Wall -Wextra -O1 -I../main -I"$CJ" teste_politica.cpp ../main/politica.cpp "$OUT-cjson.o" -o "$OUT"
"$OUT"
