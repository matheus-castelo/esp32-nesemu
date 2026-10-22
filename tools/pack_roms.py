#!/usr/bin/env python3
"""
pack_roms.py -- empacota arquivos .nes, .gb e .gbc no container da particao "roms".

O container gravado na flash tem este formato (little-endian), o mesmo
lido por src/romstore.c:

    struct roms_header {          # 20 bytes
        char     magic[4];        # "NRMS"
        uint16_t version;         # 1
        uint16_t count;           # numero de ROMs
        uint32_t index_off;       # offset da tabela de indices
        uint32_t data_off;        # offset do primeiro ROM
        uint32_t total;           # tamanho total do container
    };

    struct roms_entry {           # 44 bytes
        char     name[32];
        uint32_t offset;          # offset absoluto do ROM no container
        uint32_t size;
        uint16_t mapper;          # mapper iNES (NES) ou tipo MBC (GB/GBC)
        uint8_t  flags;           # bit0 = bateria, bit1 = trainer (NES)
        uint8_t  system;          # 0=NES, 1=GB, 2=GBC  (era "pad", compat. v1)
    };

Uso:
    python3 tools/pack_roms.py roms/                  # pasta com .nes/.gb/.gbc
    python3 tools/pack_roms.py roms/ -o build/roms.bin
    python3 tools/pack_roms.py "Super Mario Bros.nes" "Tetris.gb" "Pokemon Red.gbc"
"""

import argparse
import os
import struct
import sys

MAGIC = b"NRMS"
VERSION = 1
HEADER_SIZE = 20
ENTRY_SIZE = 44
NAME_MAX = 32
ALIGN = 16           # alinhe cada ROM em 16 bytes (acesso mais rapido)

FLAG_BATTERY = 0x01
FLAG_TRAINER = 0x02   # bit1 do formato (flags iNES bit 2), apenas NES

SYSTEM_NES = 0
SYSTEM_GB  = 1
SYSTEM_GBC = 2

# Tipos MBC do GB que sao suportados pelo Peanut-GB
GB_MBC_SUPPORTED = {
    0x00: "ROM apenas",
    0x01: "MBC1",
    0x02: "MBC1+RAM",
    0x03: "MBC1+RAM+BATTERY",
    0x05: "MBC2",
    0x06: "MBC2+BATTERY",
    0x0F: "MBC3+TIMER+BATTERY",
    0x10: "MBC3+TIMER+RAM+BATTERY",
    0x11: "MBC3",
    0x12: "MBC3+RAM",
    0x13: "MBC3+RAM+BATTERY",
    0x19: "MBC5",
    0x1A: "MBC5+RAM",
    0x1B: "MBC5+RAM+BATTERY",
    0x1C: "MBC5+RUMBLE",
    0x1D: "MBC5+RUMBLE+RAM",
    0x1E: "MBC5+RUMBLE+RAM+BATTERY",
}

GB_MBC_UNSUPPORTED = {
    0x20: "MBC6",
    0x22: "MBC7+SENSOR+RUMBLE+RAM+BATTERY",
    0xFE: "HuC3",
    0xFF: "HuC1+RAM+BATTERY",
}


def parse_ines(data):
    """Le o header iNES/NES2.0 e devolve (mapper, flags, system, ok)."""
    if len(data) < 16 or data[0:4] != b"NES\x1a":
        return 0, 0, SYSTEM_NES, False

    flags6 = data[6]
    flags7 = data[7]

    mapper = (flags7 & 0xF0) | (flags6 >> 4)

    flags = 0
    if flags6 & 0x02:
        flags |= FLAG_BATTERY
    if flags6 & 0x04:
        flags |= FLAG_TRAINER

    return mapper, flags, SYSTEM_NES, True


def parse_gb(data, path):
    """
    Le o header do cartucho GB/GBC e devolve (mbc, flags, system, ok).
    Avisa se o MBC nao for suportado pelo Peanut-GB.
    """
    if len(data) < 0x150:
        print("aviso: '%s' muito pequeno para ser um ROM GB/GBC (%d bytes)" %
              (path, len(data)), file=sys.stderr)
        return 0, 0, SYSTEM_GB, False

    # Verifica logo do Nintendo (0x104..0x133)
    nintendo_logo = bytes([
        0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B,
        0x03, 0x73, 0x00, 0x83, 0x00, 0x0C, 0x00, 0x0D,
        0x00, 0x08, 0x11, 0x1F, 0x88, 0x89, 0x00, 0x0E,
        0xDC, 0xCC, 0x6E, 0xE6, 0xDD, 0xDD, 0xD9, 0x99,
        0xBB, 0xBB, 0x67, 0x63, 0x6E, 0x0E, 0xEC, 0xCC,
        0xDD, 0xDC, 0x99, 0x9F, 0xBB, 0xB9, 0x33, 0x3E,
    ])
    if data[0x104:0x134] != nintendo_logo:
        print("aviso: '%s' nao tem o logo Nintendo valido" % path, file=sys.stderr)
        # nao e' fatal; o Peanut-GB emula o DMG que rejeitaria o jogo, mas podemos tentar

    mbc_byte = data[0x147]
    cgb_flag = data[0x143]

    # CGB: bit 7 set = so GBC; bit 6 set = GBC compat; 0 = DMG apenas
    if cgb_flag & 0x80:
        system = SYSTEM_GBC
    else:
        system = SYSTEM_GB

    # Bateria
    flags = FLAG_BATTERY if mbc_byte in (
        0x03, 0x06, 0x09, 0x0D, 0x0F, 0x10, 0x13, 0x1B, 0x1E, 0x22, 0xFF
    ) else 0

    if mbc_byte in GB_MBC_UNSUPPORTED:
        print("aviso: '%s' usa %s (nao suportado pelo Peanut-GB), pulando" %
              (path, GB_MBC_UNSUPPORTED[mbc_byte]), file=sys.stderr)
        return mbc_byte, flags, system, False

    if mbc_byte not in GB_MBC_SUPPORTED:
        print("aviso: '%s' usa MBC desconhecido 0x%02X, tentando assim mesmo" %
              (path, mbc_byte), file=sys.stderr)

    return mbc_byte, flags, system, True


