#!/usr/bin/env python3
"""
make_test_rom.py -- gera um ROM .nes de teste (homebrew).

Serve para validar o emulador e o display sem depender de jogos
licenciados: um padrao de cores que rola na tela (scroll) mostra de
imediato se a emulacao esta rodando e se o corte 256->240 esta correto.

    python3 tools/make_test_rom.py -o roms/teste.nes
"""

import argparse
import re
import sys

# ----------------------------------------------------------------------
# Mini assembler 6502
# ----------------------------------------------------------------------

MODES = {
    "LDA": {"imm": 0xA9, "zp": 0xA5, "zpx": 0xB5, "abs": 0xAD, "absx": 0xBD,
            "absy": 0xB9, "indx": 0xA1, "indy": 0xB1, "acc": 0x0A},
    "STA": {"zp": 0x85, "zpx": 0x95, "abs": 0x8D, "absx": 0x9D,
            "absy": 0x99, "indx": 0x81, "indy": 0x91},
    "LDX": {"imm": 0xA2, "zp": 0xA6, "zpy": 0xB6, "abs": 0xAE, "absy": 0xBE},
    "STX": {"zp": 0x86, "zpy": 0x96, "abs": 0x8E, "absy": 0x8E},
    "LDY": {"imm": 0xA0, "zp": 0xA4, "zpx": 0xB4, "abs": 0xAC, "absx": 0xBC},
    "STY": {"zp": 0x84, "zpx": 0x94, "abs": 0x8C, "absx": 0x8C},
    "INC": {"zp": 0xE6, "zpx": 0xF6, "abs": 0xEE, "absx": 0xFE},
    "DEC": {"zp": 0xC6, "zpx": 0xD6, "abs": 0xCE, "absx": 0xDE},
    "CMP": {"imm": 0xC9, "zp": 0xC5, "zpx": 0xD5, "abs": 0xCD, "absx": 0xDD,
            "absy": 0xD9},
    "CPX": {"imm": 0xE0, "zp": 0xE4, "abs": 0xEC},
    "CPY": {"imm": 0xC0, "zp": 0xC4, "abs": 0xCC},
    "AND": {"imm": 0x29, "zp": 0x25, "abs": 0x2D},
    "ORA": {"imm": 0x09, "zp": 0x05, "abs": 0x0D},
    "EOR": {"imm": 0x49, "zp": 0x45, "abs": 0x4D},
    "BIT": {"zp": 0x24, "abs": 0x2C},
    "ASL": {"acc": 0x0A, "zp": 0x06, "abs": 0x0E},
    "LSR": {"acc": 0x4A, "zp": 0x46, "abs": 0x4E},
    "ROL": {"acc": 0x2A},
    "ROR": {"acc": 0x6A},
}

BRANCH = {"BEQ": 0xF0, "BNE": 0xD0, "BCC": 0x90, "BCS": 0xB0, "BMI": 0x30,
          "BPL": 0x10, "BVC": 0x50, "BVS": 0x70}

SINGLE = {"TAX": 0xAA, "TXA": 0x8A, "TAY": 0xA8, "TYA": 0x98, "TSX": 0xBA,
          "TXS": 0x9A, "INX": 0xE8, "INY": 0xC8, "DEX": 0xCA, "DEY": 0x88,
          "CLC": 0x18, "SEC": 0x38, "CLI": 0x58, "SEI": 0x78, "CLD": 0xD8,
          "SED": 0xF8, "RTS": 0x60, "NOP": 0xEA, "PHA": 0x48, "PLA": 0x68,
          "RTI": 0x40}

LABEL_RE = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*)\s*([+-])\s*(\$?[0-9A-Fa-fx]+)$")


