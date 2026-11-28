# Project Atlas — Repository Assessment

Assessed: 2026-11-28 · Source: repository `Fallout_4_Transition_Layer` at commit `605ea56`, imported unchanged into this repository under
`legacy/aSWMultiplexer/`. Paths below are relative to that folder. Assessor: Claude Code (lead reverse engineer role).

This is Phase 0, task 1. Every finding is labelled:

| Label | Meaning |
|---|---|
| **CONFIRMED** | Demonstrated by executing code or by an exact citation (file and line) |
| **STRONG HYPOTHESIS** | Supported by two or more independent sources, not yet verified against the 1.10.163 executable |
| **UNVERIFIED** | A single source or a reasonable inference |
| **UNKNOWN** | Not yet investigated, or cannot be answered from static material |

Reproduce the CONFIRMED findings about existing code with `tools/verification/existing_code_probe/run.sh`.
The script compiles the repository's own, unmodified `scanner.cpp` and `AnalyzePluginRecords`, then runs them alongside LOOT's `esplugin` parser.

---

## 1. Inventory

| Path | What it is | Lines |
|---|---|---|
| `Plugin/aSWMultiplexer/` | F4SE plugin "aSWMultiplexer" v1.1.0 (author Romewolf): config, CSV loading, plugin scanner, FormID remapping, hooks, diagnostics console | ~3,900 |
| `CSVBuilder/csvbuilder/` | Stand-alone Windows tool: reads `loadorder.txt`, categorises plugins, writes `slot.cfg` and the mapping CSV | ~1,150 |
| `Dummy Slots/` | 20 dummy ESPs (92 bytes each: TES4 header only, master `Fallout4.esm`, form version 131) | — |
| `Docs/` | Readme, quick start, FAQ, `Multiplexer.ini`, `csvbuilder.ini`, example load order | ~750 |

The intent is to virtualise plugins into 20 fixed dummy ESPs: records from many plugins would be injected under the dummies' load indices and FormID lookups rewritten at runtime. The underlying idea, a translation layer at the form-lookup boundary, overlaps with Atlas Phase 3. The implementation is not operational (§4).

## 2. Build status

| Item | Status | Evidence |
|---|---|---|
| Visual Studio project | **Cannot build from a clean checkout** (CONFIRMED) | `aSWMultiplexer.vcxproj` include paths are absolute (`E:\Fallout4 Modding support\aSWMultiplexer\extern\…`). It compiles `extern\F4SE\f4se_common\Relocation.cpp`, but `extern/` is in `.gitignore`, so F4SE, zlib, fmt and Boost are not in the repository. |
| CMake project | **Stale, would not link** (CONFIRMED by reading) | Lists a missing `dllmain.cpp`. Compiles both `main.cpp` and `Plugin.cpp`, which both export `F4SEPlugin_Query`/`F4SEPlugin_Load`. Links CommonLibF4, spdlog, xbyak, Catch2 and others, none of which the code uses. |
| API consistency | Mixed (CONFIRMED) | `main.cpp` uses CommonLibF4-style `F4SE::QueryInterface`. `Plugin.cpp` uses classic F4SE `F4SEInterface`. `commonlibprob.cpp` and `test.cpp` are stubs containing `main()`. |
| Windows build attempted | Not attempted | This assessment ran on Linux. Windows CI for the new `atlas/` tree is added in this change. |

## 3. F4SE integration, hooks and addresses

