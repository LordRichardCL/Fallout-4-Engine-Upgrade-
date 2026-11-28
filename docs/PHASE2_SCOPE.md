# Phase 2 scope and validation checklist

## Included
- Function database (SQLite, one per executable build) with full-text pseudocode index.
- Function Explorer: search by name / research name / tags / VA / RVA / contained address; pseudocode full-text search; filters; sorting.
- Decompiler viewer (Ghidra pseudocode, C++ highlighting, find) and assembly viewer (address, bytes, instruction).
- Function inspector: addresses, RVA, size, range, section, calling convention, return type, parameters and storage,
  name/signature provenance, thunk target, stack frame, reference counts.
- Incoming and outgoing calls per call site, including unresolved indirect calls and tail calls.
- Cross-navigation: double-click names/addresses in code, call-list navigation, back/forward history, go-to box.
- Persistent annotations keyed by entry address (research name, status, tags, comment, notes); survive re-import.
- Rule-based confidence level with reasons.
- On-demand single-function re-decompile in Ghidra (read-only against the project).
- Phase 1 rework: read-only hash-verified working copy, PE/version identification, user-registered known-builds catalogue,
  SteamStub warning, cancellation, buffered log, automatic import after analysis.
- Export script v2 (`functions.jsonl` + `metadata.json`), compatible with Jython and PyGhidra.
- Unit tests, an end-to-end test against real Ghidra, and Windows CI.

## Not yet included (later phases)
- Call graph visualisation (Phase 3).
- Data cross-references and subsystem classification (Phase 4).
- Old Gen / Next Gen comparison (Phase 5).
- Hook research and signatures (Phase 6).
- C++/JSON/CSV/documentation export from the database (Phase 7).

## What was verified before release
- Both Ghidra scripts ran in Ghidra 11.4.2 headless under **Jython 2.7** and **PyGhidra (Python 3.13)**. Their output was byte-identical.
- The export was checked against the ground truth of `tests/TestTarget` (names, entry addresses, direct calls,
  function-pointer tail call, decompiled pseudocode).
- The end-to-end test passed against real Ghidra: identify → read-only copy → analyse → export → import → search →
  calls → single-function re-decompile → index update, and the original file was unchanged.
- The full solution, including the WPF app and XAML, builds with no warnings. The assembly highlighting regexes and resource
  embedding were checked separately.

## Not verified
- The WPF interface has not been run interactively. It compiles, and CI builds it on Windows, but the first run on your
  machine is its first real run. Report anything that looks wrong.
- Fallout4.exe itself has not been analysed by the author of this release (no copy available). Analysis time, database size
  and SteamStub status on your executable are unknown until you run it.

## Validation before relying on results
1. Build and run the unit tests on Windows (`dotnet test`).
2. Build `tests/TestTarget/fers_test_target.exe` and analyse it in the app. Confirm `register_archive` (or `FUN_140001050`
   when the PDB isn't present) at `0x140001050` is called by `main` (`0x1400010B0`).
3. Analyse a **copy** of Fallout4.exe with decompilation off, check function counts and spot-check addresses against the Ghidra GUI.
4. Register the build's SHA-256 once confirmed.
5. Enable decompilation (or re-decompile selectively) for the areas you are researching.