def sanitize(name):
    """Nome para o menu: ASCII, sem quebras de linha, no maximo 31 chars."""
    out = []
    for ch in name:
        if 32 <= ord(ch) < 127:
            out.append(ch)
        else:
            out.append("_")
    text = "".join(out).strip()
    return text[: NAME_MAX - 1]


def collect(args):
    """Junta os arquivos .nes/.gb/.gbc a partir de pastas e/ou nomes de arquivo."""
    exts = (".nes", ".gb", ".gbc")
    files = []
    for path in args:
        if os.path.isdir(path):
            for name in sorted(os.listdir(path)):
                if name.lower().endswith(exts):
                    files.append(os.path.join(path, name))
        elif os.path.isfile(path):
            files.append(path)
        else:
            print("aviso: '%s' nao existe" % path, file=sys.stderr)
    return files


SYSTEM_TAG = {SYSTEM_NES: "NES", SYSTEM_GB: "GB ", SYSTEM_GBC: "GBC"}


def main():
    ap = argparse.ArgumentParser(
        description="Empacota ROMs .nes/.gb/.gbc para a flash do ESP32")
    ap.add_argument("inputs", nargs="+", help="pasta(s) e/ou arquivo(s) .nes/.gb/.gbc")
    ap.add_argument("-o", "--output", default="build/roms.bin", help="arquivo de saida")
    ap.add_argument("--max-size", type=int, default=0x230000,
                    help="tamanho maximo do container (default: 0x230000 = 2.19 MB)")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    files = collect(args.inputs)
    if not files:
        print("erro: nenhum arquivo .nes/.gb/.gbc encontrado", file=sys.stderr)
        return 1

    entries = []
    data = bytearray()

    for path in files:
        ext = os.path.splitext(path)[1].lower()

        with open(path, "rb") as fh:
            rom = fh.read()

        if ext == ".nes":
            mapper, flags, system, ok = parse_ines(rom)
            if not ok:
                print("erro: '%s' nao parece um ROM iNES (magic invalido)" % path,
                      file=sys.stderr)
                return 1
        elif ext in (".gb", ".gbc"):
            mapper, flags, system, ok = parse_gb(rom, path)
            if not ok:
                continue   # MBC nao suportado: pula sem falhar
        else:
            print("aviso: extensao desconhecida '%s', pulando" % path, file=sys.stderr)
            continue

        # alinhamento
        while len(data) % ALIGN:
            data.append(0xFF)

        offset = len(data)
        name = sanitize(os.path.splitext(os.path.basename(path))[0])

        entries.append((name, offset, len(rom), mapper, flags, system))
        data.extend(rom)

        if not args.quiet:
            battery_tag = "  (bateria)" if flags & FLAG_BATTERY else ""
            print("  + [%s] %-28s %8d bytes  mapper/MBC 0x%02X%s" %
                  (SYSTEM_TAG.get(system, "???"), name[:28], len(rom), mapper, battery_tag))

    if not entries:
        print("erro: nenhum ROM valido para empacotar", file=sys.stderr)
        return 1

    index_off = HEADER_SIZE
    data_off = index_off + len(entries) * ENTRY_SIZE

    header = struct.pack("<4sHHIII", MAGIC, VERSION, len(entries), index_off,
                         data_off, data_off + len(data))

    index = bytearray()
    for name, rel, size, mapper, flags, system in entries:
        index += name.encode("ascii", "replace").ljust(NAME_MAX, b"\0")
        index += struct.pack("<IIHBB", data_off + rel, size, mapper, flags, system)

    container = bytearray(header + index + data)

    if len(container) > args.max_size:
        print("erro: container com %d bytes excede o limite de %d bytes"
              % (len(container), args.max_size), file=sys.stderr)
        return 1

    out_dir = os.path.dirname(os.path.abspath(args.output))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)

    with open(args.output, "wb") as fh:
        fh.write(container)

    if not args.quiet:
        print("%d ROM(s) -> %s (%d bytes de %d)" %
              (len(entries), args.output, len(container), args.max_size))

    return 0


if __name__ == "__main__":
    sys.exit(main())