class Asm:
    def __init__(self, org=0x8000):
        self.org = org
        self.code = bytearray()
        self.labels = {}
        self.fixups = []      # (offset, label, delta, kind, pc)

    def pc(self):
        return self.org + len(self.code)

    def _num(self, text):
        text = text.strip()
        if text.startswith("$"):
            return int(text[1:], 16)
        return int(text, 0)

    def _expr(self, text):
        """Devolve (valor, label, delta). label=None se for numerico."""
        text = text.strip()
        m = LABEL_RE.match(text)
        if m:
            return None, m.group(1), self._num(m.group(3)) * (1 if m.group(2) == "+" else -1)
        if text in self.labels:
            return self.labels[text], None, 0
        try:
            return self._num(text), None, 0
        except ValueError:
            # referencia a um label definido depois (corrigida no final)
            return None, text, 0

    def _label_ref(self, text):
        """Sempre interpreta o operando como referencia a label."""
        text = text.strip()
        m = LABEL_RE.match(text)
        if m:
            return m.group(1), self._num(m.group(3)) * (1 if m.group(2) == "+" else -1)
        return text, 0

    def _operand(self, text):
        """Devolve (modo, valor, label, delta)."""
        text = text.strip()
        if not text:
            return ("none", 0, None, 0)
        if text.startswith("#"):
            value, label, delta = self._expr(text[1:])
            return ("imm", value, label, delta)
        if text.upper() == "A":
            return ("acc", 0, None, 0)
        if text.startswith("("):
            inner = text[1:text.index(")")]
            if inner.rstrip().endswith(","):
                value, label, delta = self._expr(inner.rstrip(","))
                return ("indy", value, label, delta)
            value, label, delta = self._expr(inner.rstrip(",X").rstrip(",x"))
            return ("indx", value, label, delta)
        idx = ""
        if text.upper().endswith(",X"):
            idx, text = "x", text[:-2]
        elif text.upper().endswith(",Y"):
            idx, text = "y", text[:-2]
        value, label, delta = self._expr(text)
        return ("idx" + idx, value, label, delta)

    def _abs_addr(self, mode):
        """Converte zp/abs em (modo final, valor, label, delta)."""
        if mode in ("idxx", "idxy"):
            pass
        return mode

    def emit_instr(self, mn, operand):
        if mn in BRANCH:
            self.code.append(BRANCH[mn])
            label, delta = self._label_ref(operand)
            self.fixups.append((len(self.code), label, delta, "rel", self.pc() + 1))
            self.code.append(0)
            return

        if mn == "JMP":
            self.code.append(0x4C)
            label, delta = self._label_ref(operand)
            if label in self.labels:
                addr = self.labels[label] + delta
                self.code.extend((addr & 0xFF, (addr >> 8) & 0xFF))
            else:
                self.fixups.append((len(self.code), label, delta, "abs", 0))
                self.code.extend(b"\0\0")
            return

        if mn in SINGLE:
            self.code.append(SINGLE[mn])
            return

        if mn not in MODES:
            raise ValueError("instrucao desconhecida: %s" % mn)

        table = MODES[mn]
        mode, value, label, delta = self._operand(operand)

        if mode == "none":
            raise ValueError("%s sem operando" % mn)

        if mode == "imm":
            self.code.append(table["imm"])
            if label is not None:
                self.fixups.append((len(self.code), label, delta, "abs8", 0))
                self.code.append(0)
            else:
                self.code.append(value & 0xFF)
            return

        if mode == "acc":
            self.code.append(table["acc"])
            return

        if mode == "indx":
            self.code.append(table["indx"])
            self.code.append(value & 0xFF)
            return

        if mode == "indy":
            self.code.append(table["indy"])
            self.code.append(value & 0xFF)
            return

        # zp / abs / indexados
        if mode == "idxx":
            mode = "zpx" if (value is not None and value < 0x100 and "zpx" in table) else "absx"
        elif mode == "idxy":
            mode = "zpy" if (value is not None and value < 0x100 and "zpy" in table) else "absy"
        else:
            if value is not None and value < 0x100 and "zp" in table:
                mode = "zp"
            else:
                mode = "abs"

        if mode not in table:
            mode = "abs" if "abs" in table else list(table.keys())[0]

        self.code.append(table[mode])

        if mode in ("zp", "zpx", "zpy"):
            self.code.append(value & 0xFF)
            return

        # absoluto (com ou sem indice)
        if label is not None:
            self.fixups.append((len(self.code), label, delta, "abs", 0))
            self.code.extend(b"\0\0")
        else:
            self.code.extend((value & 0xFF, (value >> 8) & 0xFF))

    def assemble(self, lines):
        for raw in lines:
            line = raw.split(";")[0].strip()
            if not line:
                continue
            if line.endswith(":"):
                self.labels[line[:-1].strip()] = self.pc()
                continue
            parts = line.split(None, 1)
            mn = parts[0].upper()
            operand = parts[1] if len(parts) > 1 else None
            if mn == ".BYTE":
                for item in operand.split(","):
                    value, label, delta = self._expr(item)
                    if label is not None:
                        self.fixups.append((len(self.code), label, delta, "abs8", 0))
                        self.code.append(0)
                    else:
                        self.code.append(value & 0xFF)
                continue
            if mn == ".WORD":
                for item in operand.split(","):
                    value, label, delta = self._expr(item)
                    if label is not None:
                        self.fixups.append((len(self.code), label, delta, "abs", 0))
                        self.code.extend(b"\0\0")
                    else:
                        self.code.extend((value & 0xFF, (value >> 8) & 0xFF))
                continue
            self.emit_instr(mn, operand)

        # resolve os labels (labels ainda indefinidos ficam com 0 -- isso
        # acontece na primeira passagem, usada so para medir o tamanho)
        for off, label, delta, kind, pc in self.fixups:
            if label not in self.labels:
                continue
            base = self.labels[label]
            addr = base + delta
            if kind == "rel":
                rel = addr - pc
                self.code[off] = rel & 0xFF
            elif kind == "abs8":
                self.code[off] = addr & 0xFF
            else:
                self.code[off] = addr & 0xFF
                self.code[off + 1] = (addr >> 8) & 0xFF

        return bytes(self.code)


