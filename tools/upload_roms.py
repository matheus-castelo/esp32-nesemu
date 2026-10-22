"""
upload_roms.py -- hook do PlatformIO: empacota e grava os ROMs no upload.

Adicionado em platformio.ini como:
    extra_scripts = post:tools/upload_roms.py

Assim `pio run -t upload` grava o firmware E a particao "roms". Sem isso, o
upload normal do PlatformIO grava apenas o app e o menu aparece sem jogos.

Para pular a gravacao dos ROMs:
    NESEMU_SKIP_ROM_FLASH=1 pio run -t upload
"""

import os
import subprocess
import sys
from pathlib import Path

Import("env")  # noqa: F821  (fornecido pelo SCons/PlatformIO)
from SCons.Script import Exit  # noqa: E402

PROJECT_DIR = Path(env.subst("$PROJECT_DIR"))  # noqa: F821
ROMS_DIR = PROJECT_DIR / "roms"
CONTAINER = PROJECT_DIR / "build" / "roms.bin"
PACK = PROJECT_DIR / "tools" / "pack_roms.py"
FLASH = PROJECT_DIR / "tools" / "flash_roms.py"


VALID_EXTS = {".nes", ".gb", ".gbc"}


def _rom_files():
    if not ROMS_DIR.is_dir():
        return []
    return sorted(p for p in ROMS_DIR.iterdir() if p.suffix.lower() in VALID_EXTS)


def pack(source, target, env):
    if os.environ.get("NESEMU_SKIP_ROM_FLASH"):
        return

    rom_files = _rom_files()
    if not rom_files:
        print("roms: nenhum .nes em %s -- particao 'roms' nao sera gravada" % ROMS_DIR)
        return

    cmd = [sys.executable, str(PACK), str(ROMS_DIR), "-o", str(CONTAINER), "--quiet"]
    print("roms: empacotando %d jogo(s)..." % len(rom_files))
    rc = subprocess.call(cmd, cwd=str(PROJECT_DIR))
    if rc != 0:
        Exit(rc)


def flash(source, target, env):
    if os.environ.get("NESEMU_SKIP_ROM_FLASH"):
        return

    if not _rom_files() or not CONTAINER.is_file():
        return

    port = env.subst("$UPLOAD_PORT")
    cmd = [sys.executable, str(FLASH), str(CONTAINER)]
    if port:
        cmd += ["--port", port]

    rc = subprocess.call(cmd, cwd=str(PROJECT_DIR))
    if rc != 0:
        Exit(rc)


env.AddPreAction("upload", pack)   # noqa: F821
env.AddPostAction("upload", flash)  # noqa: F821
