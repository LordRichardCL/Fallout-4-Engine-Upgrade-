# Project Atlas — Structure Database

Runtime: **1.10.163.0 (Old Gen)** unless stated. Nothing here is VERIFIED against the executable yet.
An entry moves up the ladder below only with recorded evidence (see `RESEARCH_LOG.md`).

**Status ladder:** `unknown` → `documented` (one secondary source) → `corroborated` (two or more independent secondary sources) → `located` (confirmed in the 1.10.163 binary by FERS/static analysis) → `verified` (behaviour observed at runtime).

**Sources:**
- **F4SE**: ianpatt/f4se tag `v0.6.23`.
- **CL**: Ryan-rsm-McKenzie/CommonLibF4 at `67173f8` (2025-11-14).
- **esplugin**: LOOT's parser, crate 6.1.4 (file format only).

Offsets are hexadecimal, relative to the start of the object.

---

## 1. FormID layouts

| ID | Item | Layout | Status | Sources |
|---|---|---|---|---|
| FID-001 | Full-plugin FormID | `index:8 \| local:24`; index `0x00–0xFD` | corroborated | F4SE `GameData.h` `ModInfo::GetFormID`; CL `TESFile.h:130` (`compileIndex` is `uint8_t`) |
| FID-002 | Light-plugin FormID | `0xFE \| lightIndex:12 \| local:12` | corroborated | F4SE `ModInfo::GetFormID`, `Serialization.cpp:287-290`; CL `TESFile.h:131` (`smallFileCompileIndex` is `uint16_t`) |
| FID-003 | Runtime/dynamic FormID | high byte `0xFF` | documented | F4SE `Serialization.cpp:281-285` (`ResolveFormId` passes `0xFF` through unchanged) |
| FID-004 | FormID **inside a plugin file** | high byte = index into the file's own `MAST` list; `== masterCount` means "this file" | corroborated | esplugin (override counting on the Atlas probe); F4SE/xEdit conventions; `atlas/formid` `TranslateFileFormId` |
| FID-005 | Partial index (F4SE notation) | full index, or `0xFE000 \| lightIndex` | documented | F4SE `ModInfo::GetPartialIndex` |
| FID-006 | Papyrus VM object handle | 64-bit; the FormID is in the low 32 bits. F4SE remaps bits 24–31 (or the light bits) on load. The meaning of the upper 32 bits is **unknown** (form type? reference flags?) | documented (width), unknown (upper bits) | CL `BSScript.h:711-728` (`std::uint64_t a_objHandle`); F4SE `Serialization.cpp:306-330` `ResolveHandle` |

## 2. Engine structures (known)

### TESFile (F4SE: `ModInfo`), size 0x3C0 (CL)
| Offset | Field | Type | Status | Sources | Atlas relevance |
|---|---|---|---|---|---|
| 0x070 | `name` / file name | `char[MAX_PATH]` | corroborated; **observed consistent in-game** (RL-0013) | F4SE `GameData.h:39`; CL | identity by name |
| 0x334 | `recordFlags` | `uint32` (ESM `0x1`, Active `0x8`, Localized `0x80`, **ESL `0x200`**) | corroborated | F4SE `GameData.h:49-59,102` (`STATIC_ASSERT` 0x334) | light classification |
| 0x370 | `modIndex` / `compileIndex` | **`uint8`** | corroborated; **observed consistent in-game** (RL-0013) | F4SE `GameData.h:68`; CL `TESFile.h:130` | **8-bit runtime full index** |
| 0x372 | `lightIndex` / `smallFileCompileIndex` | `uint16` | corroborated; **observed consistent in-game** (RL-0013) | F4SE `GameData.h:70`; CL `TESFile.h:131` | light index has 16 bits of storage but only 12 bits are usable in a FormID |

`modIndex == 0xFF` means "not active" (F4SE `IsActive`). So `0xFF` is a sentinel both in FormIDs (runtime forms) and in `TESFile` (inactive).

### TESDataHandler (F4SE: `DataHandler`), size 0x1020 (CL)
| Offset | Field | Type | Status | Sources |
|---|---|---|---|---|
| 0xFB0 | `files` / `modList.modInfoList` | `BSSimpleList<TESFile*>` (all known files) | corroborated | F4SE `GameData.h:294`; CL `TESDataHandler.h:65` |
| 0xFC0 | `compiledFileCollection.files` / `loadedMods` | `BSTArray<TESFile*>` (active full plugins, by index) | corroborated; **observed consistent in-game** (RL-0013) | F4SE `ModList` `+0x10`; CL `TESFileCollection` `+0x00` |
| 0xFD8 | `compiledFileCollection.smallFiles` / `lightMods` | `BSTArray<TESFile*>` (active light plugins) | corroborated; **observed consistent in-game** (RL-0013) | F4SE `ModList` `+0x28`; CL `TESFileCollection` `+0x18` |
| 0xFF0 | `modList.formMapping` | `BSTArray<uint32>`: **purpose unknown** | documented (F4SE only) | F4SE `GameData.h:110` |
| — | singleton pointer RVA `0x058CF080` | `TESDataHandler*` | **located** (RL-0013) | F4SE `GameData.cpp:4`; in-game probe |
| — | the object itself | statically stored in `.data` at RVA `0x058D0B00` (1.10.163, exe `55F57947DB9E…`); the pointer is set during data loading | observed (RL-0013) | in-game probe |

