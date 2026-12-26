#!/usr/bin/env python3
"""W measurement over the f4_decomp source (docs/atlas/RESEARCH_TASKS_W.md, RL-0045).

Runs the source equivalents of the FERS "W measurement" patterns over a local clone of
https://github.com/momusdigital/f4_decomp (1.10.163, plain code) and writes a report in the
same layout as the FERS export, so the two can be compared function by function.

Read-only. Nothing from the decomp is copied into the output except function addresses,
the decomp's own names for them, pattern ids and counts (and, with --samples, short
context lines for the person sorting a sample; do not commit those).

Usage: w_source_census.py <f4_decomp clone> <report.tsv> [--samples N --seed S --sample-out FILE]
"""
import argparse, collections, glob, json, os, random, re, sys

MARK = re.compile(r'^// @f4 (0x[0-9a-fA-F]+)', re.M)

def split_functions(root):
    """address -> (relative path, chunk text). A chunk runs from one '// @f4' marker to the next;
    files under src/f4global hold one function each, named after its address."""
    out = {}
    for path in sorted(glob.glob(os.path.join(root, 'src', '**', '*.cpp'), recursive=True)):
        text = open(path, encoding='utf-8', errors='replace').read()
        rel = os.path.relpath(path, root)
        marks = list(MARK.finditer(text))
        if not marks:
            m = re.search(r'f4g_([0-9a-f]+)\.cpp$', path)
            if m:
                out[int(m.group(1), 16)] = (rel, text)
            continue
        for i, m in enumerate(marks):
            end = marks[i + 1].start() if i + 1 < len(marks) else len(text)
            out[int(m.group(1), 16)] = (rel, text[m.start():end])
    return out

def listed_functions(root):
    """address -> (symbol, size) from build/units (the decomp's own function list)."""
    out = {}
    for p in sorted(glob.glob(os.path.join(root, 'build', 'units', '*.json'))):
        for u in json.load(open(p))['units']:
            for f in u['functions']:
                out[int(f['address'], 16)] = (f['symbol'], f['size'])
    return out

def strip_code(text):
    """Removes comments, string/char literals and #define lines (a macro copied into a chunk is not a use)."""
    text = re.sub(r'^[ \t]*#[ \t]*define\b(?:[^\n]*\\\n)*[^\n]*', '', text, flags=re.M)
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith('//', i):
            j = text.find('\n', i); j = n if j < 0 else j
            out.append(' ' * (j - i)); i = j
        elif text.startswith('/*', i):
            j = text.find('*/', i + 2); j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', text[i:j])); i = j
        elif c in '"\'':
            j = i + 1
            while j < n and text[j] != c and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            j = min(j + 1, n)
            out.append(' ' * (j - i)); i = j
        else:
            out.append(c); i += 1
    return ''.join(out)

# --- Struct members at the offsets that matter, read from each chunk's own type copies --------------
STRUCT_OPEN = re.compile(r'\b(?:struct|class)\s+(\w+)[^;{]*\{')
MEMBER_COMMENT = re.compile(r'^\s*[\w:<>,\s\*&]+?[\s\*&](\w+)\s*(?:\[[^\]]*\])?\s*;\s*//\s*\+?\s*(0x[0-9a-fA-F]+)\b', re.M)
LEAD_PAD = re.compile(r'\{\s*(?:\w+\s+)+\w+\s*\[\s*(0x[0-9a-fA-F]+|\d+)\s*\]\s*;\s*(?://[^\n]*\n\s*)?[\w:<>,\s\*&]+?[\s\*&](\w+)\s*;')
RANGE_PAD = re.compile(r'\[\s*(0x[0-9a-fA-F]+)\s*-\s*0x[0-9a-fA-F]+\s*\]\s*;\s*(?://[^\n]*\n\s*)?[\w:<>,\s\*&]+?[\s\*&](\w+)\s*;')
OFFSETOF = re.compile(r'offsetof\(\s*(\w+)\s*,\s*(\w+)\s*\)\s*==\s*(0x[0-9a-fA-F]+)')

