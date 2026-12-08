#!/usr/bin/env python3
"""
flash_roms.py -- grava o container de ROMs na particao "roms" da flash.

O offset e o tamanho da particao sao lidos de partitions.csv, para nao ficarem
duplicados em dois lugares. O esptool e procurado no PlatformIO, no ESP-IDF ou
no PATH.

Uso:
    python3 tools/flash_roms.py                     # build/roms.bin, porta auto
    python3 tools/flash_roms.py build/roms.bin
    python3 tools/flash_roms.py -p /dev/ttyUSB0
    PORT=/dev/ttyACM0 tools/flash_roms.sh
"""

import argparse
import glob
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PARTITIONS = ROOT / "partitions.csv"
DEFAULT_BIN = ROOT / "build" / "roms.bin"

def find_partition(csv_path, name="roms"):
    """Devolve (offset, tamanho) da particao `name` em partitions.csv."""
    for raw in csv_path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        cols = [c.strip() for c in line.split(",")]
        if len(cols) >= 5 and cols[0] == name:
            return int(cols[3], 0), int(cols[4], 0)
    raise SystemExit(f"erro: particao '{name}' nao encontrada em {csv_path}")

def find_esptool():
    """Procura o esptool.py no PlatformIO, no ESP-IDF, no PATH ou em ESPTOOL."""
    env_path = os.environ.get("ESPTOOL")
    if env_path:
        if Path(env_path).is_file():
            return env_path
        raise SystemExit(f"erro: ESPTOOL='{env_path}' nao existe")

    candidates = []

    core_dirs = [
        os.environ.get("PLATFORMIO_CORE_DIR"),
        os.path.expanduser("~/.platformio"),
    ]
    for core in core_dirs:
        if core:
            candidates.extend(
                glob.glob(os.path.join(core, "packages", "tool-esptoolpy",
                                       "esptool.py"))
            )
            candidates.extend(
                glob.glob(os.path.join(core, "packages", "*esptool*", "esptool.py"))
            )

    candidates.extend(glob.glob(os.path.expanduser("~/.espressif/python_env/*/bin/esptool.py")))
    candidates.append(os.path.expanduser("~/.espressif/tools/esptool*/*/esptool.py"))

    for found in shutil.which("esptool.py"), shutil.which("esptool"):
        if found:
            candidates.append(found)

    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return candidate

    raise SystemExit(
        "erro: esptool.py nao encontrado. Defina ESPTOOL=/caminho/para/esptool.py"
    )

def flash(bin_path, port=None, baud=460800, offset=None):
    bin_path = Path(bin_path).resolve()

    if not bin_path.is_file():
        raise SystemExit(
            f"erro: '{bin_path}' nao existe -- rode antes: "
            "python3 tools/pack_roms.py roms/"
        )

    part_offset, part_size = find_partition(PARTITIONS)
    if offset is None:
        offset = part_offset

    size = bin_path.stat().st_size
    if size > part_size:
        raise SystemExit(
            f"erro: container com {size} bytes nao cabe na particao 'roms' "
            f"({part_size} bytes)"
        )

    esptool = find_esptool()
    cmd = [sys.executable, esptool, "--chip", "esp32"]

    if port:
        cmd += ["--port", port]
    if baud:
        cmd += ["--baud", str(baud)]

    cmd += [
        "--before", "default_reset",
        "--after", "hard_reset",
        "write_flash",
        "-z",
        hex(offset),
        str(bin_path),
    ]

    print(f"==> gravando {bin_path.name} ({size} bytes) na particao 'roms' "
          f"@ {hex(offset)}{(' em ' + port) if port else ''}")
    sys.stdout.flush()

    return subprocess.call(cmd)

def main():
    ap = argparse.ArgumentParser(description="Grava os ROMs .nes na particao 'roms'")
    ap.add_argument("bin", nargs="?", default=str(DEFAULT_BIN),
                    help="container gerado por pack_roms.py (default: build/roms.bin)")
    ap.add_argument("-p", "--port", default=os.environ.get("PORT"),
                    help="porta serial (default: $PORT ou deteccao automatica)")
    ap.add_argument(
        "-b", "--baud", type=int, default=460800,
        help="velocidade (default: 460800)"
    )
    ap.add_argument("--offset", type=lambda v: int(v, 0), default=None,
                    help="offset na flash (default: lido de partitions.csv)")
    args = ap.parse_args()

    if args.port in ("auto", ""):
        args.port = None

    return flash(args.bin, args.port, args.baud, args.offset)

if __name__ == "__main__":
    sys.exit(main())
