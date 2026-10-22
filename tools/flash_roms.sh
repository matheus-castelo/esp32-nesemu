#!/usr/bin/env bash
#
# flash_roms.sh -- grava o container de ROMs na particao "roms" da flash
#
#   tools/flash_roms.sh [build/roms.bin]
#
# Variaveis de ambiente:
#   PORT      porta serial do ESP32 (padrao: deteccao automatica)
#   ESPTOOL   caminho do esptool.py (padrao: procura no PlatformIO/ESP-IDF/PATH)
#
# O offset da particao e lido de partitions.csv.

set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$DIR/flash_roms.py" "$@"