def struct_bodies(text):
    for m in STRUCT_OPEN.finditer(text):
        depth, j = 1, m.end()
        while j < len(text) and depth:
            depth += {'{': 1, '}': -1}.get(text[j], 0); j += 1
        yield m.group(1), text[m.end() - 1:j]

def members_at(text):
    """(struct name, member name, offset) declared in this chunk."""
    found = set()
    for name, body in struct_bodies(text):
        for m in MEMBER_COMMENT.finditer(body):
            found.add((name, m.group(1), int(m.group(2), 16)))
        m = LEAD_PAD.match(body)
        if m:
            found.add((name, m.group(2), int(m.group(1), 0)))
        for m in RANGE_PAD.finditer(body):
            found.add((name, m.group(2), int(m.group(1), 16)))
    for m in OFFSETOF.finditer(text):
        found.add((m.group(1), m.group(2), int(m.group(3), 16)))
    return found

FILE_STRUCT = re.compile(r'^(TESFile|ModInfo)', re.I)
HANDLER_STRUCT = re.compile(r'DataHandler', re.I)
NAMED_FORM_ID = r'iFormID|uiFormID|formID|FormID|formId|m_iFormID|m_formID|GetFormID'

def hexnum(*values):
    """A literal equal to any of the values: hex (any case, leading zeros, suffixes) or decimal."""
    alts = []
    for v in values:
        alts.append(r'0[xX]0*' + ''.join(f'[{c.lower()}{c.upper()}]' if c.isalpha() else c for c in f'{v:x}'))
        alts.append(str(v))
    return r'\b(?:' + '|'.join(alts) + r')[uUlL]*\b'

# (id, task, description, regex, id-handling); same ids as src/FERS.Core/Atlas/WMeasurement.cs where one exists.
PATTERNS = [
    ('shr-24', 'W-1', '>> 24 (signed or not; source cannot tell SHR from SAR)', r'>>=?\s*(?:24|0x18)\b', True),
    ('top-byte-read', 'W-1', 'byte at +0x17 (top byte of the +0x14 form ID), raw offset', r'\+\s*0x17\b', True),
    ('local-mask', 'W-2', '& 0xFFFFFF (local ID)', hexnum(0xFFFFFF), True),
    ('shl-24', 'W-2', '<< 24', r'<<=?\s*(?:24|0x18)\b', True),
    ('index-mask', 'W-2', '0xFF000000 (index mask / FF prefix)', hexnum(0xFF000000), True),
    ('light-prefix', 'W-2', '0xFE000000 (light prefix)', hexnum(0xFE000000), True),
    ('tesfile-index', 'W-2', 'TESFile +0x370 / +0x372: raw offset, a TESFile copy\'s member, or a named accessor', None, True),
    ('form-id-field', 'W-3', 'the form ID by name (iFormID, GetFormID, ...); lower bound', r'\b(?:' + NAMED_FORM_ID + r')\b', False),
    ('files-array', 'W-5', 'TESDataHandler +0xFC0 (full plugins): raw offset or a data-handler copy\'s member', None, False),
    ('small-files-array', 'W-5', 'TESDataHandler +0xFD8 (light plugins): raw offset or a data-handler copy\'s member', None, False),
    ('refid-mask', 'W-6', '0x3FFFFF (22-bit value)', hexnum(0x3FFFFF), False),
    ('refid-shift', 'W-6', '>> 22', r'>>=?\s*(?:22|0x16)\b', False),
    ('refid-type', 'W-6', '0xC00000 (2-bit type)', hexnum(0xC00000), False),
    ('calls-converter', 'src', 'calls 0x131FA0 TESFile::AdjustFormIDFileIndex', r'\b(?:AdjustFormIDFileIndex|FUN_140131fa0)\s*\(', False),
    ('calls-addcompileindex', 'src', 'calls 0x1549F0 TESForm::AddCompileIndex', r'\b(?:AddCompileIndex|FUN_1401549f0)\s*\(', False),
    ('calls-getindexfile', 'src', 'calls 0x12F980 TESFile::GetIndexFile', r'\b(?:GetIndexFile|FUN_14012f980)\s*\(', False),
]
COMPILED = {p[0]: re.compile(p[3]) for p in PATTERNS if p[3]}
TESFILE_NAMES = r'cCompileIndex|sSmallFileCompileIndex|GetCompileIndex|GetSmallFileCompileIndex|SetCompileIndex|SetSmallCompileIndex'
RAW = {
    'tesfile-index': re.compile(r'\+\s*0x37[02]\b|\b(?:' + TESFILE_NAMES + r')\b'),
    'files-array': re.compile(r'\+\s*0x[fF][cC]0\b|\bCompiledFileCollection\b'),
    'small-files-array': re.compile(r'\+\s*0x[fF][dD]8\b'),
}

