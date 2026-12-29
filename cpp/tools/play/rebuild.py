"""Turn a listing back into a ROM.

    python rebuild.py <game.asm> <original.gb> <out.gb> [folder with rgbasm and rgblink]

Every instruction is assembled with RGBDS from the text in the listing. Only
bytes that the listing does not show as code (graphics, texts, tables, code that
was not found) come from the original. The result is compared with the original.

Code in RAM cannot be put into a ROM. Its bytes go to <out.gb>.ram, one
instruction per line, for the emulator to compare with what is in RAM when it
runs.
"""

import os
import re
import subprocess
import sys

LINE = re.compile(r"    (\S.*?) +; ([0-9A-F]{2,3}|RAM):([0-9A-F]{4})(?:  (.*))?$")
LABEL = re.compile(r"([A-Za-z_]\w*):$")
DEF = re.compile(r"DEF (\w+) EQU \$([0-9A-F]{4})\b")
NAME = re.compile(r"\b(?:g_[0-9A-F]{4}|r[A-Z][A-Z0-9]*)\b")
AUTO = re.compile(r"\b(?:Sub|L)_([0-9A-F]{2,3}|RAM)_([0-9A-F]{4})(?:_v[0-9]+)?\b")


def read(path):
    """The instructions of a listing: (bank or None for RAM, address, text), and
    the address of every label and of every cell that the listing defines a name for."""
    code, labels, waiting = [], {}, []
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n")
        if m := LABEL.match(line):
            waiting.append(m[1])
        elif m := DEF.match(line):
            labels[m[1]] = int(m[2], 16)
        elif (m := LINE.match(line)) and not line.startswith("    ;"):
            bank = None if m[2] == "RAM" else int(m[2], 16)
            code.append((bank, int(m[3], 16), m[1]))
            for name in waiting:
                labels[name] = int(m[3], 16)
            waiting = []
    for _, _, text in code:
        for name in AUTO.finditer(text):
            labels.setdefault(name[0], int(name[2], 16))
    return code, labels


def length(text):
    """How many bytes an instruction takes, from its text alone."""
    op, _, args = NAME.sub("$0000", text.replace("<computed>", "$0000")).partition(" ")
    if op in ("jr", "ldh"):
        return 1 if "[c]" in args else 2
    if op in ("jp", "call"):
        return 1 if args == "hl" else 3
    if op in ("bit", "res", "set", "rlc", "rrc", "rl", "rr", "sla", "sra", "swap", "srl", "stop"):
        return 2
    if op == "db":
        return 1
    if op == "ld" and re.search(r"\[\$[0-9A-F]{4}\]", args):
        return 3
    if op == "ld" and re.match(r"(bc|de|hl|sp), \$", args):
        return 3
    if op != "rst" and "$" in args:
        return 2
    return 1


def assemble(tools, stem, source, *options):
    """Run RGBDS on a source text. Returns the ROM."""
    with open(stem + ".asm", "w", encoding="ascii", newline="\n") as f:
        f.write(source)
    subprocess.run([os.path.join(tools, "rgbasm"), "-Wno-all", "-o", stem + ".o", stem + ".asm"], check=True)
    subprocess.run([os.path.join(tools, "rgblink"), *options, "-o", stem + ".bin", stem + ".o"], check=True)
    data = open(stem + ".bin", "rb").read()
    for end in (".asm", ".o", ".bin"):
        os.remove(stem + end)
    return data


