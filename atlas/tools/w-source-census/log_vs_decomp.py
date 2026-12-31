#!/usr/bin/env python3
"""Checks the code bytes in an AtlasDiagnostics log against f4_decomp (RL-0049).

With bCompareCode=1 the log holds the running game's bytes for each listed function. The decomp's build/units tables
give each function's exact size and the address of everything it refers to. For every logged function this reports:
- size:  whether the log holds the whole function, by the decomp's size;
- calls: direct calls and jumps that leave the function, and how many of the targets the decomp names in that function's unit;
- data:  RIP-relative addresses, and how many the decomp names (constants and strings often have no name there, so an
         unnamed one is a note, not a mismatch);
- entry: a jump as the first instruction, which means another mod has patched the function.

A call the decomp does not name is a MISMATCH: the logged code is then not the code the decomp describes, and no
address in that function may be used for a hook. Agreement supports the decomp's names and sizes for this game; it
does not verify an address by itself. Bytes that refer to nothing are not checked: a small patch inside a function is
found only by atlas/tools/code-compare/Compare-AtlasCode.ps1 with the GOG file.

Read-only. Prints addresses and the decomp's names only, never its code. Needs capstone (pip install capstone).

Usage: log_vs_decomp.py <f4_decomp clone> <AtlasDiagnostics.log> [--calls RVA] [--out FILE]
  --calls RVA   also list that function's calls, with the address of each call instruction
Exit code: 0 no mismatch, 1 a mismatch, 2 nothing to check.
"""
import argparse, glob, json, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

IMAGE_BASE = 0x140000000
BRANCHES = ('call', 'jmp', 'ja', 'jae', 'jb', 'jbe', 'je', 'jne', 'jg', 'jge', 'jl', 'jle', 'jo', 'jno', 'jp', 'jnp', 'js', 'jns')


def logged_functions(path):
    """RVA -> (begin, end, bytes) for every fingerprint whose bytes are contiguous in the log."""
    out = {}
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.search(r'Code fingerprint \| RVA: 0x([0-9A-F]{8}) \| Range: 0x([0-9A-F]{8})-0x([0-9A-F]{8})', line)
        if m:
            out[int(m.group(1), 16)] = [int(m.group(2), 16), int(m.group(3), 16), bytearray()]
            continue
        m = re.search(r'Code fingerprint bytes \| RVA: 0x([0-9A-F]{8}) \| At: 0x([0-9A-F]{8}) \| Bytes: ((?:[0-9A-F]{2} ?)+)', line)
        if m:
            f = out.get(int(m.group(1), 16))
            if f and f[0] + len(f[2]) == int(m.group(2), 16):
                f[2] += bytes.fromhex(m.group(3))
    return out


def decomp_units(root, rvas):
    """RVA -> (size, symbol, {address: name} of its unit) for the wanted functions."""
    want = {r + IMAGE_BASE for r in rvas}
    out = {}
    for p in sorted(glob.glob(os.path.join(root, 'build', 'units', '*.json'))):
        for u in json.load(open(p, encoding='utf-8'))['units']:
            mine = [f for f in u['functions'] if int(f['address'], 16) in want]
            if not mine:
                continue
            names = {}
            for sym, addr in u['symbols'].items():
                try:
                    names.setdefault(int(addr, 16) if isinstance(addr, str) else int(addr), sym)
                except (TypeError, ValueError):
                    pass
            for f in u['functions']:
                names.setdefault(int(f['address'], 16), f['symbol'])
            for f in mine:
                out[int(f['address'], 16) - IMAGE_BASE] = (f['size'], f['symbol'], names)
    return out


def references(md, begin, code, size):
    """(calls that leave the function, RIP-relative addresses, first mnemonic, bytes decoded). Each as (at, target), absolute."""
    from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_REG_RIP
    start, end = begin + IMAGE_BASE, begin + IMAGE_BASE + size   # the log may hold only the first part
    calls, data, first, done = [], [], None, 0
    for i in md.disasm(bytes(code), start):
        first = first or i.mnemonic
        done += i.size
        for op in i.operands:
            if op.type == X86_OP_IMM and i.mnemonic in BRANCHES and not start <= op.imm < end:
                calls.append((i.address, op.imm))
            elif op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
                data.append((i.address, i.address + i.size + op.mem.disp))
    return calls, data, first, done


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('decomp'); ap.add_argument('log'); ap.add_argument('--calls', type=lambda x: int(x, 16)); ap.add_argument('--out')
    a = ap.parse_args()
    try:
        import capstone
    except ImportError:
        sys.exit('capstone is needed: pip install capstone')
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True

    logged = logged_functions(a.log)
    units = decomp_units(a.decomp, logged)
    rows, notes, bad, checked = [], [], 0, 0
    for rva in sorted(logged):
        begin, end, code = logged[rva]
        if rva not in units:
            rows.append(f'| `{rva:#x}` | - | {len(code)} | - | - | not a function in the decomp |')
            continue
        size, symbol, names = units[rva]
        if len(code) != end - begin or not code:
            rows.append(f'| `{rva:#x}` | {size} | {len(code)} of {end - begin} | - | - | bytes missing from the log |')
            continue
        checked += 1
        code = code[:size]   # a fixed window may run past the function's end
        calls, data, first, done = references(md, begin, code, size)
        unnamed_calls = [(at, t) for at, t in calls if t not in names]
        named_data = sum(1 for _, t in data if t in names)
        whole = 'whole' if len(code) == size else f'first {len(code)} bytes only'
        if first == 'jmp':
            result = 'PATCHED at the entry by another mod'
            unnamed_calls = [c for c in unnamed_calls if c[0] != begin + IMAGE_BASE]
        else:
            result = 'agrees'
        if unnamed_calls:
            bad += 1
            result = 'MISMATCH' if first != 'jmp' else result + ', MISMATCH'
            notes += [f'- `{rva:#x}`: the call at `{at - IMAGE_BASE:#x}` goes to `{t - IMAGE_BASE:#x}`, which the decomp does not name there' for at, t in unnamed_calls]
        if done != len(code) and len(code) == size:
            notes.append(f'- `{rva:#x}`: decoded {done} of {len(code)} bytes (a jump table or patched bytes)')
        rows.append(f'| `{rva:#x}` | {size} | {whole} | {len(calls)} ({len(unnamed_calls)} unnamed) | {len(data)} ({named_data} named) | {result} |')
        if a.calls == rva:
            notes += [f'- `{rva:#x}` call at `{at - IMAGE_BASE:#x}` -> `{t - IMAGE_BASE:#x}` {names.get(t, "?")[:90]}' for at, t in calls]

    lines = [f'# Logged code against f4_decomp: {len(logged)} functions, {checked} checked, {bad} with a mismatch', '',
             '| RVA | Decomp size | Logged | Calls out | Data references | Result |', '|---|---|---|---|---|---|'] + rows + [''] + notes
    text = '\n'.join(lines).rstrip() + '\n'
    if a.out:
        open(a.out, 'w', encoding='utf-8').write(text)
    print(text, end='')
    sys.exit(2 if not checked else 1 if bad else 0)


if __name__ == '__main__':
    main()