| # | Finding | Label | Evidence |
|---|---|---|---|
| H1 | `relocations.hpp` says its offsets "come directly from the F4SE 0.6.23 source tree". They do not. In F4SE v0.6.23, `LookupModByName` and `GetLoadedModIndex` are **F4SE C++ helpers** that iterate `DataHandler::modList`; they have no engine address, and the game never calls them. | CONFIRMED | F4SE v0.6.23 `f4se/GameData.cpp:31` and `:67`. No occurrence of `3C2F30`, `3C2F70` or `3C2F90` in the F4SE v0.6.23 tree. |
| H2 | `Reloc::LookupFormByID = 0x003C2F90`. The comment two lines above calls it an "offset placeholder". The value is exactly `GetLoadedModIndex + 0x20`. F4SE v0.6.23 documents `LookupFormByID` at **`0x00152C90`**. | CONFIRMED (mismatch); the F4SE value itself is a STRONG HYPOTHESIS until checked against the executable | `relocations.hpp:41-47`; F4SE v0.6.23 `f4se/GameForms.cpp:4` |
| H3 | `Plugin.cpp::InstallRedirectionHooks` **does install all three hooks at game start**, including the placeholder `0x3C2F90`, because its guard only skips a hook when the address is 0. This violates Atlas rule 4 and is the main safety issue in the repository. | CONFIRMED (reading) | `Plugin.cpp:273-310` |
| H4 | The trampoline writes `E8` (**CALL**) over the first 5 bytes of the target, not `E9` (JMP). When the hook returns, execution lands at `target+5`, in the middle of the original function, with an extra return address on the stack: stack corruption or a crash. The stub also copies 5 raw bytes (which can split an instruction or a RIP-relative operand) and computes `rel32` from a `VirtualAlloc` buffer and DLL functions that can be more than ±2 GB from the game image (silently truncated). | CONFIRMED (reading of `SimpleTrampoline::Write5CallEx`) | `Plugin.cpp:45-89` |
| H5 | `runtime_hooks.cpp` is a second, independent hook path. It uses an absolute address constant `0x00000000` rather than an RVA, and its trampoline call is commented out. It logs "hook initialized" without installing anything. | CONFIRMED | `runtime_hooks.cpp:62-116` |

**Resolution (2026-11-28, RL-0005):** the hooks are **quarantined** behind the compile-time switch `ASW_ENABLE_LEGACY_HOOKS` (default `0`, `Plugin/aSWMultiplexer/legacy_hooks_quarantine.hpp`). A default build writes no game memory. `tools/verification/legacy_quarantine_check.sh` proves this in CI by preprocessing the real sources. There is deliberately no INI setting to turn the hooks back on.

## 4. Functional findings (scanner, builder, injection)

| # | Finding | Label | Evidence |
|---|---|---|---|
| F1 | The plugin scanner (`scanner.cpp`) finds **0 records** in any real plugin. Every record after TES4 lives inside `GRUP` groups, whose size field includes the 24-byte group header. The scanner treats `GRUP` as an ordinary record, so it never descends into groups and skips 24 bytes too far. | CONFIRMED (executed) | `run.sh`: the probe has 2 WEAP + 1 CELL records; `esplugin` reads 3 records with 1 override; the repository scanner reads `records_found=0`. |
| F2 | The CSV builder's `AnalyzePluginRecords` steps over each group without looking inside or reading its label, so it never sees WEAP/ARMO/KYWD/LVLI or worldspace records. Every plugin is therefore uncategorised and "worldspace-free". | CONFIRMED (executed) | `run.sh`: `weapons=0 … worldspace=0` on the probe. |
| F3 | Light-plugin detection uses TES4 flag `0x2`. The ESL flag is `0x200` (F4SE `kRecordFlags_ESL = 1 << 9`; `esplugin` agrees). Real light plugins are reported as full, and `0x2`-flagged plugins as light. | CONFIRMED (executed) | `run.sh`: `Flag0x200.esp` gives scanner `isESL=0`, esplugin light=true; `Flag0x2.esp` gives scanner `isESL=1`, esplugin light=false. |
| F4 | The light "FE slot" is an FNV hash of the file name. The engine assigns light indices by load order (`TESFile::smallFileCompileIndex`). Every light FormID the multiplexer computes is therefore wrong. The readme lists this as a known issue. | CONFIRMED (code); engine behaviour is a STRONG HYPOTHESIS | `scanner.cpp:258-265`; F4SE `GameData.h` `GetFormID`; CommonLibF4 `TESFile.h:131` |
| F5 | `ModuleDescriptor::originalFileIndex` is never assigned, so it defaults to `0x00` = **Fallout4.esm**. If the scanner worked, the runtime rewrite would remap base-game FormIDs. | CONFIRMED (code) | `mapping.hpp:28`; there is no writer anywhere in the tree. |
| F6 | Record FormIDs are stripped to their low 24 bits (`& 0x00FFFFFF`), discarding the master index. Overrides of master records are treated as new local records. | CONFIRMED (code) | `scanner.cpp:357` |
| F7 | `inject_records` / `inject_single_record_stub` only write log lines, and `mount_archives` is a stub. **No form is ever created in the engine.** The documentation ("injects all remapped records at runtime", "fully merged … runtime patch") describes functionality that does not exist. | CONFIRMED (code) | `injector.cpp:205-234`, `:299-311` |
| F8 | `compose_formid(virtualID, local)` shifts a decimal CSV `Virtual_ID` (example `1001`) left by 24 bits. Any value above 255 overflows. | CONFIRMED (code) | `injector.cpp:152-155`; `csv_loader.hpp:9` |
| F9 | The builder writes `fileIndex = 0xF0` and the plugin treats it as the dummies' runtime index. Runtime indices are assigned by the engine at load, not chosen by a tool. | CONFIRMED (code) | `build_csv.cpp:1037`; `mapping.cpp:82` |
| F10 | `Dummy Slots/Dummy_Armour_05.esp` is spelled differently from `Dummy_Armor_05.esp` in the readme's list. | CONFIRMED | file listing vs `aSWMultiplexer_readme.txt` |

