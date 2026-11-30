#!/usr/bin/env bash
# Runs FERS_Export.py (Jython) and FERS_Export.java on the same analysed program and requires identical output.
# Usage: run.sh <analyzeHeadless> <executable>     (Ghidra 11.x: Jython is still bundled there)
set -euo pipefail
headless="$1"; exe="$2"
scripts="$(cd "$(dirname "$0")/../../../GhidraScripts" && pwd)"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
mkdir -p "$work/proj"

"$headless" "$work/proj" P -import "$exe" -scriptPath "$scripts" \
    -postScript FERS_Export.py "$work/py" decompile=1 decompile_timeout=30 \
    -postScript FERS_Export.java "$work/java" decompile=1 decompile_timeout=30 > "$work/ghidra.out" 2>&1 \
  || { tail -40 "$work/ghidra.out"; exit 1; }
"$headless" "$work/proj" P -process "$(basename "$exe")" -noanalysis -readOnly -scriptPath "$scripts" \
    -postScript FERS_DecompileOne.py 1400010a0 "$work/one_py.json" 60 \
    -postScript FERS_DecompileOne.java 1400010a0 "$work/one_java.json" 60 >> "$work/ghidra.out" 2>&1 \
  || { tail -40 "$work/ghidra.out"; exit 1; }

status=0
for f in functions.jsonl vtables.jsonl FunctionDatabase.csv FunctionCalls.csv; do
  if cmp -s "$work/py/$f" "$work/java/$f"; then echo "identical: $f ($(wc -l < "$work/py/$f") lines)"
  else echo "DIFFERENT: $f"; diff <(head -c 3000 "$work/py/$f") <(head -c 3000 "$work/java/$f") | head -20; status=1; fi
done
# metadata.json and the single-function result: compared as parsed JSON. Jython's json module (Python 2.7) writes
# ", " before newlines with indent=2 and unordered dict keys; the Java port writes what Python 3 / PyGhidra writes.
same_json() { python3 -I - "$1" "$2" <<'PY'
import json, sys
a, b = (json.load(open(p)) for p in sys.argv[1:3])
for d in (a, b): d.pop("exported_utc", None); d.pop("export_seconds", None)
sys.exit(0 if a == b else 1)
PY
}
for pair in "py/metadata.json java/metadata.json" "one_py.json one_java.json"; do
  set -- $pair
  if same_json "$work/$1" "$work/$2"; then echo "equivalent JSON: $1 = $2 (time fields excluded)"
  else echo "DIFFERENT: $1 vs $2"; status=1; fi
done
exit $status