# ----------------------------------------------------------------------
# Dados do ROM de teste
# ----------------------------------------------------------------------

def tile_pattern(n):
    """Padrao 8x8 (2bpp planar) em funcao do indice do tile."""
    kind = n & 7
    out = bytearray(16)
    for row in range(8):
        lo = 0
        hi = 0
        for col in range(8):
            if kind == 0:
                on = False
            elif kind == 1:
                on = True
            elif kind == 2:
                on = ((row + col) & 1) == 0
            elif kind == 3:
                on = (col & 2) == 0
            elif kind == 4:
                on = (row & 2) == 0
            elif kind == 5:
                on = (row in (0, 7)) or (col in (0, 7))
            elif kind == 6:
                on = ((row + col) & 3) < 2
            else:
                on = ((row ^ col) & 4) == 0
            if on:
                hi |= 0x80 >> col
        out[row] = lo
        out[row + 8] = hi
    return bytes(out)


def build_chr():
    chr_data = bytearray(8192)
    for t in range(512):
        chr_data[t * 16:(t + 1) * 16] = tile_pattern(t)
    return bytes(chr_data)


def build_nametable():
    nt = bytearray(960)
    for i in range(960):
        x = i % 32
        y = i // 32
        nt[i] = ((x // 2) * 3 + (y // 2) * 5) & 0xFF
    return bytes(nt)


def build_attributes():
    attr = bytearray(64)
    for cy in range(8):
        for cx in range(8):
            v = (cx + cy) & 3
            attr[cy * 8 + cx] = v | (v << 2) | (v << 4) | (v << 6)
    return bytes(attr)


def build_palette():
    pal = [
        0x0F,                                          # $3F00 universal
        0x01, 0x11, 0x21,                             # paleta 0 (azuis)
        0x06, 0x16, 0x26,                             # paleta 1 (vermelhos)
        0x09, 0x19, 0x29,                             # paleta 2 (verdes)
        0x00, 0x10, 0x30,                             # paleta 3 (ciano)
    ]
    pal += [0x0F] * (32 - len(pal))
    return bytes(pal)


PROGRAM = """
    SEI
    CLD
    LDX #$FF
    TXS
    BIT $2002
    BIT $2002
vblank1:
    BIT $2002
    BPL vblank1
    LDA #$00
    LDX #$00
clear:
    STA $0000,X
    STA $0100,X
    STA $0200,X
    STA $0300,X
    STA $0400,X
    STA $0500,X
    STA $0600,X
    STA $0700,X
    INX
    BNE clear
    LDA #$3F
    STA $2006
    LDA #$00
    STA $2006
    LDX #$00
pal_copy:
    LDA pal_data,X
    STA $2007
    INX
    CPX #$20
    BNE pal_copy
    LDA #$20
    STA $2006
    LDA #$00
    STA $2006
    LDX #$00
nt0:
    LDA nt_data,X
    STA $2007
    INX
    BNE nt0
    LDX #$00
nt1:
    LDA nt_data+256,X
    STA $2007
    INX
    BNE nt1
    LDX #$00
nt2:
    LDA nt_data+512,X
    STA $2007
    INX
    BNE nt2
    LDX #$00
nt3:
    LDA nt_data+768,X
    STA $2007
    INX
    BNE nt3
main_loop:
    BIT $2002
vblank_wait:
    BIT $2002
    BPL vblank_wait
    LDA scroll
    STA $2005
    LDA #$00
    STA $2005
    LDA scroll
    AND #$07
    ORA #$08
    STA $2000
    INC scroll
    JMP main_loop
nmi_handler:
    RTI
"""


def build_rom():
    asm = Asm(0x8000)
    code = asm.assemble(PROGRAM.strip().splitlines())

    pal = build_palette()
    nt = build_nametable()
    attr = build_attributes()

    # dados logo depois do codigo
    data_pc = asm.pc()
    asm.labels["pal_data"] = data_pc
    asm.labels["nt_data"] = data_pc + len(pal)
    asm.labels["scroll"] = 0x0010

    # o codigo referencia pal_data/nt_data: precisa ser remontado com os
    # labels ja definidos (o tamanho do codigo nao muda)
    asm2 = Asm(0x8000)
    asm2.labels.update(asm.labels)
    code = asm2.assemble(PROGRAM.strip().splitlines())

    # 2 bancos de PRG (32 kB) -> mapeados em $8000-$FFFF (vetores em $FFFA)
    prg = bytearray(b"\xFF" * 32768)
    prg[0:len(code)] = code
    off = len(code)
    prg[off:off + len(pal)] = pal
    off += len(pal)
    prg[off:off + len(nt)] = nt
    off += len(nt)
    prg[off:off + len(attr)] = attr

    # vetores
    prg[0x7FFA] = asm2.labels["nmi_handler"] & 0xFF
    prg[0x7FFB] = (asm2.labels["nmi_handler"] >> 8) & 0xFF
    prg[0x7FFC] = 0x00
    prg[0x7FFD] = 0x80
    prg[0x7FFE] = 0x00
    prg[0x7FFF] = 0x80

    header = bytearray(16)
    header[0:4] = b"NES\x1a"
    header[4] = 2        # 2 bancos de PRG (32 kB)
    header[5] = 1        # 1 banco de CHR (8 kB)
    header[6] = 0x00     # mirroring horizontal, sem bateria, sem trainer
    header[7] = 0x00     # mapper 0 (NROM)

    return bytes(header) + bytes(prg) + build_chr()


def main():
    ap = argparse.ArgumentParser(description="gera um ROM .nes de teste")
    ap.add_argument("-o", "--output", default="roms/teste.nes")
    args = ap.parse_args()

    rom = build_rom()

    import os
    out_dir = os.path.dirname(os.path.abspath(args.output))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)

    with open(args.output, "wb") as fh:
        fh.write(rom)

    print("ROM de teste -> %s (%d bytes)" % (args.output, len(rom)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