# Library code linked into the game: it never handles form IDs, but shifts and masks by 24 for colours, hashes and
# byte order. Matched on the decomp's own symbol (namespaces of Scaleform, Havok, Havok Script/Lua, zlib, LibTomCrypt,
# expat, DirectXTex, nvapi, libpng, PCRE) or its folder (src/vs2005-2010, src/third_party).
LIBRARY_SYMBOL = re.compile(r'Scaleform|@hk|^\?\??\$?hk|hkbInternal|hks@|lua_|^\?lua|DirectX@|@DirectX|nvapi|NvAPI|png_|pcre|'
                            r'rijndael|LTC|tomcrypt|symmetric_key|^\??(?:deflate|inflate|crc32|adler32|_tr_|zcalloc|zcfree|compress|uncompress)|'
                            r'^\?(?:scan_tree|send_tree|build_tree|gen_bitlen|gen_codes|compress_block|inflate_\w+|crc32_\w+|longest_match|fill_window|'
                            r'deflate_\w+|updatewindow|syncsearch|bi_\w+|init_block|pqdownheap)@|'
                            r'^\?(?:XML_|big2_|little2_|normal_|unknown_toUtf|utf8_toUtf|latin1_|ascii_)|XmlInit|XmlParse|Json@', re.I)
LIBRARY_PATH = re.compile(r'src[\\/](?:vs20\d\d|third_party)[\\/]')

def is_library(symbol, path):
    return bool(LIBRARY_SYMBOL.search(symbol) or LIBRARY_PATH.search(path))

def uses(code, name):
    """Uses of a member name beyond its declaration."""
    return max(0, len(re.findall(r'\b' + re.escape(name) + r'\b', code)) - 1)

def scan(text):
    code = strip_code(text)
    hits = collections.Counter()
    for pid, rx in COMPILED.items():
        if pid == 'form-id-field':
            # a declaration of the field is not a use
            n = len(rx.findall(code)) - len(re.findall(r'\b(?:unsigned int|uint32_t|unsigned|int|UInt32)\s+(?:' + NAMED_FORM_ID + r')\s*;', code))
            if n > 0: hits[pid] = n
            continue
        n = len(rx.findall(code))
        if pid.startswith('calls-'):
            # declarations and definitions ("void TESFile::AdjustFormIDFileIndex(") are not calls
            n -= len(re.findall(r'(?:\b(?:void|bool|int|unsigned|uint32_t|UInt32|char|auto)\b[\s\*&]*|\bextern\s+"C"\s+\w+\s+)[\w:]*' + rx.pattern.split(r'\b', 1)[1], code))
        if n > 0: hits[pid] = n
    for pid, rx in RAW.items():
        n = len(rx.findall(code))
        if n: hits[pid] += n
    for struct, member, off in members_at(text):
        if FILE_STRUCT.search(struct) and off in (0x370, 0x372) and not re.fullmatch(TESFILE_NAMES, member):
            n = uses(code, member)
            if n: hits['tesfile-index'] += n
        if HANDLER_STRUCT.search(struct) and off in (0xFC0, 0xFD8):
            n = uses(code, member)
            if n: hits['files-array' if off == 0xFC0 else 'small-files-array'] += n
    return hits

