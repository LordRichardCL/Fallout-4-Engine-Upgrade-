#!/usr/bin/env python3
"""Checks the addresses Atlas cites against a newer f4_decomp commit (keeping pace with the decomp).

The decomp is renamed and reorganised daily. This compares two clones (the commit our research cites, and a newer
one) for every RVA Atlas cites in:
- its address databases (atlas/data/addresses/*.tsv);
- the code comparison's default list (atlas/f4se/src/code_compare.cpp);
- the map and the A4 proposal (docs/atlas/PLUGIN_INDEX_MAP.md, PROPOSAL_A4_INDEX_SHARING.md).

For each it reports the function's name and name source (the decomp's "// src:" note) in both, and flags:
- a changed name or name source;
- an address that is no longer a function start, or never was one;
- a length in the code comparison's default list that is not the function's size in the newer commit.

Read-only. It prints addresses and the decomp's names only, never its code.

Usage: decomp_sync.py <atlas repo> <old f4_decomp clone> <new f4_decomp clone> [--out FILE]
"""
import argparse, glob, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import w_source_census as w

IMAGE_BASE = 0x140000000
CITED_FILES = ['atlas/f4se/src/code_compare.cpp', 'docs/atlas/PLUGIN_INDEX_MAP.md', 'docs/atlas/PROPOSAL_A4_INDEX_SHARING.md']


def cited_rvas(repo):
    """RVA -> set of places that cite it."""
    found = {}
    def add(rva, where):
        # Masks such as 0x3FFFFF or 0xFFFFFF are constants, not addresses.
        if 0x1000 <= rva < 0x8000000 and not re.fullmatch(r'[0-9a-f]?f{4,}', f'{rva:x}'):
            found.setdefault(rva, set()).add(where)
    for tsv in sorted(glob.glob(os.path.join(repo, 'atlas', 'data', 'addresses', '*.tsv'))):
        if tsv.endswith('.executables.tsv'):
            continue
        header = None
        for line in open(tsv, encoding='utf-8'):
            if line.startswith('#') or not line.strip():
                continue
            cols = line.rstrip('\n').split('\t')
            if header is None:
                header = cols
                continue
            row = dict(zip(header, cols))
            if row.get('kind') == 'function' and row.get('rva', '').startswith('0x'):
                add(int(row['rva'], 16), os.path.basename(tsv))
    for rel in CITED_FILES:
        path = os.path.join(repo, rel)
        if not os.path.exists(path):
            continue
        text = open(path, encoding='utf-8').read()
        # backticked hex in the docs, "{ 0x..., n, ..." in the code list
        pattern = r'\{\s*(0x[0-9A-Fa-f]{5,8})\s*,' if rel.endswith('.cpp') else r'`(?:0x)?(?:14)?(0x[0-9A-Fa-f]{5,7}|[0-9A-Fa-f]{9})`'
        for m in re.finditer(pattern, text):
            v = int(m.group(1), 16)
            add(v - IMAGE_BASE if v >= IMAGE_BASE else v, os.path.basename(rel))
    return found


def listed_sizes(repo):
    """RVA -> length for the exact targets of the code comparison's default list."""
    text = open(os.path.join(repo, CITED_FILES[0]), encoding='utf-8').read()
    return {int(m.group(1), 16): int(m.group(2)) for m in re.finditer(r'\{\s*(0x[0-9A-Fa-f]+),\s*(\d+),\s*"[^"]*",\s*true\s*\}', text)}


def provenance(chunk):
    m = re.search(r'//\s*src:\s*([^\n]*)', chunk)
    if not m:
        return '-'
    tag = m.group(1).split()[0] if m.group(1).split() else '-'
    return tag


def snapshot(root):
    listed = w.listed_functions(root)
    chunks = w.split_functions(root)
    out = {}
    for va, (sym, size) in listed.items():
        chunk = chunks.get(va, ('', ''))[1] if isinstance(chunks.get(va), tuple) else ''
        out[va - IMAGE_BASE] = (sym, size, provenance(chunk))
    return out


def short(sym):
    m = re.match(r'\?(\w+)@(\w+)@', sym)
    if m and not m.group(2).startswith('f4m_'):
        return m.group(2) + '::' + m.group(1)
    return (m.group(1) if m else sym)[:70]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('repo'); ap.add_argument('old'); ap.add_argument('new'); ap.add_argument('--out')
    a = ap.parse_args()
    cited = cited_rvas(a.repo)
    old, new = snapshot(a.old), snapshot(a.new)
    changed, missing, same = [], [], 0
    for rva in sorted(cited):
        o, n = old.get(rva), new.get(rva)
        where = ', '.join(sorted(cited[rva]))
        if n is None:
            missing.append((rva, o, where))
        elif o is None or short(o[0]) != short(n[0]) or o[2] != n[2]:
            changed.append((rva, o, n, where))
        else:
            same += 1
    lines = [f'# Decomp sync: {len(cited)} cited RVAs', '',
             f'- unchanged: {same}', f'- renamed or re-sourced: {len(changed)}', f'- not a function start in the new commit: {len(missing)}', '']
    if changed:
        lines += ['| RVA | Old name (source) | New name (source) | Cited in |', '|---|---|---|---|']
        for rva, o, n, where in changed:
            old_text = f'`{short(o[0])}` ({o[2]})' if o else 'not a function start'
            lines.append(f'| `{rva:#x}` | {old_text} | `{short(n[0])}` ({n[2]}) | {where} |')
        lines.append('')
    if missing:
        lines += ['Not a function start in the new commit (a global, a rejected entry, or inside a function):', '']
        lines += [f'- `{rva:#x}` ({where}){": was " + short(o[0]) if o else ""}' for rva, o, where in missing]
        lines.append('')
    sizes = listed_sizes(a.repo)
    wrong = [(rva, n, new[rva][1] if rva in new else None) for rva, n in sorted(sizes.items()) if rva not in new or new[rva][1] != n]
    lines += [f'Code comparison lengths: {len(sizes) - len(wrong)} of {len(sizes)} are the whole function in the new commit.']
    lines += [f'- `{rva:#x}`: listed {n}, the decomp has {size}' for rva, n, size in wrong] + ['']
    text = '\n'.join(lines)
    if a.out:
        open(a.out, 'w', encoding='utf-8').write(text)
    print(text)


if __name__ == '__main__':
    main()
