#!/usr/bin/env python3
"""Disassemble the 'Lookup caller code' lines of an AtlasDiagnostics.log (0.10.6+) with objdump.

Usage: disasm.py AtlasDiagnostics.log [output-dir]
Writes one .bin and one .asm per caller part; addresses are shown as image VAs at the default base 0x140000000,
so they line up with the RVAs in the log (RVA = VA - 0x140000000). Reads the log only; never touches the game.
"""
import os
import re
import subprocess
import sys

LINE = re.compile(r"Lookup caller code \| Caller: (0x[0-9A-F]+) \| Part: ([^|]+?) \| RVA: (0x[0-9A-F]+) \| Bytes: ([0-9A-F ]+|unreadable)")
BASE = 0x140000000


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    out = sys.argv[2] if len(sys.argv) > 2 else "caller-dump"
    os.makedirs(out, exist_ok=True)
    parts = {}
    with open(sys.argv[1], encoding="utf-8", errors="replace") as f:
        for line in f:
            m = LINE.search(line)
            if not m or m.group(4) == "unreadable":
                continue
            key = (m.group(1), m.group(2).strip())
            parts.setdefault(key, {})[int(m.group(3), 16)] = bytes.fromhex(m.group(4))
    for (caller, part), chunks in sorted(parts.items()):
        start = min(chunks)
        data = bytearray()
        for rva in sorted(chunks):
            if rva != start + len(data):
                print(f"{caller} {part}: gap at {rva:#x}; stopping this part there")
                break
            data += chunks[rva]
        name = f"{caller}_{part.replace(' ', '_')}"
        path = os.path.join(out, name + ".bin")
        with open(path, "wb") as b:
            b.write(data)
        asm = subprocess.run(["objdump", "-D", "-b", "binary", "-m", "i386:x86-64", "-M", "intel",
                              f"--adjust-vma={BASE + start:#x}", path], capture_output=True, text=True).stdout
        with open(os.path.join(out, name + ".asm"), "w") as a:
            a.write(asm)
        print(f"{caller} {part}: {len(data)} bytes from RVA {start:#x} -> {name}.asm")


if __name__ == "__main__":
    main()
