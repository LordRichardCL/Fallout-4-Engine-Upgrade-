# Changelog

## 0.2.0: Phase 2 (function database and decompiler viewer)
- New Function Explorer with decompiler, assembly, calls, inspector and notes tabs; full-text pseudocode search;
  cross-navigation with history; on-demand single-function re-decompile.
- New per-build SQLite function database; annotations survive re-import.
- Analysis now runs against a hash-verified read-only copy inside the workspace (the original is never handed to Ghidra).
- Build identification from PE version resource plus a user-registered known-builds catalogue; SteamStub warning.
- Export script v2: RVA-ready addresses, parameters, provenance, call sites (indirect and tail calls), memory blocks;
  `metadata.json` completion marker; optional per-function files; Jython and PyGhidra compatible.
- Solution split into FERS.Core (testable library) and FERS.App (WPF); unit + end-to-end tests; Windows CI.

## 0.1.0: Phase 1
- WPF shell, executable selection with SHA-256, Ghidra headless launch, CSV/JSON/pseudocode/assembly export.
