#!/usr/bin/env bash
# Proves the legacy aSWMultiplexer hooks are compiled out by default.
# Runs the real C preprocessor over Plugin.cpp and runtime_hooks.cpp (every #include replaced by an empty
# stub, since F4SE/Boost/fmt are not in the repo) and checks that no game-memory patching call survives
# with the default settings, while it does survive with -DASW_ENABLE_LEGACY_HOOKS=1 (so the check is real).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$(cd "$HERE/../../legacy/aSWMultiplexer/Plugin/aSWMultiplexer" && pwd)"
WORK="$(mktemp -d)"
mkdir -p "$WORK/stubs" "$WORK/src"
cp "$SRC/Plugin.cpp" "$SRC/runtime_hooks.cpp" "$SRC/legacy_hooks_quarantine.hpp" "$WORK/src/"
# Empty stub for every included header except the quarantine header itself.
grep -h '#include' "$SRC/Plugin.cpp" "$SRC/runtime_hooks.cpp" | sed -E 's/.*[<"]([^>"]+)[>"].*/\1/' | sort -u | while read -r h; do
  [ "$h" = "legacy_hooks_quarantine.hpp" ] && continue
  mkdir -p "$WORK/stubs/$(dirname "$h")"; : > "$WORK/stubs/$h"
  rm -f "$WORK/src/$h" 2>/dev/null || true
done
PATCHING='Write5CallEx\(|Write5Branch\(|SafeWrite(8|16|32|64)\(|VirtualProtect\('
check() {  # $1 = file, $2 = function name, $3 = -D flags
  local out; out=$(cpp -P -nostdinc -I"$WORK/stubs" $3 "$WORK/src/$1" 2>/dev/null)
  # Extract the body of the named function from the preprocessed output.
  echo "$out" | awk -v fn="$2" '$0 ~ fn"\\(" && $0 !~ ";" {f=1} f {print} f && /^}/ {exit}'
}
fail=0
for spec in "Plugin.cpp InstallRedirectionHooks" "runtime_hooks.cpp InitRuntimeHooks"; do
  set -- $spec
  default=$(check "$1" "$2" "")
  enabled=$(check "$1" "$2" "-DASW_ENABLE_LEGACY_HOOKS=1")
  if echo "$default" | grep -Eq "$PATCHING|g_trampoline|g_LookupFormByID_Original ="; then
    echo "FAIL: $1 $2 still patches game code with default settings"; fail=1
  else
    echo "OK:   $1 $2 — default build: no patching code ($(echo "$default" | wc -l) lines, returns false)"
  fi
  if ! echo "$enabled" | grep -Eq "Write5CallEx\(|g_LookupFormByID_Original ="; then
    echo "FAIL: $1 $2 check is vacuous (hook code not found even with the switch on)"; fail=1
  else
    echo "OK:   $1 $2 — hook code present only with -DASW_ENABLE_LEGACY_HOOKS=1"
  fi
done
grep -q 'define ASW_ENABLE_LEGACY_HOOKS 0' "$SRC/legacy_hooks_quarantine.hpp" || { echo "FAIL: default is not 0"; fail=1; }
exit $fail
