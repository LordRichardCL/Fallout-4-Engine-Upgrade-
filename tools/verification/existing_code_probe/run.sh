#!/usr/bin/env bash
# Reproduces the findings about the original aSWMultiplexer scanner and csvbuilder in
# docs/atlas/REPOSITORY_ASSESSMENT.md. Compiles the repository's OWN, UNMODIFIED code (scanner.cpp and
# AnalyzePluginRecords from build_csv.cpp) on Linux/macOS with shims only for Windows/F4SE plumbing,
# then runs it and LOOT's esplugin parser on the same probe plugins.
# Requirements: g++ (C++20), zlib headers, python3; cargo for the esplugin cross-check (optional).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
LEGACY="$REPO/legacy/aSWMultiplexer"
WORK="${WORK:-$(mktemp -d)}"
mkdir -p "$WORK/src"
cp "$LEGACY/Plugin/aSWMultiplexer/"{scanner.cpp,scanner.hpp,mapping.hpp,records.hpp,log.hpp,diagnostics.h} "$WORK/src/"
cp "$HERE/shim/pch.h" "$HERE/harness.cpp" "$WORK/src/"
# Verbatim extract of PluginAnalysis + AnalyzePluginRecords (struct definition and function body).
awk '/^struct PluginAnalysis \{/,/^\};/' "$LEGACY/CSVBuilder/csvbuilder/build_csv.cpp" > "$WORK/src/analyze_extract.inc"
awk '/^#pragma pack\(push, 1\)/,/^PluginCategory DeterminePrimaryCategory/' "$LEGACY/CSVBuilder/csvbuilder/build_csv.cpp" \
  | sed '$d' >> "$WORK/src/analyze_extract.inc"
g++ -std=c++20 -O0 -I"$WORK/src" -o "$WORK/harness" "$WORK/src/harness.cpp" "$WORK/src/scanner.cpp" -lz
python3 "$HERE/make_probes.py" "$WORK/game"
cp "$LEGACY/Dummy Slots/Dummy_Weapons_01.esp" "$WORK/game/Data/Empty.esp"
for p in AtlasProbe.esp Empty.esp Flag0x200.esp Flag0x2.esp; do
  echo "=== $p"
  FERS_GAME_DIR="$WORK/game" "$WORK/harness" "$p"
done
if command -v cargo >/dev/null; then
  (cd "$HERE/espcheck" && cargo build -q --release)
  for p in AtlasProbe.esp Flag0x200.esp Flag0x2.esp; do
    echo "=== esplugin: $p"; "$HERE/espcheck/target/release/espcheck" "$WORK/game/Data/$p"
  done
fi
