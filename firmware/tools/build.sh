#!/bin/sh
# Baut die Firmware im ESP-IDF-Container (nichts muss lokal installiert sein).
set -e
cd "$(dirname "$0")/.."
./tools/prepare.sh
exec docker run --rm -v "$PWD":/project -w /project \
  -u "$(id -u):$(id -g)" -e HOME=/tmp \
  espressif/idf:v5.4 idf.py "${@:-build}"
