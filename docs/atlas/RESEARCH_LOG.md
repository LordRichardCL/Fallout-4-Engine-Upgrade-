# Project Atlas — Research Log

Append-only. Each entry records what was examined, how, what was found, and the resulting status changes.
Entries are never edited after the fact; corrections go in new entries.

---

## 2026-11-28 · RL-0001 · Repository assessment

- **Examined:** every file in `Fallout_4_Transition_Layer` at `605ea56`.
- **Method:** full source read. The repository's own `scanner.cpp` and `AnalyzePluginRecords` were compiled unmodified on Linux, with shims for Windows calls only (`tools/verification/existing_code_probe`).
- **Result:** see `REPOSITORY_ASSESSMENT.md` H1–H5 and F1–F10. The existing plugin hooks three unverified addresses at start-up, finds no records in real plugins, and injects nothing.
- **Status changes:** R-0001..R-0003 → `rejected`.

## 2026-11-28 · RL-0002 · Plugin file format ground truth

- **Examined:** a hand-built probe plugin (2 WEAP, 1 CELL, master `Fallout4.esm`, form version 131 copied from the repo's dummy ESPs).
- **Method:** parsed with LOOT's `esplugin` 6.1.4 (independent oracle), the original scanner, and the new `atlas/research` reader.
- **Result:**
  - esplugin reports 3 records and 1 override. Atlas agrees on all counts (unit test `test_research`).
  - The original code reports 0 records.
  - ESL flag: esplugin treats `0x200` as light and `0x2` as not light, matching F4SE `kRecordFlags_ESL = 1 << 9`.
- **Status changes:** FID-004 → corroborated. The ESL flag value is corroborated (F4SE + esplugin).

## 2026-11-28 · RL-0003 · Secondary sources: F4SE v0.6.23 and CommonLibF4

- **Examined:** F4SE tag `v0.6.23` (`GameData.h/.cpp`, `GameForms.cpp`, `Serialization.cpp`, `InternalSerialization.cpp`); CommonLibF4 `67173f8` (`TESFile.h`, `TESDataHandler.h`, `TESForms.h`, `BSScript.h`).
- **Findings** (all secondary, none verified in the executable):
  - `LookupFormByID` at RVA `0x00152C90` (F4SE `GameForms.cpp:4`). `g_dataHandler` at `0x058CF080` (F4SE `GameData.cpp:4`).
  - `TESFile +0x370` `uint8` index, `+0x372` `uint16` light index. Both sources agree, under different names.
  - `TESDataHandler` file list at `+0xFB0`, collections at `+0xFC0`; both sources agree.
  - CommonLibF4 resolves forms through a global `BSTHashMap<uint32_t, TESForm*>` and a lock (Address Library IDs 422985 and 691815), not through `0x152C90`.
  - The F4SE co-save stores `UInt8 numSavedMods` (legacy) and remaps 8-bit / `0xFE000 | light` partial indices; a missing plugin becomes `0xFF`.
  - Papyrus handles are 64-bit (CommonLibF4). F4SE `ResolveHandle` rewrites bits 24–31 only.
- **Status changes:** FN-0001, FN-0002 → `documented`. FID-001/002 → corroborated. Bottlenecks B1–B3, B7 and B9 → STRONG HYPOTHESIS. E1–E3 confirmed from source.
- **Open:** the Address Library 1.10.163 database is needed to turn CommonLibF4 IDs into RVAs.

## 2026-11-28 · RL-0004 · Baseline capacity

- **Reasoning:** with `0xFE` reserved for light plugins and `0xFF` for runtime forms and the inactive sentinel, the documented model allows 254 full plugins (`0x00–0xFD`).
- **Consequence:** the Atlas "257 full plugins" milestone is 3 beyond the documented baseline. Confirm in R2 whether the engine stops at 0xFD and how.
- **Status:** STRONG HYPOTHESIS (FID-001..003 corroborated; engine behaviour at exhaustion unknown).

## 2026-11-28 · RL-0005 · Consolidation and quarantine

- **Change:** all Atlas work now lives in one repository, `LordRichardCL/Fallout-4-Engine-Upgrade-`, alongside FERS:
  - `atlas/` (libraries);
  - `docs/atlas/` (documents);
  - `tools/verification/` (evidence scripts);
  - `legacy/aSWMultiplexer/` (the assessed code, from `Fallout_4_Transition_Layer@605ea56`).
- **Quarantine:** the legacy hooks are compiled out unless `ASW_ENABLE_LEGACY_HOOKS=1`. A default build installs no hook and writes no game memory. `tools/verification/legacy_quarantine_check.sh` verifies this on the real sources: it confirms the patching calls are absent by default and present with the switch on.
- **Status changes:** none (no engine facts changed).

## 2026-11-28 · RL-0006 · Research tooling: FERS Phase 5

- **Change:** FERS can now:
  - check `atlas/data/addresses/<runtime>.tsv` entries against an analysed executable and export suggested `located` rows;
  - rank functions by FormID / plugin-index instruction patterns.
- **Validated on:** ground-truth functions compiled from C (`tests/TestTarget`), including the stripped-binary case.
- **Next step for R1–R5:** analyse the 1.10.163 Fallout4.exe in FERS, run *Address verification* on the seed file (FN-0001 `0x00152C90`, FN-0002 `0x058CF080`), and run the pattern scan. Record each conclusion here before changing any status.
- **Status changes:** none (no engine facts changed).

## 2026-11-28 · RL-0007 · Findings export and signatures (FERS Phase 6)

- **Change:**
  - FERS exports Confirmed notes as Atlas function records, `located` address rows and byte signatures.
  - Atlas.Core gained the install-time signature check (`SignatureDatabase`) and `atlas-inspect signature`.
- **Validated on:** the stripped test executable analysed by Ghidra 11.4.2. FERS produced a 21-byte signature for `register_archive` with the RIP-relative string operand wildcarded. The Atlas C++ checker reports `match` against the executable on disk, and `mismatch` after a single-byte change to a copy. This runs in CI.
- **Note:** the workflow for promoting an address is now complete up to `located`:
  1. FERS Address verification, or your own analysis.
  2. Mark it *Confirmed* in Notes.
  3. Export.
  4. Review and merge into `atlas/data`.

  `verified` still requires the runtime procedure in `TESTING.md` §3.
- **Status changes:** none (no engine facts changed).

## 2026-11-28 · RL-0008 · Hook-site research and the hook gate (FERS Phase 7)

- **Change:**
  - FERS analyses hook sites per function: entry detours, call sites, pointer swaps, registers and side effects.
  - Atlas.Core has `EvaluateHook`: a verified address, a recorded signature and matching bytes, or refused.
- **Validated on:** ground truth in `tests/TestTarget`:
  - `loop_into_prologue` branches into its own first 5 bytes; both detours are reported unsafe and its call site is recommended;
  - `register_archive` has a clean prologue;
  - `archive_checksum` has a relative `JZ` within 14 bytes;
  - `__main` has a RIP-relative `CMP` within 14 bytes;
  - `double_it` is shorter than 14 bytes and has a vtable slot in read-only `.rdata`.

  The hook gate allows a demo verified row only while the executable's bytes match, and refuses every entry of the real seed database.
- **Found and fixed:** outgoing calls to imports were displayed as "(no function at target)" because the import name stored since Phase 4 was not read back.
- **Next:** with Fallout4.exe analysed, run Hook sites on FN-0001 once it is `located`. Its call-site list is likely the safest first A3 diagnostic, since it observes selected callers without patching the lookup itself.
- **Status changes:** none (no engine facts changed).

## 2026-11-28 · RL-0009 · A2 passive diagnostics plugin

- **Change:** `AtlasDiagnostics.dll` (F4SE 0.6.23 ABI). It installs no hooks, writes no game memory and never touches saves.
  - Logs runtime, store type and every F4SE lifecycle message.
  - On `GameDataReady(true)`, reads `TESDataHandler` `files` / `smallFiles` through `Resolve(..., Purpose::Read)` and compares them with the `plugins.txt` projection.
- **Evidence used (F4SE v0.6.23 tag):**
  - `PluginAPI.h`: `F4SEInterface`, `F4SEMessagingInterface`, `PluginInfo`, message order;
  - `PluginManager.cpp:401-402`: export names;
  - `f4se_version.h:12-13`: version packing, with the low nibble = store type;
  - `Hooks_GameData.cpp`: the `GameDataReady` bool is passed as the pointer value;
  - `Hooks_SaveLoad.cpp`: the save path comes as `char*` + length.
- **Cross-version check (rule: never share addresses):** F4SE master (0.7.9, runtime 1.11.240) has `g_dataHandler` at `0x030E7100` and `LookupFormByID` at `0x00311B80`. These differ from 0.6.23's `0x058CF080` / `0x00152C90`. The 1.10.163 database is unchanged, and the plugin only consults the file for the exact running version.
- **Validated on:**
  - unit tests with fake engine memory and a fake F4SE (GCC, Clang; MSVC in CI);
  - a MinGW cross-build, which confirms the two undecorated exports;
  - the Windows CI host test, which loads the real DLL.

  Not yet run inside Fallout 4.
- **Status changes:** none. The engine read stays refused until `TESDataHandler::Singleton` is `located` (A1).

## 2026-11-29 · RL-0010 · First in-engine AtlasDiagnostics run (user install)

- **Setup:** Fallout 4 1.10.163.0 (Steam) and F4SE 0.6.23. A new game was started.
- **Log (complete):**
  1. `Query | Runtime: 1.10.163.0 | Store: Bethesda/Steam | Generation: Old Gen | F4SE: 0x00060170`
  2. `Address database loaded | Entries: 5`
  3. `Listening for F4SE messages`
  4. `PostLoad`
  5. `PostPostLoad`
  6. `GameDataReady | Data: true`
  7. `Engine read refused … purpose 'read' requires located`
  8. `GameLoaded`
  9. `NewGame`
- **Confirmed (runtime observation):**
  - **ABI:** the plugin ABI and export names in `atlas/f4se/f4se_abi.hpp` are correct for F4SE 0.6.23. F4SE loaded the plugin, called Query then Load, and returned a messaging interface of version 1. `0x00060170` decodes to 0.6.23.
  - **Runtime decoding:** `runtimeVersion` decodes to 1.10.163 with store type 0 (Steam).
  - **GameDataReady:** its bool is carried in the pointer value. `Data: true` is what the plugin logged; if it had dereferenced the pointer, it would have read address 0x1.
  - **Message order:** `GameDataReady(true)` comes before `GameLoaded`, which comes before `NewGame`. The single observation point is therefore early enough. `GameLoaded` correctly did not trigger a second attempt.
  - **The address gate works in the real game:** no engine memory was read.
- **Explained absences:**
  - `InputLoaded` is never logged because F4SE 0.6.23 never dispatches it. The `v0.6.23` tag has no `Dispatch_Message` call for `kMessage_InputLoaded`; the enum value exists only in `PluginAPI.h`.
  - `GameDataReady(false)` was not seen on a first start. It is expected only on data reloads; not yet observed.
- **Status changes:** none for engine addresses. The A2 plugin shell is confirmed working on 1.10.163 / F4SE 0.6.23.
- **Next:** finish the FERS analysis of the same executable (SHA-256 prefix `55F57947DB9E`). Run Address verification for `TESDataHandler::Singleton` (`0x058CF080`) and `TESForm::LookupByID` (`0x00152C90`). A reviewed `located` row enables the loaded-file observation on the next run.