The important conclusion for Atlas: **the existing system never exceeded or changed any engine limit.** Its dummy plugins still consume real full-plugin slots, and nothing was injected.

## 5. Logging and diagnostics in the existing code

- `log.cpp`: thread-safe, timestamped `logf`/`log_progress` to `Data\F4SE\Plugins\Multiplexer\Multiplexer.log`. **Reusable** as a pattern.
- `diagnostics.cpp`: in-memory event list, per-plugin summaries and `mx diag …` console commands. `Diagnostics_HandleCommand` is never wired to the game console, and the FormID traces describe remaps that never happen. Superseded by `atlas/diagnostics`, which implements the Phase 2 log format.
- `config.cpp`: INI via `GetPrivateProfileIntA`. Fine for a plugin; Atlas uses a portable parser so it can be tested.

## 6. Reusable components

| Component | Verdict |
|---|---|
| INI/config pattern, BOM handling, whitelist idea (`protected_plugins.json`) | Reuse the ideas. The JSON "parser" collects every quoted string containing a dot, so rewrite it before reuse. |
| Identity heuristic (scan F4SE DLLs for plugin names) | Useful research input: it shows which F4SE plugins hard-code plugin names, which is a compatibility concern for Atlas. Keep it as a diagnostic. |
| Plugin scanner, CSV builder categorisation | **Do not reuse.** Replaced by `atlas/research` (correct group traversal, master-relative FormIDs, ESL flag 0x200, validated against `esplugin`). |
| Hooks and trampoline | **Do not reuse.** Atlas will use F4SE's `BranchTrampoline` or xbyak-based detours, and only on `verified` addresses (`atlas/core/address_db`). |
| Dummy ESPs | Valid empty plugins. Possibly useful as controlled test fixtures for the Phase 4 experiment. |

## 7. Architectural problems

1. **Unverified, wrong addresses hooked in production** (H1–H4). This is the opposite of the Atlas engineering rules.
2. **Documentation is ahead of the code**: users are told records are injected, saves are safe and ESL is fully supported, but none of it is implemented (F7) or correct (F3, F4).
3. **No separation between research and runtime**: assumptions about FormID layout are scattered as magic numbers (`0xFE`, `>> 12`, `& 0xFFF`) across scanner, injector and builder, with no single tested definition (now `atlas/formid`).
4. **No tests and no reproducible build.**
5. **The design does not address the Atlas goal**: multiplexing into dummy ESPs reuses the 8-bit full-index namespace instead of extending it.

## 8. What Atlas adds in this change

All of it is non-invasive (no hooks, no game-process code), dependency-free C++20, and tested on GCC and Clang. Windows MSVC CI is added.

- `atlas/formid`: one tested definition of the documented FormID model (full/light/runtime), plus the file→runtime translation that is the boundary Atlas must reproduce or replace.
- `atlas/research`: a correct plugin reader and a load-order projection that reports where a load order exceeds 254 full / 4096 light slots. It agrees with LOOT's `esplugin` on every probe, and 20,000 corrupted plugins produced no ASan/UBSan findings.
- `atlas/core`: runtime version detection, and the version-specific address database whose `Resolve()` **refuses to return an address for hooking unless its status is `verified`**. The rejected addresses from H1/H2 are recorded so they cannot be reused.
- `atlas/diagnostics`: the `[ATLAS] …` structured log format with per-channel switches and rate limiting (Phase 2 groundwork; no hooks yet).
- `atlas-inspect`: research CLI (`formid`, `plugin`, `loadorder`, `addresses`, `version`).
- FERS (`LordRichardCL/Fallout-4-Engine-Upgrade-`): the executable-analysis side of Atlas.Research. Its roadmap is re-planned around the Atlas Phase 1 questions (see `ROADMAP.md`).