def report(results, listed, total_scanned, root, library=frozenset()):
    lines = ['# W measurement over the f4_decomp source (docs/atlas/RESEARCH_TASKS_W.md, RL-0045)',
             f'# Source: {root}; functions scanned: {total_scanned}; listed in build/units: {len(listed)}',
             '# Patterns are source equivalents of the FERS ones, matched after comments and strings are removed.', '',
             '# "Engine" excludes library code (Scaleform, Havok, Lua, zlib, crypto, expat, DirectXTex, ...); see LIBRARY_SYMBOL.',
             f'# Library functions with a hit: {sum(1 for a in results if a in library)}', '',
             'Task\tPattern\tEngine functions\tEngine sites\tAll functions\tAll sites\tDescription']
    for pid, task, desc, _, _ in PATTERNS:
        fs = [a for a, h in results.items() if pid in h]
        es = [a for a in fs if a not in library]
        lines.append(f'{task}\t{pid}\t{len(es)}\t{sum(results[a][pid] for a in es)}\t{len(fs)}\t{sum(results[a][pid] for a in fs)}\t{desc}')
    idp = [p[0] for p in PATTERNS if p[4]]
    cands = sorted((a for a, h in results.items() if a not in library and sum(1 for p in idp if p in h) >= 2),
                   key=lambda a: (-sum(1 for p in idp if p in results[a]), a))
    lines += ['', f'# ID-handler candidates, engine only (2+ distinct ID patterns): {len(cands)}', 'Function\tName\tID patterns\tPatterns']
    for a in cands:
        h = results[a]
        lines.append(f'{a:#x}\t{listed.get(a, ("?",))[0]}\t{sum(1 for p in idp if p in h)}\t' + ' '.join(f'{p} x{h[p]}' for p in sorted(h)))
    lines += ['', '# All functions with a hit', 'Function\tLibrary\tPatterns']
    for a in sorted(results):
        lines.append(f'{a:#x}\t{"yes" if a in library else "no"}\t' + ' '.join(f'{p} x{results[a][p]}' for p in sorted(results[a])))
    return '\n'.join(lines) + '\n', cands

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('decomp'); ap.add_argument('out')
    ap.add_argument('--samples', type=int, default=0, help='context lines for N random hits per W-1/W-2 pattern')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--sample-out')
    a = ap.parse_args()
    funcs = split_functions(a.decomp)
    listed = listed_functions(a.decomp)
    results = {}
    for addr, (_, text) in funcs.items():
        h = scan(text)
        if h: results[addr] = h
    library = frozenset(x for x in results if is_library(listed.get(x, ('',))[0], funcs[x][0]))
    text, cands = report(results, listed, len(funcs), a.decomp, library)
    open(a.out, 'w').write(text)
    print(text.split('\n# All functions')[0].split('\n# ID-handler')[0])
    print(f'ID-handler candidates: {len(cands)}')
    if a.samples and a.sample_out:
        rng = random.Random(a.seed)
        with open(a.sample_out, 'w') as s:
            for pid in ['shr-24', 'shl-24', 'local-mask', 'index-mask']:
                rx = COMPILED[pid]
                pool = sorted(x for x, h in results.items() if pid in h and x not in library)
                for addr in rng.sample(pool, min(a.samples, len(pool))):
                    code = strip_code(funcs[addr][1]).split('\n')
                    for i, line in enumerate(code):
                        if rx.search(line):
                            s.write(f'{pid}\t{addr:#x}\t{listed.get(addr, ("?",))[0][:80]}\t' +
                                    ' / '.join(l.strip() for l in code[max(0, i - 1):i + 2] if l.strip())[:400] + '\n')
                            break
            s.write('# candidates\n')
            for addr in rng.sample(cands, min(a.samples, len(cands))):
                s.write(f'cand\t{addr:#x}\t{listed.get(addr, ("?",))[0][:100]}\t{dict(results[addr])}\n')

if __name__ == '__main__':
    main()
