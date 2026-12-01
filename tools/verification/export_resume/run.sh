#!/usr/bin/env bash
# Resumable export: an export interrupted part-way (stop_after) and then resumed must produce exactly the same
# files as an uninterrupted export of the same saved analysis. Also checks that a checkpoint is NOT used with a
# different resume_key. Usage: run.sh <analyzeHeadless> <executable>
set -euo pipefail
headless="$1"; exe="$2"
scripts="$(cd "$(dirname "$0")/../../../GhidraScripts" && pwd)"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
mkdir -p "$work/proj"
name="$(basename "$exe")"
run() { "$headless" "$work/proj" P "$@" >> "$work/ghidra.out" 2>&1 || { tail -40 "$work/ghidra.out"; exit 1; }; }
export_saved() { run -process "$name" -noanalysis -readOnly -scriptPath "$scripts" -postScript FERS_Export.java "$@"; }

run -import "$exe" -overwrite
export_saved "$work/full" decompile=1 decompile_timeout=30 resume_key=K1
export_saved "$work/resumed" decompile=1 decompile_timeout=30 resume_key=K1 stop_after=150 || true
test ! -f "$work/resumed/metadata.json" || { echo "FAIL: interrupted export wrote metadata.json"; exit 1; }
test -f "$work/resumed/export_checkpoint.txt" || { echo "FAIL: no checkpoint after interruption"; exit 1; }
grep -q "stopped after 150 functions" "$work/ghidra.out" || { echo "FAIL: interruption not reached"; exit 1; }
export_saved "$work/resumed" decompile=1 decompile_timeout=30 resume_key=K1
grep -q "resuming export after 150 functions" "$work/ghidra.out" || { echo "FAIL: did not resume"; exit 1; }
test ! -f "$work/resumed/export_checkpoint.txt" || { echo "FAIL: checkpoint left after completion"; exit 1; }

status=0
for f in functions.jsonl vtables.jsonl FunctionDatabase.csv FunctionCalls.csv; do
  if cmp -s "$work/full/$f" "$work/resumed/$f"; then echo "identical after resume: $f ($(wc -l < "$work/full/$f") lines)"
  else echo "DIFFERENT after resume: $f"; status=1; fi
done
python3 -I - "$work/full/metadata.json" "$work/resumed/metadata.json" <<'PY' || status=1
import json, sys
a, b = (json.load(open(p)) for p in sys.argv[1:3])
for d in (a, b): d.pop("exported_utc"); d.pop("export_seconds")
print("metadata (incl. stats) equal after resume" if a == b else "DIFFERENT metadata after resume")
sys.exit(0 if a == b else 1)
PY

# A checkpoint from another saved analysis (different resume_key) must be ignored.
export_saved "$work/other" decompile=0 resume_key=K1 stop_after=100 || true
export_saved "$work/other" decompile=0 resume_key=K2
if grep -q "resuming export after 100" "$work/ghidra.out"; then echo "FAIL: resumed across analyses"; status=1
else echo "checkpoint of another analysis ignored"; fi
cmp -s <(wc -l < "$work/other/functions.jsonl") <(wc -l < "$work/full/functions.jsonl") || { echo "FAIL: fresh export incomplete"; status=1; }
exit $status