def rom_source(code, labels, original, mirrored=False):
    """The source of a whole ROM: the code, and the original wherever there is none. If it is
    `mirrored`, all code is in bank 0, but runs at $4000. RGBDS does not know that, so then
    this bank is the second one of a ROM that has no other."""
    size = 0x4000 if mirrored else os.path.getsize(original)
    out = [f"def {name} equ ${at:04X}" for name, at in labels.items()]
    path = os.path.abspath(original).replace("\\", "/")
    at = {(bank, addr): text for bank, addr, text in code}
    for bank in range(size // 0x4000):
        base = 0x4000 if bank or mirrored else 0
        out.append(f'section "bank {bank}", ' + (f"romx[$4000], bank[{bank or 1}]" if base else "rom0[$0000]"))
        pos = 0
        for (_, addr), text in sorted((k, v) for k, v in at.items() if k[0] == bank):
            start = addr - base
            if start > pos:
                out.append(f'incbin "{path}", {bank * 0x4000 + pos}, {start - pos}')
            out.append(text)
            pos = start + length(text)
        if pos < 0x4000:
            out.append(f'incbin "{path}", {bank * 0x4000 + pos}, {0x4000 - pos}')
    return "\n".join(out) + "\n"


def ram_source(code, labels):
    """Four bytes for each instruction: its length, then itself."""
    out = [f"def {name} equ ${at:04X}" for name, at in labels.items()]
    for n, (_, addr, text) in code:
        text = text.replace("<computed>", "@" if text.startswith("jr") else "$0000")
        area = "vram" if addr < 0xA000 else "sram" if addr < 0xC000 else "wram0" if addr < 0xD000 else "wramx" \
            if addr < 0xE000 else "hram"
        out += [f'section "row {n}", romx[${0x4000 + n % 0x1000 * 4:04X}], bank[{1 + n // 0x1000}]', f"db {length(text)}",
                f'load "at {addr}", {area}[${addr:04X}]', text, "endl", f"ds {3 - length(text)}"]
    return "\n".join(out) + "\n"


def across(tools, stem, labels, want, addr, text):
    """The bytes of an instruction that starts at the end of bank 0 and goes on in the bank that is
    selected, and those of the cartridge. No section can hold it, unless there are no banks."""
    source = [f"def {name} equ ${at:04X}" for name, at in labels.items()] + [f'section "across", rom0[${addr:04X}]', text]
    got = assemble(tools, stem, "\n".join(source) + "\n", "-t")[addr:addr + length(text)]
    rest = len(got) - (0x4000 - addr)
    there = [want[addr:0x4000] + want[at:at + rest] for at in range(0x4000, len(want), 0x4000)]
    return got, got if got in there else there[0]


def in_layers(code, place, size):
    """Instructions that overlap cannot be in the same source: split them up."""
    layers = []
    for x in code:
        for layer in layers:
            bank, end = place(layer[-1])
            if bank != place(x)[0] or end + size(layer[-1]) <= place(x)[1]:
                layer.append(x)
                break
        else:
            layers.append([x])
    return layers


def main():
    listing, original, target = sys.argv[1:4]
    tools = sys.argv[4] if len(sys.argv) > 4 else ""
    code, labels = read(listing)
    rom_code = sorted(x for x in code if x[0] is not None)
    ram_code = [x for x in code if x[0] is None]
    place, size_of = lambda x: x[:2], lambda x: length(x[2])
    mirrored = lambda x: x[0] == 0 and x[1] >= 0x4000
    ends = [x for x in rom_code if x[0] == 0 and x[1] < 0x4000 < x[1] + length(x[2])]
    rom_code = [x for x in rom_code if x not in ends]
    layers = in_layers([x for x in rom_code if not mirrored(x)], place, size_of)
    ordinary = len(layers)
    layers += in_layers([x for x in rom_code if mirrored(x)], place, size_of)
    want = open(original, "rb").read()
    wrong = 0
    for n, layer in enumerate(layers):
        got = assemble(tools, f"{target}.{n}", rom_source(layer, labels, original, n >= ordinary))
        if n >= ordinary:
            got = got[0x4000:] + want[0x4000:]
        if n == 0:
            open(target, "wb").write(got)
        for bank, addr, text in layer:
            start = bank * 0x4000 + (addr & 0x3FFF)
            size = length(text)
            if got[start:start + size] != want[start:start + size]:
                wrong += 1
                if wrong <= 10:
                    print(f"  {bank:02X}:{addr:04X} {text}: {got[start:start + size].hex()}, but the cartridge has "
                          f"{want[start:start + size].hex()}")
        if len(got) != len(want) or (got != want and not wrong):
            sys.exit(f"  layer {n} differs from the cartridge outside the code")
    for _, addr, text in ends:
        got, there = across(tools, target + ".e", labels, want, addr, text)
        if got != there:
            wrong += 1
            print(f"  00:{addr:04X} {text}: {got.hex()}, but the cartridge has {there.hex()}")
    with open(target + ".ram", "w", newline="\n") as f:
        rows = sorted(enumerate(ram_code), key=lambda x: x[1][1])
        for layer in in_layers(rows, lambda x: (0, x[1][1]), lambda x: length(x[1][2])):
            data = assemble(tools, f"{target}.r", ram_source(layer, labels))
            for n, (_, addr, text) in layer:
                row = data[0x4000 + 4 * n:]
                f.write(f"{addr:04X} {row[1:1 + row[0]].hex()} {'computed' if '<computed>' in text else 'fixed'}\n")
    same = "identical to the cartridge" if open(target, "rb").read() == want else "NOT identical"
    print(f"{os.path.basename(listing)}: {len(rom_code) + len(ends)} instructions assembled ({sum(map(len, layers[1:ordinary]))} of them "
          f"overlap), {wrong} differ; the rebuilt ROM is {same}; {len(ram_code)} instructions in RAM")
    sys.exit(wrong > 0)


main()
