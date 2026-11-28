# FERS and Project Atlas

Project Atlas (this repository: `docs/atlas/`, `atlas/`) investigates the engine's plugin
indexing limits: 254 full and 4,096 light plugins under the documented model. FERS is its executable-analysis tool.
Every remaining FERS phase is chosen to answer an Atlas Phase 1 research question with evidence.

## How FERS output becomes Atlas evidence

Atlas keeps an address database per exact runtime version (`atlas/data/addresses/1.10.163.0.tsv`) with a status ladder:

| Status | Meaning | Who raises it |
|---|---|---|
| documented | stated by a secondary source (F4SE, CommonLibF4, Address Library) | research |
| located | confirmed to exist in this exact executable | **FERS** (profile SHA-256 recorded) |
| verified | behaviour observed at runtime on a disposable install | x64dbg / Atlas diagnostics |

Atlas code refuses to hook anything that is not `verified`, so FERS is the gate from "someone said so" to "it is in the binary".

## Re-planned phases

| Phase | Deliverable | Atlas questions it serves |
|---|---|---|
| **5 Atlas research support** ✅ | Import an Atlas address TSV and check each entry against the profile (function or data at that RVA, signature shape, callers), reporting `located` evidence. **FormID pattern finder:** instructions and functions that manipulate plugin-index bits (`SHR …,0x18`, `AND …,0xFFFFFF`, comparisons with `0xFD/0xFE/0xFF`, `0xFE000000`, `SHR …,0xC` with `AND …,0xFFF`) and accesses to the documented `TESFile`/`TESDataHandler` offsets (`+0x370`, `+0x372`, `+0xFB0`, `+0xFC0`, `+0xFD8`, `+0xFF0`). (Delivered as the dedicated *FormID / plugin-index patterns* tab rather than subsystem rules, so instruction-level evidence stays separate from the string/import/RTTI classification.) | R1 registration, R2 index exhaustion, R3 load-time translation, R5 runtime IDs |
| **6 Findings export** ✅ | Atlas `FUNCTION_DATABASE.md` records (identifier, runtime, RVA, signature, calling convention, parameters, return, structures, callers, callees, verification method, confidence) and address TSV rows from FERS notes; byte signatures for verified functions | rule 10 record keeping; the hook manager's install-time check |
| **7 Hook-site research** ✅ | prologue analysis, relocatable byte counts, side effects at candidate sites | A3 traced diagnostics |
| later | Old Gen / Next Gen comparison | secondary target only |

## What already helps today (Phases 1–4)

- **Strings:** Cross References → String text `plugins.txt`, `.esl`, `.esm`, `TES4` lead to plugin-loading code (R1).
- **Data refs:** References to the documented `TESDataHandler` singleton (`0x058CF080` + image base) show who reads the file arrays.
- **Instruction search:** `byte ptr [` + `0x370]` finds code touching `TESFile::compileIndex`; the regex `^SHR E[A-Z]{2},0x18$` finds high-byte extraction.
- **Call paths:** from a plugin-loading function to the form lookup (`0x00152C90` + image base, once located).
- **Engine Systems → Plugin Management** and **Save Systems** lists, with evidence.

Record findings in FERS notes with status *Hypothesis* or *Confirmed*. Phase 6 exports them in the Atlas formats.
