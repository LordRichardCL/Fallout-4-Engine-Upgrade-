# Phase 1 scope and validation checklist

## Included
- WPF desktop shell
- executable selection
- SHA-256 fingerprint
- Ghidra headless process launch
- Ghidra post-analysis export script
- pseudocode and assembly export
- function and direct-call CSV/JSON reports
- isolated output workspace

## Not yet included
- in-app pseudocode editor/viewer
- interactive call graph
- cross-version function matching
- automatic subsystem classification
- hook generation or injection
- runtime tracing

## Validation before relying on results
1. Build with .NET 8 on Windows.
2. Launch Ghidra manually once to complete first-run setup.
3. Run FERS against a small test PE first.
4. Confirm generated `FunctionDatabase.csv`, `FunctionCalls.csv`, and `analysis.json`.
5. Compare a few function addresses against Ghidra's GUI.
6. Test against a copy of Fallout4.exe and record the SHA-256.
7. Keep each executable build in its own project/profile.

## Known compatibility note
Ghidra's Python scripting runtime and Java APIs vary by release. This script uses the standard Ghidra Jython API and may need adjustment for a particular Ghidra version. Treat a successful Ghidra process exit and the presence of report files as necessary, but not sufficient, validation.
