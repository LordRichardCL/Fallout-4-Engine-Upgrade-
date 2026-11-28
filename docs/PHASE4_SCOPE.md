# Phase 4 scope and validation notes

## Included
- **Export format 4**:
  - data references per function: strings with text, reads, writes, address-taken data, function pointers taken in code;
  - pointer sources: data tables that point at a function, with exception/unwind tables filtered out;
  - `vtables.jsonl` from RTTI labels;
  - import call names kept.
- **Cross References view**: references to any address or function (calls, data, function pointers, data tables, vtable slots),
  referenced-string search, imported-API list with call sites. Navigation to the Function Explorer and Assembly Explorer.
- **Function Explorer References tab**: subsystem evidence, vtable slots, data references (double-click a reference to see who else uses that address).
- **Engine Systems view**: eight subsystems with per-level counts, members with scores, an evidence list per function, editable rules and re-classification.
- **Classifier**: weighted, capped evidence from your tags, RTTI classes, imported APIs and strings. One-hop, labelled call-graph inference only for functions with no direct evidence.
- **Database upgrade in place**: Phase 2/3 databases open without errors; the new data appears after a re-analysis.

## Verified before release
- Export v4 ran in Ghidra 11.4.2 under Jython and PyGhidra (Python 3.13) with byte-identical output.
- Ground truth in `tests/TestTarget` (extended in `main` only, so earlier test addresses are unchanged):
  - the string literals and the global read/write;
  - `KERNEL32.DLL::HeapAlloc`/`HeapFree` calls;
  - a function-pointer table that a test-only Ghidra script labels `BSResource::ArchiveHandler::vftable` to stand in for MSVC RTTI. The test program is C, so real RTTI does not exist there.
- The end-to-end test against real Ghidra checks import references, string references, global writes and classification on a stripped binary.
- 113 tests pass. The classifier tests cover strings, imports winning over strings, RTTI class evidence, no classification without evidence,
  strong user tags, one-hop non-chained inference, re-import clearing stale results, custom rules and precise errors for bad patterns.

## Not verified
- Real MSVC RTTI on Fallout4.exe: the vtable reader handles Ghidra's `ClassName::vftable` labels, but it has only been exercised with a simulated label.
- How well the default indicators separate Fallout 4's subsystems in practice. They are heuristics meant to be refined against real results.
- As before, the WPF interface compiles (and is built by CI on Windows) but has not been run interactively by the author.

## Known limitations
- Only references Ghidra resolved statically are visible. Addresses computed at runtime or loaded through pointers are not.
- Pointer sources are capped at 500 per function and string values at 300 characters.
- The vtable-slot join assumes 8-byte pointers (x64), which is correct for both Fallout 4 builds.
