#!/usr/bin/env python3
"""
pack_roms.py -- empacota arquivos .nes no container da particao "roms".

O container gravado na flash tem este formato (little-endian), o mesmo
lido por src/romstore.c:

    struct roms_header {          # 20 bytes
        char     magic[4];        # "NRMS"
        uint16_t version;         # 1
        uint16_t count;           # numero de ROMs
        uint32_t index_off;       # offset da tabela de indices
        uint32_t data_off;        # offset do primeiro .nes
        uint32_t total;           # tamanho total do container
    };

    struct roms_entry {           # 44 bytes
        char     name[32];
        uint32_t offset;          # offset absoluto do .nes no container
        uint32_t size;
        uint16_t mapper;          # mapper do iNES
        uint8_t  flags;           # bit0 = bateria, bit1 = trainer
        uint8_t  pad;
    };

Uso:
    python3 tools/pack_roms.py roms/                  # pasta com .nes
    python3 tools/pack_roms.py roms/ -o build/roms.bin
    python3 tools/pack_roms.py "Super Mario Bros.nes" "Pokemon Red.nes"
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
FLAG_TRAINER = 0x02   # bit1 do formato (flags iNES bit 2)


def parse_ines(data):
    """Le o header iNES/NES2.0 e devolve (mapper, flags, ok)."""
    if len(data) < 16 or data[0:4] != b"NES\x1a":
        return 0, 0, False

    flags6 = data[6]
    flags7 = data[7]

    mapper = (flags7 & 0xF0) | (flags6 >> 4)

    flags = 0
    if flags6 & 0x02:
        flags |= FLAG_BATTERY
    if flags6 & 0x04:
        flags |= FLAG_TRAINER

    return mapper, flags, True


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
    """Junta os arquivos .nes a partir de pastas e/ou nomes de arquivo."""
    files = []
    for path in args:
        if os.path.isdir(path):
            for name in sorted(os.listdir(path)):
                if name.lower().endswith(".nes"):
                    files.append(os.path.join(path, name))
        elif os.path.isfile(path):
            files.append(path)
        else:
            print("aviso: '%s' nao existe" % path, file=sys.stderr)
    return files


def main():
    ap = argparse.ArgumentParser(description="Empacota ROMs .nes para a flash")
    ap.add_argument("inputs", nargs="+", help="pasta(s) e/ou arquivo(s) .nes")
    ap.add_argument("-o", "--output", default="build/roms.bin", help="arquivo de saida")
    ap.add_argument("--max-size", type=int, default=0x230000,
                    help="tamanho maximo do container (default: 0x230000 = 2.19 MB)")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    files = collect(args.inputs)
    if not files:
        print("erro: nenhum arquivo .nes encontrado", file=sys.stderr)
        return 1

    entries = []
    blobs = []
    data = bytearray()

    for path in files:
        with open(path, "rb") as fh:
            rom = fh.read()

        mapper, flags, ok = parse_ines(rom)
        if not ok:
            print("erro: '%s' nao parece um ROM iNES (magic invalido)" % path, file=sys.stderr)
            return 1

        # alinhamento
        while len(data) % ALIGN:
            data.append(0xFF)

        # offset relativo ao inicio do bloco de dados (o absoluto sai no fim)
        offset = len(data)
        name = sanitize(os.path.splitext(os.path.basename(path))[0])

        entries.append((name, offset, len(rom), mapper, flags))
        blobs.append(rom)
        data.extend(rom)

        if not args.quiet:
            print("  + %-28s %8d bytes  mapper %3d%s" %
                  (name[:28], len(rom), mapper, "  (bateria)" if flags & FLAG_BATTERY else ""))

    index_off = HEADER_SIZE
    data_off = index_off + len(entries) * ENTRY_SIZE

    # reconstroi o container com o offset de dados correto
    header = struct.pack("<4sHHIII", MAGIC, VERSION, len(entries), index_off,
                         data_off, data_off + len(data))

    index = bytearray()
    for name, rel, size, mapper, flags in entries:
        index += name.encode("ascii", "replace").ljust(NAME_MAX, b"\0")
        index += struct.pack("<IIHBB", data_off + rel, size, mapper, flags, 0)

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
