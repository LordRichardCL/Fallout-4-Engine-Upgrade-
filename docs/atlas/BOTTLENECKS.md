# Project Atlas — Potential Plugin Indexing Bottlenecks

Phase 0, task 5. Each entry is a **hypothesis about where the engine or the ecosystem assumes the 8-bit / 254-plugin model**.
Each is labelled: STRONG HYPOTHESIS (two or more independent sources), UNVERIFIED (one source or inference), UNKNOWN.
Nothing here has been confirmed in the 1.10.163 executable yet. Each entry names the experiment that would confirm or refute it.

## Baseline (to be confirmed before any experiment)

The documented model gives **254 full plugins** (`0x00–0xFD`; `0xFE` = light, `0xFF` = runtime) and **4,096 light plugins** with 4,096 records each (see `STRUCTURE_DATABASE.md` FID-001..003).
The Atlas Phase 4 target of "257 full plugins" is therefore 3 above the documented baseline, not 1. `atlas-inspect loadorder` already projects this.

## Engine

| # | Bottleneck | Where | Label | How to confirm |
|---|---|---|---|---|
| B1 | **FormID high byte is the runtime plugin index** (8 bits) | every FormID | STRONG HYPOTHESIS | FERS: functions extracting `formID >> 24`; runtime: Atlas.Diagnostics `FormIdConstruction` |
| B2 | **`TESFile::compileIndex` is `uint8`** | `TESFile +0x370` | STRONG HYPOTHESIS | FERS: all reads/writes of `+0x370` and their operand widths |
| B3 | Sentinels `0xFE` (light) and `0xFF` (runtime / inactive) share the index namespace | FormID encoding, `TESFile` | STRONG HYPOTHESIS | FERS: comparisons against `0xFE`/`0xFF` near uses of B1/B2 |
| B4 | **Global form map keyed by `uint32` FormID** | `BSTHashMap<uint32, TESForm*>` | UNVERIFIED (CommonLibF4 only) | FERS: insert/lookup functions, key width |
| B5 | `TESForm::formID` is `uint32` in every form object | `TESForm +0x14` | UNVERIFIED (CommonLibF4 only) | FERS: struct usage; size checks on form constructors |
| B6 | Load-time translation of file FormIDs (master index → runtime index) | unknown function(s); possibly `formMapping` | UNKNOWN | FERS: Atlas Phase 1 plugin-loading investigation |
| B7 | Light local IDs are 12 bits (4,096 records per light plugin) | FormID encoding | STRONG HYPOTHESIS | FERS + light plugin with more than 0xFFF records (expected to fail validation) |
| B8 | Save games store FormIDs as 32-bit values plus a plugin table with 8-bit (full) / 12-bit (light) indices | save format | **PARTLY CONFIRMED** (RL-0021): plugin table = uint32 size, **uint8 full count** + names, uint16 light count + names. FormID storage still unknown | `atlas-inspect savescan`; next: FormID storage |
| B9 | Papyrus VM handles embed the 32-bit FormID; natives take `uint32` | VM | STRONG HYPOTHESIS (64-bit handle width, F4SE masks bits 24–31) | FERS RTTI on `BSScript` + runtime diagnostics |
| B10 | Runtime (`0xFF`) form ID allocator width and reuse | unknown | UNKNOWN | FERS + long-session diagnostics |
| B11 | Lookup caches keyed on FormID (e.g. per-cell reference maps) | unknown | UNKNOWN | FERS xrefs to the B4 lookup |

## Ecosystem (outside the executable)

| # | Bottleneck | Label | Evidence |
|---|---|---|---|
| E1 | **F4SE co-save format**: new co-saves (`PLGN`) have a `UInt16` count but key each plugin by its **8-bit index byte** (`+0x370`), last entry wins, and leave out files whose byte is `0xFF`; the `UInt8` count is only in the deprecated `MODS` reader (RL-0043); a missing plugin resolves to `0xFF`; `ResolveFormId`/`ResolveHandle` compose an 8-bit index | CONFIRMED (source) | F4SE v0.6.23 `InternalSerialization.cpp` (`SavePluginsList`, `LoadPluginList`; `UInt8 numSavedMods` in `LoadModList`), `Serialization.cpp:277-333` |
| E2 | F4SE plugin API exposes `UInt8 GetLoadedModIndex` and `UInt16 GetLoadedLightModIndex` | CONFIRMED (source) | F4SE `GameData.h:302-305` |
| E3 | CommonLibF4 types `compileIndex` as `uint8_t`; every CommonLib-based plugin inherits it | CONFIRMED (source) | CL `TESFile.h:81,130` |
| E4 | xEdit, Creation Kit, LOOT/libloadorder and mod managers assume ≤ 254 full / 4,096 light | UNVERIFIED | needs tool-by-tool testing (`COMPATIBILITY.md`) |
| E5 | Plugins that hard-code another plugin's FormIDs (F4SE DLLs, Papyrus `Game.GetFormFromFile`) | UNVERIFIED (the original repo's `identity.cpp` already scans DLLs for plugin names) | Atlas.Diagnostics + DLL string scan |

## Implications for the design (hypotheses, not decisions)

- Any scheme that gives a 255th full plugin a distinct identity must either:
  - keep the engine-visible 32-bit FormID (a translation layer, with every boundary in B1–B11 covered); or
  - widen B2/B4/B5, which touches every form and every save.

  The second is almost certainly not feasible without a large set of verified patches.
- E1–E3 mean even a perfect engine-side extension breaks existing F4SE plugins that persist FormIDs, unless Atlas provides a compatibility shim at the F4SE serialization boundary.