"Observed consistent in-game" means that in RL-0013, 218 full and 733 light plugins read through these offsets all had plausible names and indices equal to their array positions. That is strong evidence for the offsets, but it is not a behaviour test of the engine's use of them.

**`recordFlags` in memory (RL-0014, 951 loaded files):** bit `0x4` is set on every loaded file, and the documented "Active `0x8`" on none. `0x1` (ESM), `0x20`, `0x80` (localized) and `0x200` (ESL) vary per file. The meaning of `0x4` is **unknown** ("loaded" is a hypothesis). Atlas uses only `0x1` and `0x200`.

The `BSTArray` element counts are 32-bit, so the arrays themselves are not 8-bit-limited. The limit is in the index fields and the FormID encoding (see `BOTTLENECKS.md`).

### TESForm, size 0x20 (CL)
| Offset | Field | Type | Status | Sources |
|---|---|---|---|---|
| 0x08 | `sourceFiles` | `TESFileContainer`: list of files that define or override the form | documented | CL `TESForms.h:764` |
| 0x10 | `formFlags` | `uint32` | documented | CL `TESForms.h:765` |
| 0x14 | `formID` | **`uint32`** | documented; **observed** (RL-0015: two objects returned by the lookup read back their own IDs) | CL `TESForms.h:766` |
| 0x1A | `formType` | `uint8` | documented; **observed** (RL-0015, RL-0016): `0x2D` (`NPC_`) for `0x7`, `0x41` (`ACHR`) for `0x14`, in two runs; enum values per CL `ENUM_FORM_ID` and F4SE `kFormType_*` | CL `TESForms.h:768` |

### Global form registry
| Item | Detail | Status | Sources |
|---|---|---|---|
| All-forms map | `BSTHashMap<uint32_t, TESForm*>*`, guarded by a `BSReadWriteLock` | documented | CL `TESForms.h:647-655` (Address Library IDs 422985 and 691815) |
| Editor-ID map | `BSTHashMap<BSFixedString, TESForm*>*` + lock | documented | CL `TESForms.h:657-665` (IDs 642758 and 910917) |
| Lookup function | `TESForm* (UInt32)` at RVA `0x00152C90` | documented | F4SE `GameForms.cpp:4` |

The Address Library IDs need the 1.10.163 Address Library database to become RVAs. That database is not in this repository; it is a pending tool dependency.

## 3. Engine structures (unknown, to be discovered)

| Area | Question | Planned method |
|---|---|---|
| Plugin registration | Which function builds `files`, reads `plugins.txt`, and sets `compileIndex`/`smallFileCompileIndex`? Is 0xFE skipped explicitly, or does it overflow? | FERS: strings (`plugins.txt`, `%s.esp`), xrefs to `TESDataHandler +0xFC0/+0xFD8` and to `TESFile +0x370`, and the instruction search `MOV byte ptr [R?? + 0x370]` |
| Load-time FormID translation | Where file FormIDs (FID-004) become runtime FormIDs. Does it use `formMapping` (`+0xFF0`)? | FERS: callers of TESFile read routines; constant patterns `SHR …,0x18`, `AND …,0xFFFFFF`, `0xFE000000` |
| Form registry | Hash function, bucket layout, and whether any code keys on the high byte only | FERS: xrefs to the map global; decompile insert/erase |
| Runtime forms | Allocation of `0xFF` IDs, counter width, persistence in saves | FERS + save analysis |
| Save game | `PLGN`/form-ID array formats, change forms, how FormIDs are stored (raw 32-bit, or the save's own index table?) | Save-file research tool (planned `atlas/research` save reader) + FERS |
| Papyrus | Handle upper 32 bits; whether natives receive `uint32` FormIDs; save/load of handles | FERS: `IObjectHandlePolicy` vtable via RTTI + runtime diagnostics |
| TESFileContainer | Layout and width of per-form source-file references | CL source + FERS |
| Light index storage | Why 16-bit storage holds a 12-bit value; any code using the top 4 bits | FERS instruction search `smallFileCompileIndex` users |
