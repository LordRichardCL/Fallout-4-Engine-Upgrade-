#!/usr/bin/env python3
"""Callers of engine functions in the f4_decomp source (RL-0046).

For each target address, lists the functions that call or reference it, using the decomp's
build/units tables (every name a unit refers to, with its address). A name decorated with a
function's own namespace (f4m_<address>) belongs to that function; any other name is matched
in the source of the unit's functions. Direct references only: calls through pointers or
vtables are not seen. Read-only; prints addresses and the decomp's names only.

Usage: callers.py <f4_decomp clone> <address> [<address> ...]
"""
import glob, json, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import w_source_census as w

def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    root = sys.argv[1]
    targets = {int(x, 16) for x in sys.argv[2:]}
    funcs = w.split_functions(root)
    listed = w.listed_functions(root)
    found = {t: set() for t in targets}
    for p in sorted(glob.glob(os.path.join(root, 'build', 'units', '*.json'))):
        for u in json.load(open(p))['units']:
            fns = [int(f['address'], 16) for f in u['functions']]
            for sym, addr in u['symbols'].items():
                try:
                    a = int(addr, 16) if isinstance(addr, str) else int(addr)
                except (TypeError, ValueError):
                    continue
                if a not in targets:
                    continue
                m = re.search(r'f4m_([0-9a-f]{9})', sym)
                if m and int(m.group(1), 16) in fns and int(m.group(1), 16) != a:
                    found[a].add((int(m.group(1), 16), 'symbol'))
                    continue
                named = re.search(r'\w+', sym.replace('??$', ''))   # templates (??$Name@...) and operators too
                if not named:
                    continue
                base = named.group(0)
                for fa in fns:
                    if fa != a and re.search(r'\b' + re.escape(base) + r'\b', w.strip_code(funcs.get(fa, ('', ''))[1])):
                        found[a].add((fa, 'name'))
    for t in sorted(targets):
        print(f'== {t:#x} {listed.get(t, ("?",))[0][:90]}: {len(found[t])} callers')
        for c, how in sorted(found[t]):
            print(f'   {c:#x} [{how}] {listed.get(c, ("?",))[0][:110]}')

if __name__ == '__main__':
    main()
