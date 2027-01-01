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

## 2026-12-04 · RL-0011 · Full FERS analysis of the Steam 1.10.163 executable: code encrypted on disk

- **Setup:** `Fallout4.exe` 1.10.163.0, Steam (SHA-256 prefix `55F57947DB9E`). Ghidra 12.2 headless, full analysis, 28 GB Java heap.
- **Run:**
  - The analysis was saved on 2026-12-02 at 00:07, after two earlier attempts ran out of memory at 18 GB and below.
  - The export completed on 2026-12-04 at 12:37: 202,469 functions, 192,305 decompiled, 10,164 failed, 0 timeouts.
- **Confirmed (from ghidra.log):**
  - The image has a `.bind` section (`NOTE: Section '.bind' has SizeOfRawData (0x2cb80)…`). This is the section SteamStub, Steam's DRM wrapper, adds. FERS flagged it before the run (`PeImage.HasSteamStubSection`).
- **Strong hypothesis (not yet confirmed): most of `.text` was analysed as ciphertext.**
  - Only 35,232 call sites were found for 202,469 functions, and 24,880 of those are indirect: about one direct call per 20 functions. Compiled C++ has several per function.
  - The decompiler reported about 306,000 `Unable to resolve constructor` errors (bytes that do not decode as valid instructions), 21,000 `Could not follow disassembly flow into non-existing memory` errors and 5,550 `Failed to resolve varnode` errors.
  - Still to check: `0x140152C90` (F4SE 0.6.23 `LookupFormByID`) in the Function Explorer.
- **Consequence:**
  - File-based address verification of this executable cannot be trusted, so no status is raised from this export.
  - Removing the DRM is out of scope: FERS and Atlas never bypass DRM.
- **Response:** the AtlasDiagnostics address probe (TESTING §4.2) collects evidence from the in-memory image, which the game has already decrypted when F4SE loads plugins.
  - **Functions:** checked against the exception directory (`.pdata`). The compiler emits it and it is not encrypted, so it is evidence independent of F4SE's claim.
  - **`TESDataHandler::Singleton`:** checked by the loaded-file consistency checks once game data is ready.
  - The probe reads only, through the fault-free reader, and has its own `Probe` purpose. It never enables the `Read` gate and never promotes anything.
- **Status changes:** none.
- **Side notes:**
  - **Export restarts:** the export restarted from the beginning twice (2026-12-02 21:13, 2026-12-03 15:44). The FERS build that ran it did not pass `resume_key` (pre-0.8.4). Each restart correctly reused the saved analysis.
  - **Silent gaps:** gaps of 17.5 h and 3.4 h without log output are consistent with the PC sleeping.

## 2026-12-05 · RL-0012 · First in-game address probe run

- **Setup:**
  - Fallout 4 1.10.163.0 (Steam) and F4SE 0.6.23, with AtlasDiagnostics from commit `cc34452`.
  - **Image:** TimeDateStamp `0x5DDC40FA` (2019-11-25 21:00 UTC), SizeOfImage `0x06CE6000`, 9 sections, 291,080 exception entries.
  - **SteamStub:** the `.bind` section is present in memory too.
- **`TESForm::LookupByID` (`0x00152C90`): consistent.**
  - The exception directory lists an unchained function `0x00152C90`–`0x00152D39` in `.text (RX)`.
  - **Bytes:** `48 89 5C 24 08 48 89 74 24 18 57 48 83 EC 20 8B F9 48 8D 0D 88 14 78 05 E8 83 DC 9B 01 48 8B 1D`. Decoded: save RBX/RSI, push RDI, `sub rsp,20h`, `mov edi,ecx` (a single 32-bit argument), then a `lea rcx` to RVA `0x058D4130`, a call to RVA `0x01B10930`, and `mov rbx,[rip+…]`.
  - **Confirmed:** a function entry at the documented RVA in the exact running executable, from evidence independent of F4SE (compiler-generated unwind data).
  - **Strong hypothesis, not confirmed:** the lock-then-map-load shape matches F4SE's declared `TESForm*(UInt32)`.
- **`TESDataHandler::Singleton` (`0x058CF080`):** inside `.data (RW)`.
  - **At PostPostLoad:** the value was null.
  - **At GameDataReady(true):** the value was `0x00007FF6A63B0B00`, so it is set during data loading, at the right time.
  - The probe reported INCONSISTENT because the value points into the executable image. That rule was **an unverified assumption of the probe**: that the engine allocates the object on the heap. Nothing established it. A pointer into the image's own data (a statically stored object) is equally possible. It is not evidence against the address.
  - The loaded-file content checks, which do decide, never ran.
  - **Fix:** the probe no longer judges where the object lives. It logs `Points to: image RVA … in <section>` or `outside the image`, then runs the content checks either way. The image base is now logged too.
- **Status changes:**
  - `TESForm::LookupByID` goes from **documented to located** (high): TESTING §3 (b), documented source plus a consistent probe. Nothing in Atlas calls it yet. `verified` still needs a behaviour observation and a signature.
  - `TESDataHandler::Singleton` stays documented, pending a rerun with the fixed probe.
- **Note:** the run loaded a save (`PreLoadGame`). The plugin never touches saves, but TESTING §4 step 5 asks for copies of test saves.

## 2026-12-13 · RL-0013 · Third probe run: the data-handler singleton passes; controls behave

- **Setup:**
  - Steam 1.10.163.0 and F4SE 0.6.23, with AtlasDiagnostics from commit `45d00ae`.
  - **Executable:** `E:\SteamLibrary\steamapps\common\Fallout 4\Fallout4.exe`, SHA-256 `55F57947DB9E05575122FAE1088F0B0247442F11E566B56036CAA0AC93329C36`. This equals the FERS profile, so the probe evidence and the FERS profile concern the same file.
  - **Image:** base `0x00007FF78E480000`, a different base from RL-0012 (ASLR), with the same TimeDateStamp `0x5DDC40FA`.
- **`TESForm::LookupByID` (`0x00152C90`):** consistent again, with the same exception-directory entry (`0x00152C90`–`0x00152D39`) and the same 32 bytes. The recorded signature matches. The result repeats across runs and load addresses.
- **`TESDataHandler::Singleton` (`0x058CF080`): consistent.**
  - In `.data (RW)`. Null at `PostPostLoad`; at `GameDataReady(true)` it holds `0x00007FF793D50B00`, which is image RVA `0x058D0B00` in `.data`.
  - **Confirmed:** in 1.10.163 the data handler object itself is statically stored in the image's `.data`, `0x1A80` bytes after the pointer. The pointer is set during data loading.
  - Read through the documented layout (`files` +0xFC0, `smallFiles` +0xFD8, `TESFile` name +0x70, `compileIndex` +0x370, `smallFileCompileIndex` +0x372), the object gave 218 full and 733 light plugins:
    - every name is plausible;
    - every full plugin's `compileIndex` equals its array position, and so does every light plugin's `smallFileCompileIndex`;
    - the order starts `Fallout4.esm`, `DLCRobot.esm`, `DLCworkshop01.esm`, the implicit-master order.

    The chance of 951 such entries reading consistently through a wrong pointer or wrong offsets is negligible.
- **Controls (rejected addresses):**
  - `0x003C2F90`, the old `LookupByID` placeholder, is INCONSISTENT: it lies inside the function starting at `0x003C2F70` (+0x20). This confirms in-game the R-0001 note that it equals `0x3C2F70 + 0x20`.
  - `0x003C2F30` (`LookupModByName`) is INCONSISTENT: it lies inside the function starting at `0x003C2DE8` (+0x148).
  - `0x003C2F70` (`GetLoadedModIndex`) is **consistent**: an engine function does start there. Investigated: this does **not** rehabilitate the entry. It was rejected because no source supports the *identity*: in F4SE 0.6.23 `GetLoadedModIndex` is an F4SE C++ helper, not an engine function. The probe checks existence, not identity.
  - **Lesson, recorded in TESTING §4.2:** a `consistent` function verdict says a function starts at the address, nothing more. Identity rests on the documented source plus the signature shape, and `verified` needs observed behaviour.
- **Status changes:**
  - `TESDataHandler::Singleton` goes from **documented to located** (high), under TESTING §3 (b).
  - Engine reads are additionally gated on the exe SHA-256 (`atlas/data/addresses/1.10.163.0.executables.tsv`), because the runtime version alone does not identify a build: a store variant or a patched exe can report 1.10.163 too.
  - `TESFile` / `TESDataHandler` layout offsets: marked as observed consistent in-game (`STRUCTURE_DATABASE.md`).
- **Notes:**
  - This run used the real Steam install and a live save: it loaded a save, wrote an autosave and an exit save, and deleted older ones. That is the game's own save rotation, not the plugin, which never touches saves. TESTING §4 asks for a disposable copy. This becomes a hard requirement before any step that calls engine code.
  - **Next:** the loaded-file observation and the `plugins.txt` comparison activate on the next run.

## 2026-12-13 · RL-0014 · First loaded-file observation: the load-order model, corrected, reproduces 951 indices

- **Setup:**
  - Steam 1.10.163.0 (SHA-256 `55F57947…9C36`, `Approved for engine reads: yes`), F4SE 0.6.23, AtlasDiagnostics 0.8.8.
  - The engine read went through the full gate: located entry plus approved executable.
- **Observation:** `Observed loaded files | Full: 218 | Light: 733 | Problems: 0`. `Fallout4.ccc` lists 173 entries, and 174 `cc*` files are loaded.
- **Prediction (0.8.8 model): 301 matches, 650 mismatches, 0 only predicted, 0 only observed.**
  - The model has the right set of plugins and classifies every one correctly as full or light: no full/light flips.
  - All 650 mismatches are offsets:
    - **Full plugins:** `Dummy_Plugin_01`–`05` and `08`–`11` are predicted at `0xCF`–`0xD7` but observed at `0x3A`–`0x42`, directly after `JMShared.esp`. Every full plugin from `the library.esp` (`0x43`) to `0xD7` is shifted by +9.
    - **Light plugins:** `Dummy_Plugin_06` and `07` are predicted at `FE:2D5`/`FE:2D6` but observed at `FE:0EB`/`FE:0EC`. The light plugins in between are shifted by +2.
  - **Cause:** these 11 are `.esp` files with the ESM flag (in-memory `recordFlags` include `0x1`) listed after non-masters. The engine loaded them in the master block. The model only added a note ("masters load first") and kept list order.
- **Confirmed (runtime observation, one real load order of 951 plugins):**
  - Masters (ESM flag, or `.esm`/`.esl`) load before non-masters, and each group keeps its list order: a stable partition.
  - Re-scoring the observed data offline under that rule (list order taken from the predicted indices) gives **0 mismatches out of 951**.
  - The early loaders (implicit masters, then the `Fallout4.ccc` plugins present in `Data`) and the full/light index assignment were already right.
- **In-memory `recordFlags` (`TESFile +0x334`):**
  - Bit `0x4` is set on all 951 loaded files.
  - The documented "Active `0x8`" is set on none.
  - `0x80` (localized) and `0x20` occur on some files.
  - **Unknown:** what `0x4` means. "Loaded/active" is a hypothesis.
  - `STRUCTURE_DATABASE.md` is updated accordingly. Nothing depends on these bits.
- **Change:**
  - `ProjectLoadOrder` now orders masters before non-masters (stable) before assigning slots, and returns plugins in projected load order.
  - The model header records the rules as observed for 1.10.163.
- **Expected next run:** `Prediction vs engine | Matches: 951 | Mismatches: 0`. Any remaining mismatch is a new finding.

## 2026-12-13 · RL-0015 · Load-order model matches 951/951; lookup behaviour test Run A passes

- **Setup:**
  - AtlasDiagnostics 0.9.0 with `bVerifyLookup=1`. Steam 1.10.163.0 (SHA-256 `55F57947…9C36`, approved), F4SE 0.6.23.
  - **Two logs:**
    - `AtlasDiagnostics.previous.log`, from the disposable copy (`N:\Fallout 4 atlas testing\Fallout 4\Fallout4.exe`, same SHA-256), ends after `Listening for F4SE messages`: no PostLoad, nothing called.
    - `AtlasDiagnostics.log`, from the **original install** (`E:\SteamLibrary\…`), ran the full sequence.
    - **User report:** the copy failed to load, so the user launched the original install. The cause is a hypothesis, not confirmed: Steam's DRM wrapper restarting or refusing a Steam game run from outside its library folder.
- **Load-order model: 951 matches, 0 mismatches, 0 only predicted, 0 only observed** (218 full + 733 light).
  - The corrected model of RL-0014 predicts every runtime index of this real load order **directly**, not just in an offline re-score: implicit masters, then the `Fallout4.ccc` early loaders, then a stable masters-first partition, then full/light slot assignment.
  - **Confirmed for 1.10.163 (Steam), one load order.** A2's acceptance criterion ("predicted vs observed indices match") is met.
- **Lookup behaviour test, Run A: 3 of 3 passed.** All gates passed first: `located`, approved exe, signature match, guarded caller.

  | Call | Expected | Pointer | `formID` at +0x14 | `formType` at +0x1A | Result |
  |---|---|---|---|---|---|
  | `0x00000007` | present | `0x0000026B7D95E780` | `0x00000007` | `0x2D` | pass |
  | `0x00000014` | present | `0x0000026B7CB090C0` | `0x00000014` | `0x41` | pass |
  | `0xDA000001` (first unused full index: 218 loaded) | absent | null | – | – | pass |

  - **Confirmed:**
    - the function at `0x00152C90` takes a 32-bit form ID and returns the matching form object, or null for an ID no plugin can define;
    - `TESForm::formID` is a `uint32` at `+0x14`. Two different objects read back their own IDs.
  - **Strong hypothesis (to check against the form-type enum):** `0x2D` = `NPC_`, the player's base actor; `0x41` = `ACHR`, the player reference.
  - No fault and no hang. The log continues with `GameLoaded`.
- **Not yet:**
  - **Run B**, the repeat, is outstanding. Under TESTING §4.3, `verified` needs both runs.
  - The log ends at a second `PreLoadGame` with no `PostLoadGame`. That was a save load after the test, so the cause (the user quitting or a crash) is unknown and is being asked. The calls had completed more than a game load earlier.
- **Protocol note:** the calls ran on the original install, not the copy, and a save was loaded afterwards. The plugin never touches saves.
- **Status changes:**
  - Load-order model: **observed confirmed** (one load order).
  - `TESForm` `formID` +0x14: **observed**.
  - `LookupByID` stays **located** until Run B.

## 2026-12-13 · RL-0016 · Lookup behaviour test Run B passes; TESForm::LookupByID verified

- **Setup:** same as RL-0015 Run A. Original install (`E:\SteamLibrary\…`, SHA-256 `55F57947…9C36`, approved), AtlasDiagnostics 0.9.0, `bVerifyLookup=1`. This is the TESTING §4.3 fallback for Steam copies that fail to start. The user then ran once more with `bVerifyLookup=0`.
- **Two logs:**
  - `AtlasDiagnostics.previous.log` is **Run B**. All gates passed, then:

    | Call | Expected | Pointer | `formID` at +0x14 | `formType` at +0x1A | Result |
    |---|---|---|---|---|---|
    | `0x00000007` | present | `0x0000026261FA6780` | `0x00000007` | `0x2D` | pass |
    | `0x00000014` | present | `0x00000262621490C0` | `0x00000014` | `0x41` | pass |
    | `0xDA000001` | absent | null | – | – | pass |

    It logged `Lookup test summary | Calls: 3 | Passed: 3`, with no fault or hang. The log ends at `GameLoaded` (main menu), and no save was loaded.
  - `AtlasDiagnostics.log` is the follow-up run with `bVerifyLookup=0`. It shows no lookup lines, so the switch works. The probe and load order are unchanged (951 matches, 0 mismatches), and the log ends at `GameLoaded`.
- **Independence from Run A:**
  - The pointers differ from Run A's (`0x0000026B7D95E780`, `0x0000026B7CB090C0`), so this was a separate process with a fresh heap.
  - The results agree in every field that should be stable: the returned formID and formType, and null for the absent ID.
  - The probe bytes and the signature match are identical in both runs.
- **Form types resolved:** `0x2D` = `NPC_` and `0x41` = `ACHR`.
  - Sources: CommonLibF4 `RE/Bethesda/TESForms.h` (master), `ENUM_FORM_ID` comments `2D NPC_ X TESNPC` and `41 ACHR X Actor`.
  - F4SE `f4se/GameForms.h` (master) agrees: `kFormType_NONE = 0`, then `kFormType_NPC_` at position 45 and `kFormType_ACHR` at 65.
  - These fit `0x7` = the player's base NPC and `0x14` = the player reference.
  - The RL-0015 hypothesis is now **confirmed by source plus observation**.
- **Promotion (TESTING §4.3 step 7):**
  - `TESForm::LookupByID` @ `0x00152C90` on 1.10.163.0 becomes **verified**, for exe `55F57947…9C36` only.
  - `TESForm::formType` (+0x1A, `uint8`) becomes **observed**.
- **What `verified` means here:**
  - Confirmed: the function takes a 32-bit form ID; it returns that form's object for loaded IDs and null for an ID no loaded plugin can define; it can be called safely from the F4SE `GameDataReady` callback on the main thread.
  - **Not covered:** behaviour during gameplay or from other threads; the lock the prologue appears to take (FN-0001 notes); light-plugin (`FE`) IDs; runtime-created (`FF`) IDs.
  - **A hook still requires more:** no hook exists or is added by this change. `EvaluateHook` now allows this entry only when the bytes at the address match the recorded signature. A3 hooks also need their own proposal (TESTING §3).
- **Status changes:**
  - `TESForm::LookupByID`: located → **verified**.
  - `TESForm` `formType` +0x1A: **observed**.
  - `TESDataHandler::Singleton` stays **located**.
- **RL-0015's save-load ending, resolved:**
  - **User report:** the game crashed there. The user already knew about this crash.
  - The sequence was `PreLoadGame` → `PostLoadGame | Data: true` → `PreLoadGame`, all on the same `Exitsave0`. The first load succeeded and the crash came during a second load of the same save.
  - **What the plugin did at that point (from the code):** it only writes a log line and copies the save name F4SE passes. On save-load messages it does no engine read, no call and no write (`DiagnosticsPlugin::OnMessage`). The lookup calls had finished, without a fault, before the main menu.
  - **Assessment:** the plugin is very unlikely to be involved, but not proven uninvolved. The cause is unknown and outside Atlas's scope unless it recurs with AtlasDiagnostics as the only change.

## 2026-12-14 · RL-0017 · Lookup trace (A3) Runs 1–3: hook stable for 132 million lookups; first caller and thread data

- **Setup:**
  - AtlasDiagnostics 0.10.0, original Steam install (SHA-256 `55F57947…9C36`), the user's full mod list (218 full + 733 light plugins, 123 F4SE DLLs; list recorded by the user).
  - Runs 1–2 with `bTraceLookup=1`, Run 3 with `bTraceLookup=0`.
  - Run 4 is outstanding.
- **Run 1** (main menu, quit):
  - Installed at `PostPostLoad`: original `48 89 5C 24 08 48 89 74`, patched `E9 6B D3 C7 FF 48 89 74`, read-back match.
  - `GameLoaded` summary: **23,806,536** lookups before the main menu, entry intact. The log ends normally.
- **Run 2** (loaded `Autosave2_…_Vault111Cryo_000039`, then played about 45 minutes):
  - Same patch bytes, so the image base differs but the trampoline offset is the same.
  - **11 summaries, `Entry intact: yes` in every one.** The last one counted **131,721,621** lookups.
  - The game made quicksaves, autosaves and `Save2_…_Commonwealth_000049`, then quit normally with an exit save (log ends at `PostSaveGame`).
  - **No crash with the hook in place.**
- **Run 3** (hook off, loaded `Save2_…_000049`):
  - `Save load time 127,445 ms | Lookup trace: off`.
  - **The game crashed at 22:28:34**, about 15 minutes in (Buffout 4: `EXCEPTION_ACCESS_VIOLATION` at `Fallout4.exe+1CC447C`).
  - In the rendering path: `BSShaderResourceManager`, a `BSMultiStreamInstanceTriShape` "Forest001", cells from `Dummy_Plugin_18.esp`, and a `FusionFramework.dll` frame in the stack.
  - **The hook was not installed in that session**, and no Atlas frame is on the stack.
  - The user reports known crashes, being resolved separately. Not an Atlas finding.
- **Load phase is deterministic:**
  - Run 1 and Run 2 counted 23,806,536 and 23,806,264 lookups before the menu, with the same top callers and counts within 0.01 %.
  - Exactly **1,005** lookups used a full index ≥ the loaded count (`0xDA`), **all null**, all before the main menu, in both runs.
  - The acceptance criterion "every lookup above the loaded count returns null" holds.
- **Index spaces (end of Run 2):**
  - full: 62,019,062 (94.5 %, 7.5 % null);
  - light `FE`: 3,204,530 (4.9 %);
  - runtime `FF`: 371,099 (0.6 %, 34 % null).
  - **Light and runtime-created IDs go through the same function** (bottleneck B3: all three spaces share one lookup).
- **Threads** (an assumption of mine corrected):
  - The proposal called the `PostPostLoad` thread the "main thread". **It made none of the 23.8 M load-phase lookups**, and `GameLoaded` was reported on another thread.
  - After a save loads, the `PostPostLoad` thread makes about 40 % of lookups, and every `PreSaveGame` summary ran on it. That fits it being the game-loop thread, with data loading on other threads. This is a strong hypothesis, not confirmed.
  - **Confirmed:** the lookup is called on several threads at once, during load and in play. Any future translation in this path must be thread-safe.
  - Fixed in 0.10.1: the field is now `Install thread`, and summaries log the reporting thread's ID.
- **Callers:**
  - 540 distinct before the menu, 902 by the end of Run 2, no caller-table overflow.
  - All of the top 25 are in `Fallout4.exe`. The busiest: return RVA `0x00152C6D` (17 M calls; just before the lookup at `0x00152C90`, so probably a wrapper), `0x012E2925` (9.7 M, grows during play), and `0x001188FA`/`0x00118D2D` (3.8 M and 3.6 M, load phase only).
  - Callers in other DLLs, if any, were below the top 25 and not logged. Fixed in 0.10.1: every caller outside the exe is listed.
- **Not yet answered:**
  - **Overhead:** Run 2 (176,690 ms) and Run 3 (127,445 ms) loaded **different** saves, so they cannot be compared. Run 4 must load the same save as Run 3.
  - **The 1,005 out-of-range lookups:** which callers make them. Candidates (hypotheses): plugins referencing masters that are not loaded, or IDs looked up before load-time translation (B6). This is a lead for the translation research.
- **Status changes:**
  - A3: hook stable across one 45-minute session with 131.7 M lookups; Run 4 pending.
  - FN-0001: first caller data recorded (RVAs only; identities unknown).

## 2026-12-14 · RL-0018 · Lookup trace (A3) Run 3 again and Run 4: startup overhead small; save load slower with the hook on, not yet explained

- **Setup:**
  - AtlasDiagnostics 0.10.3, original Steam install, the same mod list as RL-0017.
  - Run 3 again with `bTraceLookup=0`, then Run 4 with `bTraceLookup=1`. Both loaded `Save2_…_Commonwealth_000049`, played, and quit normally with an exit save.
  - Papyrus logs from both runs were supplied, which split the save load into phases.
- **Timings (Atlas log):**

  | Measure | Run 3 again (off) | Run 4 (on) | Difference |
  |---|---|---|---|
  | Plugin load → `PostPostLoad` | 3,771 ms | 2,825 ms | −25 % (before the hook exists; disk caching) |
  | `PostPostLoad` → `GameDataReady` | 273,819 ms | 277,737 ms | **+1.4 %** |
  | `GameDataReady` → `GameLoaded` | 49,808 ms | 54,837 ms | +10 % |
  | Save load (`PreLoadGame` → `PostLoadGame`) | 95,579 ms | 214,481 ms | **+124 %** |

  - The first Run 3 (off, RL-0017, same save) took 127,445 ms to load the save, so two hook-off loads of this save differ by a third.
- **Save-load phases (Papyrus log):**

  | Run | "VM is freezing" → "Loading game..." | "Loading game..." → "VM is thawing" |
  |---|---|---|
  | First Run 3 (off) | 121 s | 18 s |
  | Run 3 again (off) | 90 s | 16 s |
  | Run 4 (on) | **209 s** | 17 s |

  - **All the extra time is in the phase before Papyrus reads its save data.** The Papyrus part itself is unchanged.
- **Why per-lookup cost does not explain it (confirmed arithmetic):**
  - The save load made about **6.2 M lookups** (23.8 M at `GameLoaded`, 30.0 M at `PostLoadGame`), mostly on one thread (21828, which reported `PostLoadGame`).
  - Startup gives an upper bound on the hook's cost: about 4 s extra over 23.8 M lookups, roughly 165 ns each. At that rate the save load would gain about 1 s, not 119 s.
  - Even at 1 µs per lookup (heavy contention on the shared counters across threads), it would be about 6 s.
- **Status of the slowdown:** **unexplained.** Candidates, none confirmed:
  1. **Variance:** hook-off loads of the same save already ranged 90–121 s in this phase. One pair can't separate the hook from disk caching, background work or what the game was streaming.
  2. **An interaction not yet understood:** for example, the trace's writes to shared memory slowing the loader's threads in a way the call counts don't show.
  3. **Something outside Atlas** that happened only in Run 4.
  - Per the acceptance rule (TESTING §4.4: more than +10 % must be explained before any further hook), **no further hook is proposed until this is resolved.**
- **Stability (confirmed):**
  - 7 summaries, `Entry intact: yes` in every one; the last counted **68,832,176** lookups. Normal quit.
  - Together with RL-0017: two in-play sessions with the hook on, no crash, the entry never changed.
- **Out-of-range lookups (the 0.10.2 samples answer RL-0017's open question):**
  - The 1,005 lookups above the loaded count (`0xDA`) are **two indices only**, all null:
    - `0xF0`: 2 lookups, ID `0xF00048A8`, from `Fallout4.exe+0x481F36`;
    - `0xF6`: 1,003 lookups, IDs `0xF6000F85` … `0xF6039391`, first from `Fallout4.exe+0x119DA2`, latest from `+0x481F36`.
  - No light lookup went above the loaded light count (`FE:2DD`).
  - **Hypothesis:** `0xF0`/`0xF6` are not real load-order indices. They look like IDs whose top byte was never translated, or that use a reserved range (B6). The two callers are the place to look. Unverified.
- **Threads (confirmed):** 7 threads called the lookup during data load, 24 over the whole session. The busiest load thread (33896, about 12 M lookups) reported `GameLoaded`. Every `PreSaveGame` summary ran on the install thread, as in RL-0017.
- **Callers:**
  - **Inside the exe**, the top callers are direct calls, and their containing functions now resolve through `.pdata`:
    - `0x152C6D` in `0x152C60` (+13): a thin wrapper just before the lookup, 24.3 M calls;
    - `0x12E2925` in `0x12E28C0`, 13.4 M (grows during play);
    - `0x1188FA` in `0x118750` and `0x118D2D` in `0x118C50`, load phase only;
    - `0x776463` reaches the lookup through `0x76C940` (a tail jump);
    - `0x3ECB13` in `0x3EC620`.
  - **Outside the exe:** 37 call sites in 14 DLLs call the lookup directly. By call sites: PRKF (8), f4ee (7), f4pm (4), XDI (4), RustyFaceFix (3), MagicSystemFixes, ClassicHolsteredWeapons, BulletCountedReload, AtmosphereP0, AmmoHasWeight (2 each), SUP_F4SE, PipboyTabs, FacialExpressionAndEyeTrackingEngineFixes, CustomScaleFix (1 each).
  - **This is the first list of mods that any change to form-ID handling would affect directly (E5).**
- **Status changes:**
  - A3: stable; startup overhead +1.4 % on data load. The save-load slowdown is open, and more off/on pairs are needed.
  - B6: two concrete callers for the out-of-range IDs.

## 2026-12-16 · RL-0019 · Lookup trace (A3) Runs 5–8: the trace's cost is measured at 0.03 % of a save load; RL-0018's slowdown was load-time variance

- **Setup:**
  - AtlasDiagnostics 0.10.5 (times its own work; `Clock:` on F4SE message lines), original Steam install, the same mod list.
  - Order chosen so disk caching favours neither side: Run 5 hook on, Run 6 off, Run 7 off, Run 8 on.
  - Each run was a fresh launch that loaded `Save2_…_Commonwealth_000049` and then quit.
- **Timings:**

  | Run | Hook | Data load (`PostPostLoad` → `GameDataReady`) | Menu (`GameDataReady` → `GameLoaded`) | Save load |
  |---|---|---|---|---|
  | 5 | on | 228,890 ms | 45,065 ms | 160,550 ms |
  | 6 | off | 212,915 ms | 44,052 ms | 111,303 ms |
  | 7 | off | 211,686 ms | 42,921 ms | 161,680 ms |
  | 8 | on | 212,879 ms | 44,557 ms | 163,032 ms |

  - Run 5 was the session's first launch: plugin load to `PostPostLoad` took 4,375 ms against about 2,170 ms in Runs 6–8, which fits a cold disk cache. Runs 6–8 have equal data-load times with the hook on or off.
  - **Two hook-off loads of the same save, back to back, took 111 s and 162 s.** Across RL-0017 to RL-0019 the hook-off save loads range from 96 s to 162 s, and the hook-on loads from 161 s to 214 s.
- **Measured cost of the trace (confirmed, from the detour's own time stamps; clock calibrated at 4,691 MHz):**
  - **During the save load** (Run 5 / Run 8): 5.47 M / 5.48 M lookups, **149 ms** in total inside the original lookup and **55 ms** recording, summed over all threads. Recording is **0.03 %** of the save load.
  - **Over startup:** 23.8 M lookups, 889 ms inside the lookup, 319 ms recording, about **13 ns of recording per lookup**.
  - So the save load does not spend its time in form lookups (0.15 s of 160 s), and the trace adds a fraction of a second at most. My RL-0018 estimate (about 165 ns per lookup, from the difference in startup times) was too high: that difference was variance too.
- **Lining up with Papyrus (0.10.5 clock):**
  - `PreLoadGame` arrives in the same second as Papyrus's "VM is freezing".
  - `PostLoadGame` arrives about 4 s after "Loading game..." and before "VM is thawing".
  - So `Save load time` covers the long pre-Papyrus phase, and that phase is where the variance lies, with the hook on or off (Run 6: 107 s, Run 7: 157 s).
- **Stability:** entry intact in every summary (Run 5: 2 of 2, Run 8: 3 of 3). Normal quits.
- **Conclusion for RL-0018:**
  - The +124 % in Run 4 was not caused by the trace. The direct cost is measured at 0.03 %, and a hook-off run (Run 7) was as slow as the hook-on runs.
  - The rule "more than +10 % must be explained before any further hook" is met: explained as variance in the engine's pre-Papyrus load phase, with the trace's own share measured.
  - **Open, not an Atlas matter:** what makes that phase vary between 96 s and 162 s on this setup. Unknown.
- **Status changes:**
  - A3: acceptance met. The hook installed and was stable in every hook-on run (RL-0017 to RL-0019). Its cost is measured, and it is about 13 ns of recording per lookup.

## 2026-12-17 · RL-0020 · The GOG 1.10.163.0 executable is readable on disk and matches the Steam game's in-memory code at TESForm::LookupByID

- **Executable:** the user's GOG Galaxy install, "Fallout 4 GOTY".
  - `atlas-inspect version` reports `1.10.163.0 (Old Gen)`.
  - SHA-256 `5B2A58004F1856E51235132AB304B20C1434017067703E4282E8B0D5BC539623`. This differs from the Steam exe (`55F57947…9C36`), as expected: the Steam file carries the SteamStub wrapper (RL-0011).
- **Test:** `atlas-inspect signature` on the GOG file **on disk**, with the recorded `TESForm::LookupByID` signature. That signature is 32 bytes with 8 wildcards, taken from the Steam game's decrypted in-memory code (RL-0016).
- **Result: match at RVA `0x00152C90`** (confirmed). So:
  - **the GOG file's code is readable on disk** at that point (CONFIRMED). The Steam file's code there is encrypted on disk (RL-0011);
  - **the GOG build has the same bytes at the same RVA as the running Steam game** at this function (CONFIRMED, one site).
- **Strong hypothesis, not confirmed:** the GOG and Steam 1.10.163.0 builds share their code layout, i.e. the Steam build is the same code inside the SteamStub wrapper. One site is not enough to rely on everywhere.
- **Checks planned before relying on GOG-derived RVAs:**
  1. The 0.10.6 caller code dumps (decrypted Steam memory, TESTING §4.4 step 9a) are compared byte for byte with the same RVAs in the GOG file: several kilobytes at independent sites.
  2. Every function found through the GOG file is still verified in the running Steam game (signature in memory) before any Atlas use. **Per-executable rule kept:** the GOG SHA is **not** added to `1.10.163.0.executables.tsv`. It has not been run with AtlasDiagnostics, and its addresses are not assumed to be shared.
- **Consequence for the research plan (A1, A4 §7):** FERS static analysis is usable again, on the GOG file. This unblocks:
  - the loader (where the 254-plugin limit is enforced);
  - the load-time ID translation (B6);
  - the save code (B8);
  - `GetFormFromFile` (B9).
  - Next step: a full FERS analysis of the GOG exe, then string searches and xrefs.

## 2026-12-17 · RL-0021 · Save file plugin table found: 8-bit full count, 16-bit light count, sized by a 32-bit length

- **Input:** a copy of one of the user's saves (71,519,746 bytes; character "Kitt", "Commonwealth"), scanned with `atlas-inspect savescan` (0.10.8). The scan is layout-free and reads only the copy.
- **Observed:**
  - The file starts with `FO4_SAVEGAME`.
  - **Run 1:** 218 full-plugin names, `Fallout4.esm` … `Dummy_Plugin_18.esp`, at `0xF008C`. The byte just before it is `0xDA` = 218.
  - **Run 2:** 733 light-plugin names, `ccbgsfo4001-pipboy(black).esl` … `Multiplexer_Patch.esp`, at `0xF1386`, right after run 1. The two bytes just before it are `DD 02` = 733 (16-bit, little-endian).
  - The four bytes before the full count are `2F 5F 00 00` = `0x5F2F`. That is exactly the distance from the full-count byte (`0xF008B`) to the end of the light list (`0xF5FBA`).
  - Both counts equal the loaded counts observed in game (RL-0015: 218 full + 733 light).
  - 241 further runs of plugin names appear later in the file (`0xA5707D` onward), mostly single names inside other data, such as script state. They are not part of the table.
- **Confirmed (one save, values cross-checked against the game):** the save's plugin table is:

  ```
  uint32  plugin-info size (bytes that follow, through the end of the light list)
  uint8   full plugin count
          count x (uint16 length + name)
  uint16  light plugin count
          count x (uint16 length + name)
  ```

- **B8 (BOTTLENECKS) → partly confirmed:** the save's full plugin list has an **8-bit count**, so it cannot name more than 255 full plugins. The light list has a 16-bit count. How form IDs are stored in the rest of the save is still UNKNOWN.
- **Consequence for A4 (T1, index sharing):** consistent with the design.
  - Plugins beyond 254 share an engine slot, so they would not appear in the engine's full array, nor (strong hypothesis) in this table.
  - Atlas must record them in its own co-save, as the design already says. The `.fos` stays untouched.
  - Open: how the engine resolves a save's form IDs against this table on load. That is the save half of B6.
- The header before the table also matches a common string form: 16-bit length + text ("Kitt", "Commonwealth", a play-time string). Not needed now, so not analysed further.

## 2026-12-17 · RL-0022 · First FERS string leads in the GOG 1.10.163.0 exe: GetFormFromFile, Plugins.txt, the save header

- **Source:** FERS (Ghidra light analysis) of the GOG exe (RL-0020), Cross References → String text. Screenshots from the user.
- Addresses are VAs at the default base `0x140000000`, so **RVA = VA − 0x140000000**.
- **Status: located in the GOG file only.** The GOG/Steam code identity is a strong hypothesis (RL-0020), so none of these is used by Atlas until it is checked in the running Steam game.

| String | String VA | Referenced from | In function (RVA) | Lead for |
|---|---|---|---|---|
| `GetFormFromFile` | `0x142D9DA20` | `0x1413C3073`, `0x1413C309E` | `0x013C22C0` | B9: probably the Papyrus native registration for the `Game` script; the native's own function should be passed next to the name |
| `%sPlugins.txt` | `0x142C4BF10` | `0x1400462EC`, `0x140046356`, `0x14004662F`, `0x141B5A49F` | `0x000462D0`, `0x00046330`, `0x00046610`, `0x01B5A370` | the plugin list reader: where the load order is read, and possibly limited |
| `Master file version too old. Must…` | `0x143079840` | 1 reference (not yet listed) | — | the TESFile master/header checks in the loader |
| `FO4_SAVEGAME` | `0x142D37668` | `0x140CE8D5D`, `0x140CE8D76`, `0x140CE9160 +` | `0x00CE8D40`, `0x00CE9160` | B8: save header write and read; the plugin table (RL-0021) should be written next to it |

- `loadorder.txt`: no match (Fallout 4 uses `Plugins.txt` only, as expected).
- **No match:** `.fos`, `TESDataHandler`, `TESFile`. FERS's string list holds plain strings. RTTI type names (`.?AV…@@`) are not in that list, and the save extension is evidently built another way.
- **`too many`:** 26 matches, all from bundled libraries (a script VM, PNG, threading, UI). **None mentions plugins, masters or files.** Weak evidence (absence of a message) that the 254-plugin limit is **not** reported through a text error. It may sit silently in an 8-bit index. UNVERIFIED.
- **Next:**
  1. The decompiled text of these functions.
  2. FERS's Atlas Research "Plugin indexing" findings on the GOG profile: writes to `TESFile +0x370/+0x372` and `>> 24` patterns, which lead to index assignment and B6.

## 2026-12-17 · RL-0023 · Decompiled text of the RL-0022 functions (GOG 1.10.163.0)

- **Source:** FERS Function Explorer (Ghidra decompiler) on the GOG exe, pasted by the user.
- **Status:** read from the GOG file only. These are candidates, not confirmed addresses for Steam. Nothing here is used by Atlas.

| Function (VA) | What it does (from the decompiled text) | Limit or index logic? |
|---|---|---|
| `0x1400462D0` | Builds the `<user folder>Plugins.txt` path. `DAT_145EDB530` is the per-user folder prefix. | No |
| `0x140046330` | **Writes** `Plugins.txt`. Clears the read-only bit, writes the header `# This file is used by Fallout4 to keep track of your downloaded content…`, then one line per file in a pointer array (data at `+0x00`, `uint32` count at `+0x10`). A file is written when its `+0x358` field is non-zero and a name check on `+0x70` fails. It is prefixed `*` when `FUN_140132040(file)` is true. | No count check |
| `0x140046610` | **Reads** `Plugins.txt` with `fgets` (512-byte lines). Skips `#` lines; with `param_2` set it keeps only `*` (active) lines. It interns each name and appends it to an array if not already present. | **No count limit when reading** |
| `0x140CE8D40` | **Writes the save header:** `FO4_SAVEGAME`, then version, save number, player name, level, location, game time, race, sex, current and needed XP, file time, and screenshot width/height, then the screenshot. | No plugin table here (it is written elsewhere) |
| `0x1413C22C0` | Registers the Papyrus `Game` script natives. **`GetFormFromFile` → native `0x1413C10A0`**. **`IsPluginInstalled` → native `0x1413C1B10`**. Also `GetForm` → `0x1413C5850`. | Leads to the next step |

- **Strong hypothesis:** the file object keeps its file name at `+0x70`. The `+0x358` field and `FUN_140132040` decide whether a file is listed and marked active. Field meanings are UNVERIFIED, so Atlas must not use these offsets.
- **Finding:** the 254 limit is **not** in the Plugins.txt reader or writer. It must sit where the loader turns the list into slot indices (B6), or in the data structures themselves.
- **Next:**
  1. Decompile `0x1413C10A0` (GetFormFromFile native). It should turn a plugin name plus local ID into a form ID: `index << 24` for full plugins, `0xFE << 24 | light index << 12` for light ones. This is the B9 site.
  2. Decompile `0x1413C1B10` (IsPluginInstalled). It should call the engine's lookup-plugin-by-name function.
  3. In Function Explorer, list the callers of `0x140046610` (the reader). The caller is the load-order builder, where the slot index should be assigned.

## 2026-12-17 · RL-0024 · The GetFormFromFile chain, the Plugins.txt callers and the plugin-index pattern scan (GOG 1.10.163.0)

- **Source:** FERS on the GOG exe: decompiled natives, the Calls tab, Address verification and the "FormID / plugin-index patterns" scan (423 functions scoring at least 3, out of 209,369). Screenshots and text from the user.
- **Status:** GOG file only. These are candidates. Nothing here is added to an address database or used by Atlas until it is checked in the running Steam game.

### The GetFormFromFile native (`0x1413C10A0`) and IsPluginInstalled (`0x1413C1B10`)

```
name = string(arg)
file = FUN_140115390(DAT_1458CF080, name)   // both natives
if file && FUN_140130540(file):             // both natives
    FUN_140131FA0(file, &id)                // GetFormFromFile only: local ID -> runtime ID
    return FUN_140152C90(id)                // TESForm::LookupByID (verified RVA 0x152C90)
return none
```

- `DAT_1458CF080`, RVA `0x058CF080`, is the location FERS's Address verification reports for **TESDataHandler::Singleton**. It is used here as the first argument of a lookup by name.
- **Strong hypotheses:**
  - `0x115390` is **lookup plugin by name**.
  - `0x130540` is **is the plugin loaded/active**.
  - `0x131FA0` turns **a file plus a local ID into a runtime form ID**.
- **Independent support for `0x131FA0`:** it scores 9 in the pattern scan: the light prefix `0xFE000000`, the TESFile index fields `+0x370`/`+0x372`, index-compose (`SHL 0x18`), the light-index shift (`0xC`) and the `0xFFF` mask. This is the B9 site, and the natural place for the T1 "index sharing" translation.
- The chain ends in the already verified LookupByID. That is a second, independent cue that the GOG and Steam layouts match at `0x152C90`.

### Who reads Plugins.txt (callers of `0x140046610`)

| Caller | Call sites |
|---|---|
| `0x140117D80` | `0x140117DEE`, `0x140117E33` (twice) |
| `0x140B5F510` | `0x140B5F851` |
| `0x140B74050` | `0x140B7408A` |
| `0x140D41CB0` | `0x140D41D0E` |
| `0x140D41F30` | `0x140D41F8E` |

- `0x117D80` sits in the same address cluster as the TESDataHandler file functions found by the scan:
  - `0x115390` (lookup by name);
  - `0x1156A0`, `0x115740` and `0x1158C0`;
  - `0x116C20`, `0x11AE30` and `0x11B8C0`.
- **Strong hypothesis:** `0x117D80` builds the load order. That is where slot indices are handed out, and the likeliest site of the 254 limit.

### The pattern scan: top candidates

| Score | Function | Matching instructions or patterns | Reading |
|---|---|---|---|
| 10 | `0x14036A220` | `TEST EAX,0xFF000000`; `AND EBP,0xFFFFFF`; `SHR ECX,0x18`; `CMP ECX,0xFE`; `SHR EAX,0xC`; `AND EAX,0xFFF`; `CMP [RDX+0xFE8]` / `MOV RAX,[RDX+0xFD8]`; `CMP [RDX+0xFD0]` / `MOV RAX,[RDX+0xFC0]` | **form ID → owning file.** Light (`0xFE`) IDs index an array at `+0xFD8`, bounds-checked against a 32-bit count at `+0xFE8`. Full IDs index an array at `+0xFC0`, count at `+0xFD0`. |
| 9 | `0x140131FA0` | light-prefix, tesfile-index, index-compose, light-index, light-local | local → runtime form ID (see above) |
| 7 | `0x14011AE30`, `0x140179780`, `0x1406135D0` | datahandler-files, light-compare, index-extract, light-index, light-local | same shape as `0x36A220` (ID → file) |
| 7 | `0x1401304E0`, `0x140132B60` | tesfile-index, light-compare, index-compose, local-mask | likely ID adjustment against a file's masters while loading (B6) |
| 5 | `0x142809EE0`, `0x14280A160`, `0x14280A3C0`, `0x142809160` (score 3) | **full-limit (`CMP …,0xFD`)**, index-compose/extract, local-mask | the only functions comparing with the last full slot: candidate limit checks |

- **Strong hypothesis (TESDataHandler layout, GOG):** the loaded-file collection is two arrays.
  - Full files: data at `+0xFC0`, `uint32` count at `+0xFD0`.
  - Light files: data at `+0xFD8`, `uint32` count at `+0xFE8`.
  - That fits FERS's `+0xFB0..+0xFF0` "datahandler-files" range.
- **Consequence for A4:** the counts are 32-bit. The 254 ceiling comes from the **8-bit index inside the form ID** (`SHR 0x18`, `CMP 0xFE`) and the 8-bit `TESFile +0x370` index, not from the array sizes. This is consistent with T1: Atlas can keep extra files out of the engine's arrays and translate IDs at `0x131FA0`/`0x36A220`-style sites.
- **Address verification (FERS) on the GOG profile:**
  - `TESForm::LookupByID` `0x152C90` was verified.
  - `TESDataHandler::Singleton` `0x58CF080` was located.
  - Three old rejected entries (`0x3C2F30`/`0x3C2F70`/`0x3C2F90`) stay rejected and unused.
  - The new `0x115390` lookup-by-name candidate replaces nothing until verified.

### Next
1. Decompile `0x140117D80` (load-order builder?), `0x140131FA0` (local → runtime) and `0x14036A220` (ID → file).
2. Decompile `0x142809EE0` (one of the `0xFD` comparisons) and `0x1401304E0` (load-time ID adjustment?).
3. Later, on Steam: a read-only check that the bytes at these RVAs match GOG, through the existing caller-dump/signature path. No hooks.

## 2026-12-17 · RL-0025 · Load-order builder, the local → runtime ID function and the index setter (GOG 1.10.163.0)

- **Source:** FERS decompiler text of the RL-0024 candidates, from the user.
- **Status:** GOG file only. These are candidates; nothing is used by Atlas until it is checked in the running Steam game.

### `0x140131FA0`: file-local ID → runtime form ID (B9 core)

```
id.byte3 = 0
if !(file[+0x334] & 0x200):          // not a light (ESL) file
    id |= byte(file[+0x370]) << 24   // 8-bit full index
else:
    id = (id & 0xFFF) | 0xFE000000 | ushort(file[+0x372]) << 12   // 16-bit light index
```

- **Strong hypothesis (GOG layout):** the TESFile fields are:
  - `+0x334`: flags, where bit 9 (`0x200`) is the light flag (the same value as the ESL flag in the plugin header);
  - `+0x370`: `uint8` full index;
  - `+0x372`: `uint16` light index.
- This is the exact function T1 would translate around, either for files sharing a slot or after it.

### `0x1401304E0`: set a file's full index

```
file[+0x330] = (file[+0x330] & 0x00FFFFFF) | index << 24
file[+0x370] = index                 // the argument is a byte
if file[+0x50] && DAT_1458D3360 && index != 0xFE:
    FUN_141B55BD0(file[+0x50], DAT_1458D3360, index)
```

- The index argument is one byte. **This is where the 8-bit limit is structural.** The caller that loops over the load order and hands out indices is the next target.
- Unknown: what `+0x330` holds (an ID base with the index in its top byte), and what `FUN_141B55BD0` registers per index.

### `0x140117D80`: builds the load order

1. It reads `Plugins.txt` twice: all entries, and (unless `param_2`) the `*` active entries.
2. The TESDataHandler file list at `+0xFB0` is a singly-linked list (item at `+0xFB0`, next node at `+0xFB8`). Files are matched by name at `TESFile +0x70` with `_stricmp`.
3. **Order built:**
   - 7 built-in names, `FUN_14292BCA0(0..6)`: the base game plus six DLC;
   - then a counted list, `FUN_14292BA90`/`FUN_14292BB30`: likely the Creation Club list;
   - then Plugins.txt entries where `FUN_140131F50` is true (likely "is master"), then other such files;
   - then Plugins.txt entries where it is false, then the rest.
   - Built-in and Creation Club files are forced active with `FUN_140132020(file, 1)`; Plugins.txt `*` entries are set active the same way.
4. It rebuilds the `+0xFB0` list in that order, then calls **`FUN_140116460(TESDataHandler)`**, then `FUN_14012F7E0(file, list, 0)` for each file. The latter is likely master resolution.
- **No count check in this function.** The indices are evidently assigned later. `FUN_140116460` is the prime candidate.

### `0x14036A220`: a consumer, not the limit

- It builds `PreCombined\<plugin name>\%08X_%08X_OC.NIF` and `%08X_Physics.NIF` paths.
- It takes the owning file from the form ID through the TESDataHandler arrays:
  - light (`0xFE`): data `+0xFD8`, `uint32` count `+0xFE8`;
  - full: data `+0xFC0`, `uint32` count `+0xFD0`;
  - in both cases an index at or past the count skips the plugin folder.
- **This confirms the array layout from RL-0024 (GOG).**
- **A4 note:** precombined meshes are keyed by plugin name plus the 24-bit local ID. Under T1 a file in a shared slot must resolve to its own name here. That is a T1 boundary to test.

### `0x142809EE0`: not the limit

- It walks a list of form IDs. For IDs in slot 0 or `0xFD` it handles them directly. For others it **tries every index 1..`DAT_14672228A`** (skipping `0xFD`) with `local | i << 24`.
- The subsystem is unidentified (`0x1428…`, with a per-entry flag at `+0x108`). It is a brute-force index loop, so another site that assumes indices are bytes. Low priority, but it would need review under T1.

### Next
1. Decompile `0x140116460`: likely the index assignment and the build of the `+0xFC0`/`+0xFD8` arrays.
2. The callers of `0x1401304E0` (the index setter): the assignment loop should be among them.
3. Decompile `0x140131F50` (is master?), `0x140130310`, `0x140132020` (set active) and `0x14012F7E0`.

## 2026-12-17 · RL-0026 · Master ordering, TESFile flags and the callers of the index setter (GOG 1.10.163.0)

- **Source:** FERS decompiler text and the Calls tab, from the user.
- **Status:** GOG file only. These are candidates.

### TESFile fields (strong hypotheses, GOG layout)

| Offset | Meaning | Evidence |
|---|---|---|
| `+0x070` | file name | `_stricmp` matches in `0x117D80`, `0x12F7E0` |
| `+0x334` | flags: bit 0 = master (`0x131F50` returns it), bit 2 = active (`0x132020` sets `|4`, clears `&~0xC`), bit 9 = light (`0x131FA0`) | the decompiled getters and setters |
| `+0x338` | list of master names (linked: value, next) | `0x130310` and `0x12F7E0` walk it |
| `+0x358` | master count | `0x12F7E0` sizes an array from it |
| `+0x360` | resolved master `TESFile*` array | filled by `0x12F7E0` |
| `+0x370` / `+0x372` | full index (`uint8`) / light index (`uint16`) | `0x131FA0`, `0x1304E0` |

### Functions

- `0x130310`: true when every listed master is found by name (`0x115390`). It is the "masters present" check used by the load-order builder.
- `0x12F7E0`: resolves the master names into the `+0x360` array of file pointers. A missing master leaves a null entry and returns false.
- `0x116460`: reorders the TESDataHandler file list so that each master file's own masters come before it (a dependency sort). **It has no count check and does not assign indices.**

### The index setter's callers (where indices are assigned)

| Caller | Call sites into `0x1304E0` |
|---|---|
| `0x1401158C0` | `0x1401158FE`, `0x140115920` |
| `0x140116C20` | `0x140116E2B`, `0x140116E7E`, `0x140116F0F`, `0x140116F29` |
| `0x14011B8C0` | `0x14011C36C`, `0x14011C380` |

- All three also scored in the pattern scan for tesfile-index plus datahandler-files (RL-0024).
- **Strong hypothesis:** `0x116C20` is the main assignment pass (four set-index sites) that also builds the `+0xFC0`/`+0xFD8` arrays. If the engine has an explicit 254/255 check, it is most likely there.

### Next
- Decompile `0x140116C20`, `0x1401158C0` and `0x14011B8C0`.

## 2026-12-17 · RL-0027 · Index assignment found: no bounds check, the 254 limit is implicit (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140116C20`, `0x1401158C0` and `0x14011B8C0`, from the user.
- **Status:** GOG file only. The TESDataHandler/TESFile offsets used here match Atlas's existing read-only observer (`pluginmanager/observer.hpp`). On Steam that observer reads 218 full plus 733 light files with every index equal to its array position (RL-0015). That cross-checks the layout at runtime. The **code** paths below are still GOG-only.

### `0x140116C20`: the data loader's index assignment pass (strong hypothesis: TESDataHandler load files)

`param_1` is the TESDataHandler; Ghidra shows `undefined**`, so slot `n` is offset `n*8`.

| Slot | Offset | Meaning |
|---|---|---|
| `0x1F4` | `+0xFA0` | set to `0xFF000800`: the next runtime (created) form ID |
| `0x1F5` | `+0xFA8` | the "active file", kept out of the arrays until the end |
| `0x1F6` | `+0xFB0` | file list (head, then next at `+0xFB8`) |
| `0x1F8`–`0x1FA` | `+0xFC0` data, `+0xFC8` capacity, `+0xFD0` count | full files |
| `0x1FB`–`0x1FD` | `+0xFD8` data, `+0xFE0` capacity, `+0xFE8` count | light files |

```
for file in list:                       // pass 1
    if active(file) && !mastersOk(file): fail the whole load
for file in list where active(file):    // pass 2
    if isActiveFile(file): remember it at +0xFA8; continue
    if file already in the full array: skip
    if !light(file):
        i = full.push(file)              // 32-bit position
        SetIndex(file, i & 0xFF)         // 0x1304E0, byte
        file[+0x372] = 0
    else:
        i = light.push(file)
        SetIndex(file, 0xFE)
        file[+0x372] = (uint16) i
then: sum record counts (+0x32C), load stages (0x119E80, 0x120C80), finish (0x11B070)
```

- **Confirmed in the GOG code: there is no count check.** A full file's index is its array position truncated to a byte (`& 0xFF`).
  - The 255th full plugin (position `0xFE`) would get index `0xFE`, the light-plugin marker.
  - The 256th (`0xFF`) would get the runtime-form prefix.
  - The 257th would wrap to `0x00` and collide with `Fallout4.esm`.
  - Light files get a 16-bit index, but only 12 bits fit in a form ID (`0x131FA0`), so the 4097th light file wraps the same way.
- This explains RL-0022: there is no "too many plugins" message. **The limit is not enforced by the engine at all.** It is a silent collision; mod managers and the community enforce 254.
- **A4 consequence:** the pass-2 loop (call sites `0x140116E2B` full, `0x140116E7E` light) is where T1 would decide a file's slot. This is now the precise candidate site.
  - **Key T1 risk, made concrete:** form ID → file lookups index the array by the ID's byte (RL-0024, `0x36A220`). So a file sharing a host's slot would resolve to the **host** file wherever the engine asks "which file owns this form" (precombine paths, plugin names, save data).
  - Each such reader is a T1 boundary to handle or accept.

### `0x1401158C0`: add one file to the arrays

- If the file is not already in the full array, it gives it the next index (`0x126CE0` for full, `0x126D40` for light), with the same byte truncation.

### `0x14011B8C0`: load one plugin by name at runtime

- It appends `.esp` when missing and finds or creates a TESFile (`0x3C0` bytes, path `Data\`). It appends the file to the list and array with the same `& 0xFF` index, then reloads affected references and cells.
- It looks like a debug or console reload path. It is a third index-assignment site T1 would need to cover or block.

### Atlas follow-up (proposed, not implemented)

- The observer already flags `compileIndex != position`, which catches wrap-around from the 257th file on. It does **not** flag positions `0xFE` and `0xFF` (index equals position, but the index is a reserved prefix).
- An explicit read-only "over the full-plugin limit" diagnostic (full count > 254) would report the silent collision. Read-only, using offsets the observer already validates on Steam.

## 2026-12-17 · RL-0028 · Out-of-range lookup callers decoded from the running Steam game (TESTING §4.4 step 9a)

- **Source:** the user's AtlasDiagnostics.log (0.10.8, `bTraceLookup=1`; no `Plugin limits` line, so the 0.10.9 warning was not yet installed) and Papyrus.0.log, 12/17/2026. Disassembled offline with `atlas/tools/caller-dump/disasm.py` at base `0x140000000`.
- **Session:**
  - Main menu, one save load (86.2 s), play with several saves.
  - The hook stayed installed and intact (`Entry intact: yes` at every summary) through 118.7 million lookups and 885 distinct callers, with no crash.
  - Recording cost during the save load: 55.6 ms (0.06 %). That confirms RL-0019.
- **Out-of-range lookups:** unchanged from RL-0018/0019. There are exactly 1,005, all during data loading (already complete at the main-menu summary), and all return null.
  - `0xF0`: 2, ID `0xF00048A8` twice, from `+0x481F36`.
  - `0xF6`: 1,003, from `+0x119DA2` (308) and `+0x481F36` (695).
  - First IDs: `F6000F85 F60010B2 F6001191 F60022BA F600244C F600266A F6002B8D F600E2A0 F6014A61 F6014C48 F6014CA3 F601505D F6016187 F60162DB F6016D4F F601708D`.
  - None of these IDs appears in Papyrus.0.log.

### Caller 1: function `0x119D70` (Steam memory, 154 bytes, fully dumped)

```
bool fn(?, TESFile* file /*rdx*/, Record* r /*r8*/)
    if !r: return true
    switch r[+0x0C]:                  // a kind field
      case 4, 5, 9: return file && !IsMaster(file)       // call 0x131F50
      case 10:
        form = LookupByID(r[+0x08])   // call 0x152C90 <- the out-of-range lookups
        if form && form[+0x1A] == 0x50 && (form[+0xF4] & 0x10) && !form[+0xD8]:
            form[+0xF4] |= 0x8000; return true
        return false
      default: return true
```

- Its only direct caller is `0x11880A`, inside `0x118750`. GOG's `0x14011B8C0` (RL-0027) calls `FUN_140118750(dataHandler, file, 0)`.
- **GOG/Steam identity, more sites.** The Steam code's `call rel32` targets are `0x152C90` (LookupByID) and `0x131F50`. In the GOG file, `0x131F50` is the TESFile master-flag getter (RL-0026), and it is used here exactly as a boolean on a file. The caller `0x118750` matches GOG's call graph.
  - That makes three more code addresses (`0x131F50`, `0x118750`, `0x119D70`) consistent between the GOG static analysis and the Steam process.
  - **Strong hypothesis:** the 1.10.163.0 GOG and Steam builds share the same code layout. Each address is still checked before any Atlas use.
- **Reading (strong hypothesis):** a per-record check during plugin loading. Kind 10 records carry a raw form ID at `+0x08`, which is looked up as-is. The `F6` IDs that fail are therefore **form IDs stored in some loaded plugin's data** whose top byte is `F6`. No plugin is loaded at index `0xF6` (218 full plugins, `0x00`–`0xD9`), so the lookup returns null, the function returns false, and nothing else happens.
  - These are most likely stale references in a mod, for example left from a plugin that was once loaded at index `F6` in its author's load order.
  - UNVERIFIED: which plugin holds them. xEdit's error check on the load order could find references to `F6xxxxxx`.

### Caller 2: function `0x481C80` (Steam memory, entry and fragment dumped)

- It walks a container with a hash-set visited check (`0x1B10830` hashes, buckets masked by size) over refcounted objects (`lock xadd` on `+0x08`, `test 0x3FF`, release through vtable `+0x08`).
- Per object it obtains a form ID through `0x08BEF0`, looks it up (`0x481F31 call 0x152C90`, null for the `F0`/`F6` IDs), and compares the result with the object's vtable `+0x198` result.
  - GOG's `0x11B8C0` uses the same `+0x198` virtual on references.
- Called from `0x084D87` (in `0x084700`) and `0x3F557B` (in `0x3F54C0`). The subsystem is unidentified.
- **Reading:** another consumer of stored form IDs. Null results are handled (compared, not dereferenced).

### Consequences

- **A3 and the T1 design:** the engine already copes with form IDs naming an index nobody holds: the lookup returns null and both callers handle it.
  - Under T1, IDs in **shared** slots would not be null, so stale references could resolve to a real form of a sharing plugin.
  - The T1 test plan must include a load order with known stale references.
- **Gate §6.1 (B6):** `0x119D70` is not ID translation. It receives IDs that are already in load-order form (or stale). The translation happens before it, in the record loader (`0x118750` and its callees).
- **Next:**
  1. Decompile in FERS (GOG): `0x140118750`, `0x140481C80` and `0x14008BEF0`.
  2. Compare FERS's bytes at `0x140119D70` with the Steam dump above. The dump starts `40 53 48 83 EC 20 B3 01 4D 85 C0 0F 84 80 00 00 00`.

## 2026-12-17 · RL-0029 · First byte-for-byte GOG/Steam match of a whole function; the record loop; the second out-of-range caller

- **Source:** FERS (GOG 1.10.163.0): an Assembly view and control-flow graph of `0x140119D70`, plus decompiler text of `0x140118750`, `0x140481C80` and `0x14008BEF0`. Compared with the Steam memory dump in RL-0028.

### `0x119D70`: identical in both builds (CONFIRMED for this function)

- The GOG file's 154 bytes at RVA `0x119D70` equal the Steam process dump from RL-0028 instruction by instruction, from `40 53 48 83 EC 20 B3 01 4D 85 C0 0F 84 80 00 00 00` to the final `C3`.
- That includes both relative calls: `E8 EE 8E 03 00` (to `0x152C90`) and `E8 60 81 01 00` (to `0x131F50`).
- Equal `rel32` bytes mean the caller **and** both callees sit at the same RVAs in both builds.
- **Status:**
  - CONFIRMED: `0x119D70`, `0x152C90` and `0x131F50` are the same in GOG and Steam 1.10.163.0.
  - Strong hypothesis, now with stronger support: the two builds share the whole code layout.
  - Each address is still checked in the Steam process before Atlas uses it.

### `0x118750`: per-file record loop (GOG)

```
open(file); ...
do:
    kind = FUN_1401312A0(file)                       // the current record's kind
    if kind == 2:  ok = FUN_140119D70(dataHandler, file, record)   // RL-0028 caller 1
    elif kind == 0x59: ... (file[+0x2A8] == -1 / -2 / continuation data)
    else:
        if FUN_140118C50(dataHandler, file, ...):    // load the record into a form
            form = LookupByID(file[+0x2A8])          // the record's form ID, already in load-order form
            if form && type not 0x2D and not 0x40..0x49: register its editor ID (vfunc +0x1D0)
    next = FUN_140130F70(file, 1)                    // advance to the next record
while next
close(file)
```

- **Strong hypothesis:** `TESFile +0x2A8` holds the current record's form ID, which `LookupByID` receives directly. So the file-local → load-order translation (B6) happens when the record header is read, before this loop body runs.
- **Prime B6 candidates:**
  - `0x130F70` (advance and read the next record);
  - `0x132B60`, which scored 7 in RL-0024 for tesfile-index, light-compare, index-compose and local-mask, the shape a master-index translation would have.

### `0x481C80`: follows a chain of references (GOG)

- It starts from an object, reads an ID from its extra data (`+0x100`) through `0x08BEF0`, resolves that to the next object, and repeats. A hash set of visited objects stops loops.
- `0x08BEF0`: takes the value of extra data type `0x36` (`+0x1C`). If that is unset, it falls back to extra data type `0xB3`: it looks up the form at `+0x30`, calls vfunc `+0x198`, gets a handle through `0x411410`, and caches the result in the `0x36` entry.
- With object flag bit 3 clear, the stored value is a **form ID** looked up with `LookupByID`. That is the out-of-range call in RL-0028.
- **Reading:** the `F0`/`F6` IDs are stored in reference extra data and name a plugin index nobody holds. The lookup returns null and the walk ends.
- The extra data type names (`0x36`, `0xB3`) are not identified; no names are assumed.
- **T1 note:** this is the second engine path that would turn a stale ID into a real form under slot sharing. It goes in the T1 test plan, as in RL-0028.

### Next
- Decompile `0x140130F70`, `0x140132B60` and `0x1401312A0`. Find where `+0x2A8` is written and how the master byte is remapped (B6, gate §6.1).

## 2026-12-17 · RL-0030 · Record header fields in TESFile; the per-thread file copy (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140130F70`, `0x140132B60` and `0x1401312A0`, from the user.
- **Status:** GOG file only. The code layout is shared with Steam on the strength of RL-0029, but these addresses have not yet been checked in Steam.

### TESFile current-record fields (strong hypotheses)

| Offset | Meaning | Evidence |
|---|---|---|
| `+0x29C` | record signature (4CC) | compared with two signature constants; `0` means "no header read yet" |
| `+0x2A0` | data size | `+0x2C0 += size + 0x18` |
| `+0x2A4` | record flags | bit `0x1000` is skipped when `param_2` is set (in Bethesda's format, `0x1000` marks an ignored record) |
| `+0x2A8` | form ID | read by the record loop (RL-0029) |
| `+0x2C0` | current file offset | advanced by `0x18` (the 24-byte header) plus the size |
| `+0x2BC` | file size | the loop stops when the offset reaches it |
| `+0x398`/`+0x3A0` | cleared per record | unknown |

### `0x130F70`: next record

- It calls `0x131110` (next entry). While records are flagged `0x1000` it skips them: it advances the offset, seeks the stream at `+0x50` (vfunc `+0x38`), clears the header fields, then calls **`0x132740` (read the header)** and **`0x132830` (process it)**.
- `0x1312A0` uses the same pair when no header is cached, then maps the signature to a form type with `0x1537F0`.
- **Prime B6 candidate:** `0x132830`, called after every header read. Translating `+0x2A8` from file-local to load-order form belongs there or in `0x132740`.

### `0x132B60`: per-key copy of a TESFile (not B6)

- It looks a key up in a hash map on the file. If missing, it allocates a new TESFile (`0x3C0` bytes, through `0x12D740` with the path `+0x174` and name `+0x70`).
- It copies the master flag (`+0x334` bit 0), the **full index** (`+0x370`, with the same top-byte write to `+0x330` as `0x1304E0`, inlined), and the light index (`+0x372`).
- It then resolves the masters, links the root file (`+0x08`), opens the copy and caches it in the map.
- **Strong hypothesis:** a duplicate file handle for parallel reading. That inlined copy of the index is why it scored 7 in RL-0024.
- **T1 note:** a fourth place that writes `+0x370`. It copies the parent's value, so T1 is safe here provided the parent's index is right.
  - **Incomplete (RL-0049 A):** the index is right, but the copy is a different object. A C2 lookup by file pointer must follow `+0x08` to the original first.
- `+0x330` again carries the index in its top byte. Its role (an ID base used during translation?) is still UNKNOWN.

### Next
- Decompile `0x140132830` and `0x140132740`, and `0x140131110` if small.

## 2026-12-17 · RL-0031 · B6 located for record headers: `0x132740` translates each record's form ID (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140132740`, `0x140132830` and `0x140131110`, from the user.
- **Status:** GOG file only. Not yet checked in Steam. Read-only research; nothing in Atlas uses these addresses.

### `0x132740`: read a record header and translate its form ID (B6, record level)

```
read 0x18 bytes from the stream (+0x50, vfunc +0x28) into +0x29C..+0x2B3
if short read: clear header, return 0
if signature != SIG_A (DAT_1436D6810) and != SIG_B (DAT_1436D7038):
    m = byte at +0x2AB                         // top byte of the file-local form ID = master index
    owner = (m < masterCount(+0x358) && masters(+0x360)) ? masters[m] : this file
    if !FUN_1401541F0(formID):                 // some IDs are exempt
        FUN_140131FA0(owner, &formID(+0x2A8))  // local -> runtime, using the owner's index (RL-0025)
return 1
```

- **CONFIRMED (in this code):** the record's master byte selects a file from the **resolved master array** (`+0x360`); an index past the master count means "this file". The ID is then rewritten in place by `0x131FA0` with that file's full or light index.
- **Strong hypothesis:** `SIG_A`/`SIG_B` are `GRUP` and `TES4` (the two record kinds with no form ID to translate; `0x131110` also skips only the header for them). The constants' values are not read yet.
- **Unknown:** which IDs `0x1541F0` exempts (likely hardcoded engine forms, e.g. low IDs).
- **This is B6 for record headers.** Every record's form ID passes through here before the loader (RL-0029) calls `LookupByID`.
- **Consequence for the F6 lookups (RL-0028):** a stale master byte cannot reach `LookupByID` through a record header, because out-of-range bytes become "this file". The `F0`/`F6` IDs must come from **subrecord data** (references inside records), which is translated elsewhere. That second site is still to be located.

### `0x132830`: read a subrecord header (not B6)

- Reads 6 bytes (4-byte type, 2-byte size) into `+0x2B4`/`+0x2B8`, from the stream or, for compressed records (`+0x2A4` flag `0x40000`), from the decompressed buffer at `+0x398` (length `+0x3A0`, cursor `+0x2C4`; `0x132500` decompresses on demand).
- `XXXX` (`0x58585858`) carries a 4-byte size for the next subrecord.

### `0x131110`: step to the next record

- Offset `+0x2C0` advances by `0x18` for the two header-only signatures, otherwise by `size + 0x18`. Stops at the file size (`+0x2BC`, decompiled as `700`). Seeks, clears the header, then calls `0x132740` and `0x132830`.

### What this means for A4 (T1 index sharing)

- `0x131FA0` uses the owner file's index directly. Under T1, a plugin sharing a host's slot gets the host's byte, so its records land at `host << 24 | local` and **collide with the host's own records unless the local ranges are made disjoint.** That remap (local → assigned range) would have to happen at this site, after the owner is chosen. This is now a concrete hook candidate for the A4 proposal, not a guess; it still needs Steam verification and a test plan before any change.
- Subrecord references go through a different path; T1 needs that one too.

### Next
- Show the callers of `0x140131FA0` (FERS "Calls"/xrefs list). Those besides `0x132740` are the subrecord-reference translation sites (B6, reference level).
- Decompile `0x1401541F0`, and read the 4-byte values at `0x1436D6810` and `0x1436D7038`.

## 2026-12-17 · RL-0032 · Callers of the local → runtime converter; the exempt-ID test (GOG 1.10.163.0)

- **Source:** FERS Function Explorer "Calls" tab for `0x140131FA0` and decompiler text of `0x140131FA0` and `0x1401541F0`, from the user.
- **Status:** GOG file only. Not yet checked in Steam.

### `0x1541F0`: exempt IDs (CONFIRMED in this code)
- Returns `(id - 1) < 0x7FF`, i.e. true for `0x001`–`0x7FF`. Those IDs are never converted by `0x132740`. **Strong hypothesis:** these are the engine's hardcoded forms, which live in no plugin's range.
- `0x131FA0` matches RL-0025: it clears the top byte first, then applies the owner's full index, or `FE` + light index with the local part masked to 12 bits.

### 11 call sites of `0x131FA0` (all direct)

| Call site | Caller | Note |
|---|---|---|
| `0x140113248` | `0x112FB0` | unknown |
| `0x1401137E3` | `0x113520` | unknown |
| `0x14011912E`, `0x1401191CE` | `0x118C50` | loads a record into a form (RL-0029): **lead for reference-level B6** |
| `0x140132813` | `0x132740` | record headers (RL-0031) |
| `0x140153645` | `0x153500` | near the record-type helpers: **lead** |
| `0x140154A2B` | `0x1549F0` | **lead** |
| `0x1401559BD` | `0x1558D0` | **lead** |
| `0x14030C0E0` | `0x30C030` | unknown |
| `0x140CDE45E` | `0xCDE410` | unknown |
| `0x1413C10DF` | `0x13C10A0` | GetFormFromFile native (RL-0024), as expected |

- The converter is only 11 sites, so a complete A4 audit of this path is tractable.
- References read from subrecord data must pass through one of these, or through a separate inlined converter. The F0/F6 IDs (RL-0028) suggest at least one path does not route out-of-range master bytes to "this file".

### Next
- Decompile `0x1401549F0`, `0x1401558D0`, `0x140153500` and `0x140118C50`.
- Read the signature constants at `0x1436D6810` and `0x1436D7038` from the GOG file (PE section mapping) or note that they are set at runtime.
- **Update:** both constants are `00 00 00 00` in the GOG file's `.data` (read by the user with a PE section mapping). **CONFIRMED:** they are filled in at runtime, so their values are still UNKNOWN. Next: find the writer through FERS Xrefs, or search for the immediates `0x50555247` (`GRUP`) and `0x34534554` (`TES4`).

## 2026-12-17 · RL-0033 · B6 for references: `0x1549F0` converts a form ID read from record data (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x1401549F0`, `0x1401558D0`, `0x140153500`, `0x140118C50`; Cross References for `0x140132740`; instruction search for the `GRUP`/`TES4` immediates (no hits), from the user.
- **Status:** GOG file only. Not yet checked in Steam. Read-only research.

### `0x1549F0`: convert one form ID in place (B6, reference level; strong hypothesis)

```
void Convert(uint* id, TESFile* file):
    if (*id - 1) > 0x7FE and file:             // skip 0 and the exempt 0x001..0x7FF (0x1541F0)
        owner = FUN_14012F980(file, (*id >> 24) + 1)
        if !owner: owner = file                // unknown master byte -> this file
        FUN_131FA0(owner, id)
```

- A small, general function that takes an ID pointer and the file it was read from: the shape of the engine's "read a form ID from plugin data" converter. **Hypothesis:** form `Load` code calls it for each reference field. Its caller count will show how general it is.
- `FUN_14012F980(file, n)` is called with master byte + 1 and returns null when there is no such master. **Strong hypothesis:** "the n-th file in this file's master chain" (index 0 = the file itself?). UNKNOWN until decompiled.
- The same pattern is **inlined** in `0x1558D0` and twice in `0x118C50`, so a T1 hook on `0x1549F0` alone would not cover every site. All inlined copies call `0x131FA0`, which is why its 11 callers (RL-0032) are the complete audit list for this converter.

### `0x1558D0`: resolve a list of form IDs to form pointers
- Walks 16-byte entries; for each nonzero ID, takes the file from the last entry of an array at `param_2 + 8`, converts as above (inlined), then `LookupByID` (`0x152C90`) and stores the pointer in place. Entries that resolve to null are **removed** from the list, and the list is freed if it ends up empty.
- So a reference that does not resolve is dropped silently here. Under T1, a wrong owner would give a wrong form, not a dropped one.

### `0x118C50`: TES4 header (record kind 1)
- For kind 1 it walks subrecords: `ONAM` (`0x4D414E4F`), a list of form IDs, each converted (inlined) and passed to `0x133170` with the file; `TNAM` (`0x4D414E54`), the first word kept, the rest converted and passed to `0x133010`.
- **Strong hypothesis:** `ONAM` is the plugin's list of overridden forms. That list is converted with the same master logic, so T1 must remap it too.
- Other record kinds go to a large switch that constructs forms and calls `0x10E680` (form load, likely where per-form `Load` runs). References (`0x40`–`0x49`) attach to the current cell (`DAT_1458D3070`).

### `0x153500`: parse a "plugin~ID" style string
- Splits a string at a separator character, tries the text as an editor ID first (`0x152D40`), then as a hex ID. If a plugin name was given and is loaded (`0x115390`, `0x130540`), converts with that plugin's index and looks it up. Used for text references (INI or console style). Not B6.

### Cross references of `0x132740`
- 13 calls from 10 functions (`0x12ED70` ×4, `0x130E60`, `0x130F70`, `0x131110`, `0x131260`, `0x1312A0`, `0x131330`, `0x1315A0`, `0x1315F0`, `0x131CD0`) and 2 pointers in data (`0x143287168`, `0x14328717C`, likely a table of functions). All header reads go through this one converter.

### Signature constants
- No instruction stores the immediates `0x50555247` or `0x34534554`. Their values stay UNKNOWN; the pointers may be filled from a table. Low priority: the logic in RL-0031 does not depend on them.

### What this means for A4
- **Two conversion shapes:** record headers (`0x132740`, master array, out of range → self) and references (`0x1549F0` and inlined copies, `0x12F980`, null → self). Both end in `0x131FA0`.
- **T1 implication:** the remap must apply wherever `0x131FA0` is reached, or `0x131FA0` itself must become owner-and-range aware. A hook on `0x131FA0` sees the owner file and the ID, which is exactly the input T1 needs. Proposal only; it needs Steam verification and a test plan first.
- **F6 lookups (RL-0028):** both shapes map an unknown master byte to "this file", so neither produces `F6` IDs. Those IDs must enter after conversion (e.g. values in reference extra data saved as runtime IDs, RL-0029's `0x481C80`). Still UNKNOWN.

### Next
- Decompile `0x14012F980`; show the callers of `0x1401549F0`.
- **Update (RL-0033 signature constants):** FERS Cross References for `0x1436D7038` show 6 **reads** in 5 functions (`0x130F70`, `0x131110`, `0x132740`, `0x177E50`, `0x5DE450` ×2) and **no writes**. The value is written indirectly (e.g. a startup initialiser copying a table), which static xrefs do not show. Still UNKNOWN; it can be read from the running game once its address is verified in Steam. Parked.

## 2026-12-17 · RL-0034 · Master lookup `0x12F980`; the reference converter has 647 call sites (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x14012F980` and the Calls tab of `0x1401549F0`, from the user.
- **Status:** GOG file only. Not yet checked in Steam.

### `0x12F980`: master by number (CONFIRMED in this code)

```
TESFile* MasterByNumber(TESFile* file, uint n):
    if n <= masterCount(+0x358):
        if n == 0: return file
        if masters(+0x360): return masters[n - 1]
    return null
```

- The converters call it with `masterByte + 1`, so master byte `b < masterCount` gives `masters[b]`, and any larger byte gives null, which the callers turn into "this file". This is the same rule as `0x132740` (RL-0031). **CONFIRMED:** both conversion shapes treat an unknown master byte as the file's own records.

### `0x1549F0`: 647 call sites in 312 functions
- It calls only `0x12F980` and `0x131FA0`. **Strong hypothesis:** it is the engine's general "convert a form ID read from plugin data" helper, called by form loading code for reference fields. The first callers sit at `0x47620` onward.

### B6 status
- **Located in GOG:** every file-local → load-order conversion seen so far ends in `0x131FA0`, reached from 11 direct sites: `0x132740` (record headers), `0x1549F0` (references, 647 sites), and inlined copies in `0x118C50` (TES4 `ONAM`/`TNAM`) and `0x1558D0` (form lists), plus `0x112FB0`, `0x113520`, `0x30C030`, `0xCDE410`, `0x153500`, `0x13C10A0`.
- **Not yet:** Steam verification of these addresses; confirmation that no other code composes `index << 24` itself (the RL-0024 pattern scan is the check for that); and the purpose of `0x112FB0`, `0x113520`, `0x30C030` and `0xCDE410`.

## 2026-12-17 · RL-0035 · The last four converter callers: cell search (COC) and a stored file table (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140112FB0`, `0x140113520`, `0x14030C030` and `0x140CDE410`, from the user.
- **Status:** GOG file only. Not yet checked in Steam. With these, all 11 direct callers of `0x131FA0` (RL-0032) are decompiled.

### `0x112FB0` and `0x113520`: find an exterior cell by editor ID (COC)
- Both walk the **full** plugin array only (`+0xFC0`, count `+0xFD0`); light plugins are not searched. `0x113520` first reads `COCInfo.dat`, and otherwise lists every matching cell's editor ID through a callback; `0x112FB0` returns the worldspace and grid of one named cell (`XCLC`, `0x434C4358`, into `param_3`/`param_4`).
- The group walk reads the record header fields as a **GRUP** header: `+0x2A4` is the group label and `+0x2A8` the group type (0 top, 1 world children, 4/5 cell blocks, 6 cell children). That is exactly the GRUP layout, so **strong hypothesis:** `DAT_1436D6810` = `GRUP`, `DAT_1436D6ED0` = `WRLD` (a top group labelled with it, whose records are looked up and cast to a worldspace), `DAT_1436D6DC8` = `CELL` (records with `EDID` and `XCLC`).
- The worldspace form ID is converted with the inlined `0x1549F0` pattern, then `LookupByID`. Under T1 this is covered wherever `0x131FA0` is covered.

### `0x30C030` and `0xCDE410`: IDs translated through a stored file table (B11 lead)
- Both take a table with two file arrays in the data handler's shape: full files at `+0x00` (count `+0x10`) and light files at `+0x18` (count `+0x28`). `0x30C030` reads it at `param_1 + 0x20`, after reading a 4-byte ID from a byte cursor (`param_1 + 0x10`).
- The ID's top byte picks the file **from this table**, not from the current load order: `FE` uses the light array, anything else the full array; out of range or not loaded (`0x130540`) gives 0. Then `0x131FA0` rewrites the ID with that file's **current** index. `0x30C030` also looks the form up; `0xCDE410` returns the converted ID.
- **Strong hypothesis:** this maps IDs stored with an **old** load order (one recorded alongside the data, such as the plugin list in a save) to the current one. That is the save boundary (B11), and the main T1 concern: if two plugins share one runtime index, a stored ID only says "that index", and the table can name only one file for it.
- **Possible defect, UNVERIFIED:** in `0x30C030` the light index is `id >> 12` with no `& 0xFFF` (`0xCDE410` masks it). As decompiled, every `FE` ID would be out of range and give 0. Check the assembly at `0x14030C030` before believing it: Ghidra may have dropped a mask.

### Next
- Who calls `0x30C030` and `0xCDE410`, and what builds their table: confirms or rules out the save-load path.
- Read the assembly of `0x30C030` around the `FE` branch.
- **Update (2026-12-20, assembly from the user):**
  - **The `0x30C030` "defect" was a decompiler artefact.** The assembly at `0x14030C0A5` is `SHR EAX,0xC` then `AND EAX,0xFFF` (`25 FF 0F 00 00`). Ghidra's pseudocode dropped the mask. **CONFIRMED:** both `0x30C030` and `0xCDE410` take the light index as `(id >> 12) & 0xFFF`, check it against the light count (`+0x48` / `+0x28`), and the full index against the full count (`+0x30` / `+0x10`). Both are correct for light plugins.
  - **`0x30C030` (242 bytes) has 6 call sites:** `0x5BD020` ×3, `0x5C9590`, `0x5C95C0` and `0x5C95F0`. It reads the 4 ID bytes one at a time from a byte cursor at `param_1 + 0x10`, so the table and the cursor belong to one reader object. A zero ID returns null without a lookup.
  - **`0xCDE410` (99 bytes) has one caller, `0xCDB4D0`.**
  - The B11 (save) hypothesis for this table is still unconfirmed. Next: decompile `0x1405C9590` (likely a small wrapper), `0x1405BD020` and `0x140CDB4D0`, and find what fills the table at reader `+0x20`/`+0x38`.

## 2026-12-20 · RL-0036 · Who uses the stored file table: an object deserialiser and a remapped ID index (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x1405C9590`, `0x1405BD020` and `0x140CDB4D0`, from the user.
- **Status:** GOG file only. Not yet checked in Steam. Read-only research.

### `0x5C9590`: wrapper
- Zeroes an output, calls `0x30C030(reader, &out)`, stores the form pointer. (`0x5C95C0`/`0x5C95F0` are presumably the same shape.)

### `0x5BD020`: deserialise an object from a byte stream
- `param_2` is the reader from RL-0035 (cursor `+0x10`, file table `+0x20`/`+0x38`). It reads bytes, 4-byte counts and form IDs from it in a fixed order, resolving each form ID through `0x30C030`:
  - an optional pair of forms (into a 0x18-byte block at `param_1[0x49]`) with 4 bytes in between (`param_1 + 0x2EA..0x2ED`);
  - a byte count, then that many forms into an array (`param_1[0x5A]`, count at `param_1 + 0x2E8`);
  - two hash maps keyed by a 4-byte value (`param_1[0x5F]`, `param_1[0x5C]`), a 4-byte list (`param_1[0x5B]`), and 12 trailing bytes (`param_1 + 0x278..0x283`).
- It calls the object's own vfunc `+0x68` with `0x1000000` and `0x800`, which looks like setting "changed" or "loaded" flags.
- **Reading:** a load routine for one class of object, from data written with a recorded plugin table. The class is UNKNOWN; no names are assumed.

### `0xCDB4D0`: build a two-way index of remapped IDs
- Reads a count and then that many 4-byte IDs from a stream (`0xCDA3E0` reads N bytes).
- **CONFIRMED in this code:** an ID whose top byte is **not `FF`** is remapped with `0xCDE410` through the global table **`DAT_145A73360`**. An `FF` ID (a form created in game) is kept **unchanged**. A remap that fails gives 0 and is skipped.
- Each surviving ID goes into two hash maps: ID → sequence number (`param_1 + 0x08`) and sequence number → ID (`param_1 + 0x38`). The counter at `param_1 + 0x60` advances for every entry, including skipped ones.
- **Why this points to saves (strong hypothesis, B11):** "remap plugin IDs through a recorded plugin table, keep `FF` IDs as they are" is exactly what loading saved data needs. Forms created in game are stored in the save itself, so their `FF` IDs stay valid; plugin IDs must follow the plugin's new position.
- **T1 implication:** the recorded table maps one saved index to one plugin. If two plugins shared a runtime index when the data was written, the saved ID cannot say which one it meant. T1 would need Atlas to record its own mapping beside the save (a co-save), because the engine table cannot hold it.

### Next
- Cross References for **`0x145A73360`**: find the code that **writes** it (expected: save loading, filled from the save's plugin list).
- The callers of `0x140CDB4D0` and `0x1405BD020`.

## 2026-12-20 · RL-0037 · `DAT_145A73360`: 340 reads, 3 writes in two functions (GOG 1.10.163.0)

- **Source:** FERS Cross References export for `0x145A73360` (343 references, 255 functions), and the Calls tab of `0x140CDB4D0`, from the user.
- **Status:** GOG file only. Read-only research.
- **Writes (all of them):** `0x140CDBCA4` and `0x140CDBCB4` in `0xCDBC60`, and `0x140CDBD18` in `0xCDBCD0`. Both sit next to `0xCDB4D0` (RL-0036). **Reading:** a set/clear pair for a global pointer, as for a singleton object.
- **340 reads in 255 functions:** the pointer is used throughout the engine (for example `0x0809D0`, `0x149DC0`, `0x152950`/`0x152980`/`0x1529B0` near `LookupByID`, `0x153200`). This is wider than a table used only while a save loads. **Revised:** `DAT_145A73360` holds a pointer to an object whose start holds the file table `0xCDE410` reads (full array `+0x00`, count `+0x10`; light array `+0x18`, count `+0x28`). What the object is, and when the table is valid, is UNKNOWN.
- **`0xCDB4D0` is called twice, both from `0xCDE9F0`** (`0x140CDEBCC`, `0x140CDEBD8`).

### Next
- Decompile `0x140CDBC60`, `0x140CDBCD0` and `0x140CDE9F0`.

## 2026-12-20 · RL-0038 · Save loading located: `0xCDE9F0` remaps the save's form ID array through the save's plugin table (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140CDBC60`, `0x140CDBCD0` and `0x140CDE9F0`, from the user.
- **Status:** GOG file only. Not yet checked in Steam. Read-only research.
- **Correction:** RL-0035 and RL-0036 called the save boundary "B11". In DESIGN_A4_IDENTITY_MODEL.md it is **B8** (save write/read); B11 is other caches. Read those entries as B8.

### `DAT_145A73360` is a 0x370-byte singleton
- `0xCDBC60` allocates `0x370` bytes, constructs them with `0xCDB990` and stores the pointer in `DAT_145A73360`. `0xCDBCD0` destroys it (`0xCDBB20`), frees it and clears the pointer. These are the only three writes (RL-0037).
- Its first `0x30` bytes are the file table that `0xCDE410` reads (RL-0035).
- **Strong hypothesis:** this is the engine's save/load manager. Its 340 reads in 255 functions fit that, because much of the engine records "this form changed" for the next save.

### `0xCDE9F0`: load a game (CONFIRMED by its strings)
- Logs `"***Loading game: %s (%s)"` at the start and `"---Finished loading game: %s"` at the end. It reports `"Form '%s' (%08X) was saved with form type %s, but currently has form type %s.  Its loading will be skipped."`
- Order, as decompiled:
  1. `0xCDF6D0(this, stream, …)` reads the save's opening part; on failure the load stops unless `param_3` is set. **Hypothesis:** it reads the header and the **plugin list** into the file table. To decompile next.
  2. It reads a **100-byte table** of section offsets and counts (`local_338`) and seeks with it.
  3. It calls **`0xCDB4D0` twice**, for `this + 0x2B8` and `this + 0x30`. Each reads a count and then that many 4-byte form IDs. Plugin IDs are remapped through the save's file table with `0xCDE410`; `FF` IDs pass unchanged (RL-0036). **Strong hypothesis:** these are the save's two form ID arrays; references stored in the rest of the save are indexes into them, which is why `0xCDB4D0` also builds sequence number → ID maps.
  4. It loops over `local_314` changed-form records: reads each header (`0xD06370`), looks up the form with `LookupByID` (`0x152C90`), checks the saved form type against the current one, and applies the change data.
  5. Data loading is flagged during this (`TESDataHandler + 0x1011` = 1, then 0).

### What this means for A4 (B8)
- **CONFIRMED in this code:** saved plugin form IDs are 32-bit, carry the save-time plugin index in the top byte, and are remapped on load by keeping the low 24 bits and replacing the top byte with the file's current index (`0x131FA0`).
- **Revised T1 requirement (replaces the RL-0036 note):** if sharing plugins get disjoint parts of the host's 24-bit range, a saved ID still names a unique form after the remap, because the low 24 bits survive. The requirement is that **Atlas assigns the same ranges again when the save is loaded**. It needs the mapping in Atlas's co-save (as §4.3 already plans) and a check on load. Per-ID disambiguation is not needed.
- **Open:** which plugins the engine writes into the save's plugin list (only real index holders?), and what happens to a sharing plugin's forms if its host is missing when the save is loaded.

### Next
- Decompile `0x140CDF6D0` (plugin list read) and `0x140CDB990` (the singleton's constructor).

## 2026-12-20 · RL-0039 · The save's plugin list: read by name into the save-load manager's file table (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140CDF6D0` and `0x140CDB990`, from the user.
- **Status:** GOG file only. Not yet checked in Steam. Read-only research.

### `0xCDF6D0`: read the save's plugin list (CONFIRMED in this code)
1. Clears the full-file array (`this + 0x00`) and the light-file array (`this + 0x18`).
2. Reads a **1-byte** full-plugin count, then that many names. For each name it finds the loaded file by name (`0x115390` on `TESDataHandler`) and checks that it is loaded (`0x130540`):
   - found: appends the `TESFile*`, so **save index n → the file of that name in the current load order**;
   - missing: appends **null**, logs `"Cannot find file %s referenced in the save game.  Errors may result."`, records the name in a list (`param_3`) and returns false. `0xCDE9F0` then stops the load unless its `param_3` is set (RL-0038).
3. If the save's version byte (reader vfunc `+0x08`) is above **`0x43`**, it reads a **2-byte** light-plugin count and the light names the same way into the light array.
- This matches RL-0021 (8-bit full count, 16-bit light count) from the savescan side. **CONFIRMED:** the table `0xCDE410` uses is indexed by position **in the save**, and holds the file **of that name** now. That is the whole save remap: by name, never by old index.
- **Consequence:** a saved ID whose plugin is missing maps to null; `0xCDE410` returns 0 and `0xCDB4D0` drops it (RL-0036). It does not turn into another plugin's form.

### `0xCDB990`: the save-load manager's constructor (layout, strong hypotheses)
| Offset | Constructed as | Use seen |
|---|---|---|
| `+0x00`, `+0x10` | array (`0x141B10FD0`), its size block (`0x141B10D00`) | full files from the save (above) |
| `+0x18`, `+0x28` | the same pair | light files from the save |
| `+0x30` | `0xCDAF60` | form ID index #2 read by `0xCDB4D0` |
| `+0xE0` | `0xCFCC90` | used by the load loop (`0xCFCD50`, `0xCE3BC0`) |
| `+0x1A8` | `0xCD7B80` | receives forms whose change data was applied (`0x178DB0`) |
| `+0x2B8` | `0xCDAF60` | form ID index #1 read by `0xCDB4D0` |
| `+0x320` | `0xCE9B70` | load log (`"***Loading game"`) |
| `+0x338`/`+0x348` | array + size | changed-form records |
| `+0x350` | `0x38`-byte object (`0xCD7F70`) | per-form change flags (looked up by form ID in the load loop) |
| `+0x360` | flags | bit 0 set at construction; bits 0 and 1 set while loading |
| `+0x364` | byte, `0xFF` | reset after loading |

- The two `0xCDAF60` objects (`+0x30`, `+0x2B8`) confirm `0xCDB4D0`'s two calls read into the same kind of index.

### What this means for A4 (B8)
- The save's plugin list is **names with an 8-bit full count**, so a T1 sharing plugin cannot appear in it. Its forms are saved under its **host's** name and index. On load they are remapped to the host's current index with the low 24 bits kept (RL-0038).
- So T1 is load-safe when **(a)** the host is present, **(b)** Atlas reassigns the same ranges (from its co-save), and **(c)** a sharing plugin's range never overlaps its host's own record IDs. If (c) holds and the sharing plugin is later removed, its saved IDs resolve to nothing in the host's range, so they are dropped, not misread.
- If the host is missing, the whole slot is dropped with the engine's own warning. That is acceptable and visible.

### Next
- The save **writer** (where the plugin list is built): it decides whether only real index holders are listed. Search FERS strings near `"***Loading game"` for a saving counterpart (e.g. "Saving game"), or look at callers of `0xCDE410`'s inverse.
- **Update (save writer lead, from the user's string search):**
  - **`"---Finished saving game: %s"`** (`0x142D36BC8`) is referenced once, at `0x140CDE92A` in **`0xCDE4F0`**. That function sits directly before the loader `0xCDE9F0`, so it is the save writer's counterpart. `"***Saving game: %s (%s)"` (`0x142D36B58`) is the matching start message.
  - **`"Saving game..."`** is used only by `0x13765E0` (two references): on-screen text, not the writer.
  - Next: decompile `0x140CDE4F0` and find the call that writes the plugin list (expected: a 1-byte count and names, the inverse of `0xCDF6D0`).

## 2026-12-20 · RL-0040 · Save writing: `BGSSaveLoadGame::SaveGame` (`0xCDE4F0`) (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140CDE4F0`, from the user.
- **Status:** GOG file only. Not yet checked in Steam. Read-only research.
- **Class name CONFIRMED by the engine's own string:** `"Could not find form %08X with change flags %08X during BGSSaveLoadGame::SaveGame()"`. So **`0xCDE4F0` is `BGSSaveLoadGame::SaveGame`**, and the singleton in **`DAT_145A73360` is the `BGSSaveLoadGame` object** (RL-0038: its `this` is the same object, with the same offsets `+0x30`, `+0x2B8`, `+0x320`, `+0x350`, `+0x360`).

### Order of writing (as decompiled)
1. Sets flag bit 2 at `+0x360` (saving), and logs `"***Saving game: %s (%s)"`.
2. Writes 1 byte from `0xCEEA60(DAT_145A735C8)`. **Strong hypothesis:** the save version byte that `0xCDF6D0` compares with `0x43` (RL-0039).
3. Writes a value from `0x1BD4C0` (`0xCDA090`). UNKNOWN.
4. Calls **`0xCDF570(this)`**. It sits directly before the plugin-list reader `0xCDF6D0`. **Prime candidate for the plugin-list writer**, and for filling the file table `this + 0x00`/`+0x18` used while saving. The decompile shows only `this`; the stream argument may have been dropped by Ghidra.
5. Reserves the **100-byte section table** (written again with real values at the end), then writes three groups of global data with `0xCE4510(stream, first, last)`: types `0`–`0xC`, `100`–`0x76`, and later `1000`–`0x3F0`.
6. **Changed forms:** collects every form ID from the change-flag map (`+0x350`), sorts them, and for each form, looks it up (`0x152C90`), asks the form whether it saves (vfunc `+0x80`), writes its data (vfunc `+0x88`) and flushes the record (`0xD09340`). A form that cannot be found is logged with the message above.
7. **After** the changed forms: `0xCDB3E0` for `this + 0x2B8` and `this + 0x30`. **Strong hypothesis:** the writers of the two form ID arrays read by `0xCDB4D0`. Writing them last fits references inside the changed forms being stored as indexes that add IDs to these arrays as the forms are written.
8. Logs `"---Finished saving game: %s"` and seeks back to rewrite the section table with the real offsets.

### Open for A4 (B8)
- **Which plugins go into the save's list (`0xCDF570`)**, and whether `0xCDB3E0` converts runtime IDs to save-list positions or writes them as they are (no conversion is needed if the list is written in current load order).

### Next
- Decompile `0x140CDF570` and `0x140CDB3E0`.

## 2026-12-20 · RL-0041 · The save's plugin list is the data handler's arrays, count cut to 8 bits; saved IDs are runtime IDs (GOG 1.10.163.0)

- **Source:** FERS decompiler text of `0x140CDF570` and `0x140CDB3E0`, from the user.
- **Status:** GOG file only. Not yet checked in Steam. Read-only research.

### `0xCDF570`: write the plugin list (CONFIRMED in this code)
- Into a buffer, then to the stream (`0xD09960`):
  1. **1 byte:** the full-plugin count, read as `byte` from `TESDataHandler + 0xFD0` (the full array's 32-bit count, **cut to its low 8 bits**);
  2. that many names, from `file + 0x70` of the full array (`+0xFC0`) **in array order**;
  3. **2 bytes:** the light count from `+0xFE8` (cut to 16 bits), then the light names from `+0xFD8`, in array order.
- **No filtering:** every file in the arrays is listed, in the order the data handler holds them. So **save index n = array position n**, which is also the runtime index (RL-0026: `0x116C20` sets index = position & 0xFF).
- **Over-limit consequence (new):** with 256 or more full plugins the count byte wraps (256 → 0, 257 → 1), so the save lists only the first `count mod 256` plugins. On load every ID from an unlisted plugin is dropped (RL-0039). This is a second reason past-limit loads corrupt saves, beside the shared IDs (RL-0027); the 0.10.9 warning already says saves are corrupted.

### `0xCDB3E0`: write a form ID array (CONFIRMED in this code)
- Writes `count - 1` (from `+0x60`), then for each sequence number `i` from 1 to `count - 1` a 4-byte ID: the ID stored for `i` in the sequence → ID map (`+0x38`–`+0x58`), or 0 if none. When `0x11B060(TESDataHandler, i)` is true it writes `i` itself (role of `0x11B060` UNKNOWN; its argument here is a sequence number).
- **No conversion:** IDs are written as the runtime IDs they are. Together with the list above, a saved ID's top byte is the plugin's array position at save time, and the loader maps it back by name (RL-0038, RL-0039).

### Save boundary (B8): summary for A4
| Step | Function | What it does |
|---|---|---|
| write list | `0xCDF570` | data handler arrays, in order, names only; full count 8-bit, light count 16-bit |
| write IDs | `0xCDB3E0` | runtime IDs as they are |
| read list | `0xCDF6D0` | save position → loaded file **by name**; missing → null, warning |
| read IDs | `0xCDB4D0` → `0xCDE410` → `0x131FA0` | keep the low 24 bits, replace the top byte with the file's current index; `FF` unchanged; missing file → dropped |

- **T1 constraint (new, CONFIRMED by the code):** sharing plugins must **not** be in the full array, or its count passes 255 and the save's count byte wraps. Each sharing plugin's forms are saved under its host's position and reloaded under the host's name, which works with the conditions in RL-0039 (stable ranges from Atlas's co-save; no overlap with the host's own IDs).
- **E1 (F4SE co-save):** F4SE's 8-bit mod count has the same shape as the engine's, so the same constraint applies there.

## 2026-12-20 · RL-0042 · Steam check: 16 of 16 research functions are byte-identical to the GOG file (1.10.163.0)

- **Source:** the user's run of AtlasDiagnostics 0.10.11 with `bCompareCode=1` (Steam `Fallout4.exe`, decrypted in memory, main menu), then `Compare-AtlasCode.ps1` against the GOG `Fallout4.exe` (SHA-256 `5B2A58004F1856E51235132AB304B20C1434017067703E4282E8B0D5BC539623`, the file FERS analysed).
- **Result: 16 of 16 MATCH.** Same RVA, same bytes, same SHA-256 over the logged range.

| RVA | Bytes compared | Range source | Function |
|---|---|---|---|
| `0x152C90` | 169 | .pdata | control: `TESForm::LookupByID` (already verified) |
| `0x119D70` | 154 | .pdata | control: per-record check (RL-0029) |
| `0x131FA0` | 55 | fixed window | local → runtime ID converter |
| `0x1549F0` | 75 | .pdata | reference ID converter |
| `0x12F980` | 64 | fixed window | master by number |
| `0x1541F0` | 64 | fixed window | exempt ID test |
| `0x132740` | 54 | .pdata | read record header + convert |
| `0x132830` | 242 | .pdata | read subrecord header |
| `0x131110` | 150 | .pdata | next record |
| `0x130F70` | 400 | .pdata | next record, skip ignored |
| `0x118C50` | 4374 | .pdata | record → form |
| `0x1558D0` | 82 | .pdata | form ID list resolve |
| `0x116C20` | 1153 | .pdata | plugin index assignment |
| `0x1304E0` | 64 | fixed window | set plugin index |
| `0x30C030` | 101 | .pdata | stored file table: read ID |
| `0xCDE410` | 99 | .pdata | stored file table: convert ID |

- **CONFIRMED:** at these RVAs the running Steam 1.10.163.0 code is identical to the GOG code FERS decompiled. The behaviour described in RL-0025 to RL-0035 for these functions therefore applies to Steam. rel32 calls and RIP-relative data references inside the ranges also match, which is further evidence that the two builds share one layout.
- **Limits:**
  - Where a function's `.pdata` entry covers only its first part (e.g. `0x132740` 54 bytes, `0x30C030` 101 of 242), the comparison covers that part only.
  - Fixed windows can include the bytes after a short function; they match too, which only strengthens the result.
  - Functions not in this list (the save functions RL-0036 to RL-0041, the data handler at `0x58CF080`) are still unverified in Steam, each on its own.
- **Status change:** these 16 RVAs move from "GOG candidate" to **"identical in Steam (code)"**. That is evidence for the address database, not a promotion: entering them stays a reviewed edit, and nothing in Atlas uses them.
- **Second run (`sCompareCode`, 14 functions): 13 MATCH, 1 DIFFER.**
  - **MATCH:** `0xCDE4F0` (SaveGame, 30-byte entry fragment), `0xCDE9F0` (load game, 2924 bytes), `0xCDF570` (write plugin list), `0xCDF6D0` (read plugin list), `0xCDB3E0` (write ID array), `0xCDB4D0` (read ID array, 62-byte entry fragment), `0xCDBC60`/`0xCDBCD0` (create/destroy `BGSSaveLoadGame`), `0xCDB990` (its constructor), `0x5BD020` (object deserialiser), `0x113520` (COC list), `0x153500` (text ID parser, 22-byte fragment), `0x13C10A0` (`GetFormFromFile` native). **CONFIRMED:** the save boundary analysis (RL-0036 to RL-0041) applies to Steam.
  - **DIFFER: `0x112FB0`** (find a cell by editor ID, RL-0035): 4 of 1122 bytes differ, starting at `0x1130D3`, where Steam has `E9` and GOG `0F`.
    - **Strong hypothesis: a runtime patch by another mod, not a build difference.** GOG `0F` begins a two-byte conditional jump (`0F 8x rel32`, 6 bytes); Steam `E9` is a 5-byte `JMP rel32` written over it (one opcode byte plus the changed displacement bytes: 4 differences). That is the usual shape of an F4SE plugin's hook. Every other function in both runs, including its neighbour `0x113520`, matches.
    - Not identified. The logged Steam bytes give the jump target (`0x1130D8 + rel32`); the module holding it names the plugin. No mod is named without that evidence.
    - **A4 relevance:** none for the design (COC lookup only). It is a reminder that in-memory code can be changed by other plugins, so any future Atlas hook site must keep its byte check (as the A3 trace does).
- **Update: the `0x112FB0` patch decoded** (Steam bytes from the user's log, line `At: 0x001130D0`: `00 84 C0 E9 8F 00 00 00 90 FF C3 …`):
  - At `0x1130D3` Steam has `E9 8F 00 00 00 90`: `JMP 0x113167` followed by a `NOP`. The GOG bytes there begin `0F`, a 6-byte conditional jump (`0F 8x rel32`). With 4 differing bytes, the original was most likely `0F 84 8E 00 00 00` (`JZ 0x113167`, the same target).
  - **Reading:** an in-place **byte patch** that makes a conditional branch always taken (right after `TEST AL,AL` on the result of `0x132000`). It is not a detour into a DLL: the target is inside the same function. Something, almost certainly another plugin, rewrote it at runtime. Which plugin is UNKNOWN.
  - The 0x112FB0 entry stays out of the address database.
- **Address database (user approved, 2026-12-20):** the 28 newly matching functions are added to `atlas/data/addresses/1.10.163.0.tsv` as **located**, with this entry as evidence. With the existing `TESForm::LookupByID` that makes 29 located-or-better functions. Summary in FUNCTION_DATABASE.md FN-0003 to FN-0030. None is used by Atlas code; none can be hooked.

## RL-0043: Gate G1, the F4SE 0.6.23 co-save plugin list (source review)

- **Source:** F4SE `v0.6.23` from its public repository (tag commit `ea143b59b14346d941f5efe42d97769cac83fa38`), read only:
  - `f4se/InternalSerialization.cpp`;
  - `f4se/Serialization.cpp` (lines 277–333);
  - `f4se/GameData.h` and `GameData.cpp`.

  The user's log reports F4SE `0x00060170`, which is 0.6.23.
- **CONFIRMED (source): what a new co-save contains.** `Core_SaveCallback` writes only the **`PLGN`** record (`SavePluginsList`):
  - **count:** `UInt16`, the number of *active* files in `DataHandler::modList.modInfoList` (+`0xFB0`). Full and light are counted together; 996 today, far from 65,535. **It does not wrap at 255.**
  - **each entry:**
    - `modInfo->modIndex` (`UInt8`, `ModInfo +0x370`);
    - if that byte is `0xFE`, also `lightIndex` (`UInt16`, `+0x372`);
    - the name (`UInt16` length plus the bytes).
  - **active** means `modIndex != 0xFF` (`ModInfo::IsActive`), and **light** means record flag `0x200` (`IsLight`). Both are tested on the file, not on its list position.
  - The `ModInfo` offsets agree with RL-0026 (`+0x370` is the index that `0x1304E0` sets).
- **CONFIRMED (source): what the `UInt8` count really is.** The 8-bit count (E1) is in **`LoadModList`**, the reader for the **deprecated `MODS`** record. It is only reached for co-saves written by old F4SE versions. `LMOD` (8-bit) and `LIMD` (16-bit) are deprecated light lists. **E1's "8-bit mod count" therefore does not apply to saves written by 0.6.23.**
- **CONFIRMED (source): how a co-save is read.** `LoadPluginList` fills one map, `s_savedModIndexMap`:
  - **key:** the saved index byte for a full file (or `0xFE000 | lightIndex`);
  - **value:** `GetPartialIndex()` of the file now loaded under that **name**, or `0xFF` if no file has that name;
  - **duplicate keys:** a later entry **overwrites** an earlier one;
  - **clearing:** the map is never cleared, so entries from an earlier load in the same session stay. This is an F4SE behaviour, not an A4 one.

  `ResolveFormId` and `ResolveHandle` keep `FF` IDs unchanged, look up `FE` IDs by `id >> 12`, and look up everything else by the top byte. A key not in the map, or a value of `0xFF`, makes them return **false**, so the caller drops that form.
- **Today, with more than 254 full plugins (no A4), STRONG hypothesis from the source:**
  - **position 254 (index byte `FE`), a full file:**
    - it is written with a `lightIndex` that is meaningless for a full file (its value is UNKNOWN);
    - it is read back under key `0xFE000 | lightIndex`, which can be **a light plugin's key**.
  - **position 255 (index byte `FF`):** `IsActive` is false, so the file is **left out of the list**.
  - **positions 256 and up (`00`, `01`, …):** they overwrite the keys of `Fallout4.esm`, `DLCRobot.esm`, ….

  With the same load order at save and load these mostly map to themselves, by coincidence. After any reorder, F4SE data for those keys can resolve to another plugin's forms.
- **Under A4 T1:**
  1. **C1 is required, not optional.** It sets every sharing file's `+0x370` to the slot index `S`. That means:
     - no full file has `FE`, and none is left out as `FF`;
     - every sharing file, and the slot plugin, is written with key `S`;
     - on load, by name, each resolves to `S` again (C1 runs again).

     So `map[S] = S`, and a packed ID `S << 24 | local` resolves to itself. The co-saves of every F4SE plugin stay consistent.
  2. **New risk: key `S` is last-write-wins.** The value of `map[S]` is set by the *last* entry with index `S` in the saved list (`modInfoList` order, UNKNOWN; compare G2). If that plugin is missing at load, `map[S] = 0xFF`. Then F4SE resolves **every** packed form in **every** F4SE plugin's co-save data to nothing, including the forms of the sharing plugins that are still installed.
     - This fails safe: forms are dropped, never misread.
     - The engine's own save is not affected (B8, C3).
     - Atlas's registry check (§2.5) already warns when a sharing plugin is missing; the warning should say F4SE co-save data for the slot is lost.
  3. **Without Atlas:** the last `S` entry then resolves to that plugin's wrapped index (for example `00`), so packed forms in F4SE data could be **misread** as another plugin's forms. But such a load order is itself over the limit without Atlas, so the engine is already in today's broken state. If the sharing plugins are removed as well, their names no longer resolve, `map[S]` becomes `0xFF` (or `S`, if the slot plugin's entry is last), and nothing is misread.
- **G1 verdict: not a blocker** (STRONG, from the source). It still needs the stage-2 round trip, now with two specific tests:
  - **(a)** save and reload with sharing, and compare F4SE Papyrus registrations made on sharing plugins' forms;
  - **(b)** remove one sharing plugin, reload, and confirm the forms are dropped (not misread), with Atlas's warning.
- **Open (UNKNOWN):**
  - the order of `modInfoList`, which decides which entry is last for key `S` (read-only observation in stage 1);
  - the value at `+0x372` for full files.
- **Docs corrected:** BOTTLENECKS E1, COMPATIBILITY (F4SE row), DESIGN_A4 (E1 rows), PROPOSAL_A4 (G1).
- **Follow-up (0.10.17):** with the data handler located, AtlasDiagnostics now reads the list at `+0xFB0` (read-only, bounded at 16,384 nodes, stops on any unreadable node). At the main menu it logs `File list (G1)`:
  - whether the active full files are in the same order as the files array;
  - whether the active light files are in the same order as the smallFiles array;
  - whether all full files come before the light ones;
  - the `+0x372` values found on full files.

  The two open items above are answered by the user's next log. The list layout (`item +0`, `next +8`) is from F4SE `tList` and CommonLibF4 `BSSimpleList` (corroborated, not verified); a wrong layout is reported, not followed.

## 2026-12-26 · RL-0044 · Cross-check against the f4_decomp project (GOG 1.10.163.0, plain code)

- **Source:** `momusdigital/f4_decomp`, commit `5269ab42044e18910d267807a1901dac7073e8aa` (2026-12-26). It is C++ source rebuilt function by function from the 1.10.163 executable with plain code (GOG; Steam's is SteamStub-encrypted). Built with Visual C++ 2012, its listed functions are reported to compile to the same bytes and references as the game: 273,058 of 273,101 matched. It contains no game files. It was read here as a reference only; **none of its source is copied into this repository** (its CC0 covers only the contributors' own work, not the game's code).
- **What a match proves:** the address, size and machine code of each function. **What it does not prove:** names, types and comments. Those are tagged by source in each file (`PC_PDB_2019`, `PDB`, `RTTI`, `reasoned`, `modding`, and others), and the README says per-function copies of types can disagree. Names below are treated as STRONG hypotheses, not facts.

### All 33 entries of `atlas/data/addresses/1.10.163.0.tsv`
- **Every `located` and `verified` function is a function start in f4_decomp with its own listed size.** Independent of FERS and of our Steam memory reads (RL-0042).
- **The three `rejected` entries stay rejected:** `0x3C2F90` and `0x3C2F30` are not function starts; `0x3C2F70` is a function, but an unrelated one.
- `TESDataHandler::Singleton` `0x58CF080` is `DAT_1458cf080`, the data handler pointer used by its loading code.

| Atlas id | RVA | Size | f4_decomp name |
|---|---|---|---|
| TESForm::LookupByID (verified) | `0x152C90` | 169 | `TESForm::GetFormByNumericID` |
| Research.FormID.LocalToRuntime | `0x131FA0` | 55 | `TESFile::AdjustFormIDFileIndex` (called by that name) |
| Research.FormID.ConvertReference | `0x1549F0` | 75 | `TESForm::AddCompileIndex` |
| Research.TESFile.MasterByNumber | `0x12F980` | 39 | called as `TESFile::GetIndexFile` |
| Research.TESFile.ReadRecordHeader | `0x132740` | 234 | `TESFile::ReadFormHeader` |
| Research.TESFile.ReadSubrecordHeader | `0x132830` | 242 | `TESFile::ReadChunkHeader` |
| Research.TESFile.NextRecordSkipIgnored | `0x130F70` | 400 | `TESFile::NextForm` |
| Research.PluginLoad.AssignIndices | `0x116C20` | 1153 | `TESDataHandler::CompileFiles` |
| Research.PluginLoad.RecordToForm | `0x118C50` | 4374 | `TESDataHandler::ConstructObject` |
| Research.PluginLoad.RecordCheck | `0x119D70` | 154 | `TESDataHandler::FormGroupLoadsInGame` |
| Research.SaveData.ReadFormThroughTable | `0x30C030` | 242 | `BGSFormStreamer::ReadForm` |
| BGSSaveLoadGame::SaveGame | `0xCDE4F0` | 1262 | `BGSSaveLoadGame::SaveGame` |
| Research.BGSSaveLoadGame.LoadGame | `0xCDE9F0` | 2924 | `BGSSaveLoadGame::LoadGame` |
| Research.BGSSaveLoadGame.WritePluginList | `0xCDF570` | 335 | `BGSSaveLoadGame::SavePluginList` |
| Research.BGSSaveLoadGame.ReadPluginList | `0xCDF6D0` | 981 | `BGSSaveLoadGame::LoadPluginList` |
| Research.BGSSaveLoadGame.Construct | `0xCDB990` | 391 | `BGSSaveLoadGame` constructor |
| Research.Cell.ListByEditorID | `0x113520` | 1032 | `ListCells` (the "center on cell" list) |
| Research.FormID.ResolveList | `0x1558D0` | 624 | `BGSTypedFormValuePair::InitItem` (**our name was too general**) |
| Research.SaveData.DeserializeObject | `0x5BD020` | 2532 | `TESNPC::LoadSharedPlayerData` (**our name was too general**) |
| (`0x112FB0`, patched in memory, RL-0042) | `0x112FB0` | 1122 | `TESDataHandler::GetExtCellDataFromFileByEditorID` |

The others (`0x1541F0`, `0x131110`, `0x1304E0`, `0xCDE410`, `0xCDB3E0`, `0xCDB4D0`, `0xCDBC60`, `0xCDBCD0`, `0x153500`, `0x13C10A0`) have placeholder names (`FUN_<address>`).

### Findings that bear on A4
- **The 0x131FA0 body matches RL-0025:** the ESL flag is `TESFile +0x334` bit 9; light → `FE` + `+0x372` (16-bit) `<< 12` + the low 12 bits; full → `+0x370` (8-bit) `<< 24`. CONFIRMED by the byte match.
- **Its callers: exactly 10 functions, 11 uses**, the same list as RL-0032, found independently by searching the source for `AdjustFormIDFileIndex` and `FUN_140131fa0`. This strengthens the claim that C2 (one hook on `0x131FA0`) covers every plugin-data conversion.
- **`0x12F980` (`GetIndexFile`):** 8 functions, 16 uses.
- **`0x1549F0` (`AddCompileIndex`):** 521 uses in 313 functions in the source, against 647 call sites in RL-0033. The difference is not explained yet (copies the compiler inlined, or calls under other names). It does not change C2, because every copy ends in `0x131FA0`.
- **`BSSimpleList<T>`:** the header, tagged `PC_PDB_2019`, gives `m_item +0`, `m_pkNext +8`, 16 bytes, with the head node inline. The engine's own list-freeing code (`0x132170`) walks `BSSimpleList<TESFile*>` this way. This is what `File list (G1)` assumes (0.10.17), now corroborated by byte-matched code.
- **Only two functions read `+0x372` by raw offset:** `0x131FA0` and `0x12D740` (TESFile set-up). Any other light-index reads use named fields (`SetSmallCompileIndex` and similar) and still need a separate count.
- **Seven functions build `0xFE000000` IDs inline,** and none of them is a plugin-ID conversion:
  - two (`0x141A26F80`, `0x141A27000`) are an opcode encoder in Havok Script;
  - three more (`0x1427B0320`, `0x1427B0800`, `0x1427B5740`) set `FE` over the full low 24 bits, so they are not the light layout. Their purpose is UNKNOWN; a lead for W-7.

### What it changes
- **For A4:** it is another independent confirmation, not a new design.
- **For W:** source-level searches now cover all ~269,000 functions without Ghidra.
  - Functions that name a form-ID field or getter: 2,533. This is a lower bound, because many use the raw offset `+0x14` instead.
  - The companion `f4_decomp_exe` project builds a custom executable from edited source, replacing only the changed functions (with a jump at the old address). It needs the plain-code (GOG) exe and Visual C++ 2012. Its own README says:
    - the result must not be shared;
    - F4SE and its plugins will probably not work with it;
    - copies the compiler inlined do not change with the function;
    - the full build is not proven stable.

  So it is a research platform for testing W changes on the user's GOG copy, not a way to ship them.
- **Address status:** no entry changes. A byte match against the GOG file is strong corroboration of `located`; `verified` still needs a behaviour test in the running game, as for LookupByID.

## 2026-12-26 · RL-0045 · W measurement over the f4_decomp source; index `0xFD` is special in previs culling

- **Source:** f4_decomp `5269ab4` (RL-0044), read with `atlas/tools/w-source-census/w_source_census.py` (new).
  - The script splits the source into its 268,805 functions.
  - It removes comments, strings and `#define` lines.
  - It runs source equivalents of the FERS W patterns, with the same pattern ids. It also recognises TESFile `+0x370/+0x372` and TESDataHandler `+0xFC0/+0xFD8` when a function's own struct copy names them.
  - It separates library code (Scaleform, Havok, Havok Script, zlib, crypto, expat, DirectXTex, …).
  - Its output holds only addresses, the decomp's names and counts; no source is copied.
- **Status:** counts are source counts (UNVERIFIED against the binary until the FERS report comes). The code read below is CONFIRMED by the byte match; the names are the decomp's (STRONG).

### Counts (engine code)
- **W-1/W-2:** 297 functions contain at least one bit pattern.
  - 25 random hits per pattern were sorted by hand into "form ID" or "other": `>> 24` 8 of 25, `<< 24` 6 of 25, `& 0xFFFFFF` 3 of 25, `0xFF000000` 8 of 25.
  - The "other" hits are colours, form flags (`iFormFlags >> 24`), byte order, BGSMod container headers, and Scaleform hash code that the library filter misses.
  - **68 functions** combine a bit pattern with a form ID by name, a TESFile index or the converter. Estimate of real form-ID bit handlers: **about 60–100**.
  - The conversion itself is central: `0x131FA0` (10 callers), `0x12F980` (8), and `0x1549F0` (313 functions, 517 calls).
- **W-3:** at least 1,754 functions use the form ID by name (`iFormID`, `GetFormID`, …), a lower bound.
- **W-4: 11 functions** use the form map global `0x1458D36C8` directly:
  - the TESDataHandler constructor and destructor, `ClearData`, `HotLoadPlugin`;
  - the TESForm constructor, `GetFormByNumericID`, `SetFormID`, `0x153940`, `0x154A50`, `0x154B80`;
  - a console command and `LoadGameCleanUp`.

  The key is the 32-bit ID, hashed with CRC32 (B4: CONFIRMED).
- **W-5 (also G3 for T1):** 19 functions use `+0xFC0`, 3 use `+0xFD8`.
  - Most of them manage the arrays: building, clearing, hot-loading, saving the plugin list.
  - The top-byte lookups are `GetCompiledFileForFormID` `0x11AE30` (2 callers by name), `BGSConstructFormsInAllFilesMap::GetFileForFormID` `0x179780` (2 callers) and `0x1406135D0`.
  - The common path from a form to its plugin is `TESForm::GetFile` (`0x153690`, the form's own file list). It does not use the top byte, so under T1 it still names the real plugin. G3 is therefore smaller than feared. The remaining work is the callers of those three top-byte lookups (binary xrefs in FERS, because source names miss callers under other names).
- **W-6: saves use 3-byte RefIDs (CONFIRMED).** `BGSSaveGameBuffer::SaveFormID` (`0xD09A20`) writes 3 bytes through `BGSNumericIDIndex::SetNumericID` (`0xCFF4E0`):
  - an ID with byte `00` → type `01` + its 22-bit local ID;
  - byte `FF` → type `10` + 22 bits;
  - any other plugin → type `00` + its index in the save's form-ID table (`BGSSaveLoadFormIDMap::AddFormID` `0xCDB160`), whose entries are 32-bit IDs (RL-0041);
  - `GetNumericID` (`0xCFF490`) reverses it.

  For W this is partly good: plugin references in a save are table indexes, so a wider ID needs only the table entries widened. Saves still change format, though: a new table entry size and a new save version.
- **W-7:** `GameScript::HandlePolicy::GetHandleForObject` (`0x12E2370`) builds a 64-bit handle as `PackHandle(formID, 16-bit extra, type)`, and `GetObjectForHandle` (`0x12E28C0`) reads the form ID back from the low 32 bits. Papyrus saves write form IDs as 4 bytes (`DataFileHandleReaderWriter::WriteFormID` `0x12E4850`). A wider ID has no room in the handle: W needs a new Papyrus handle format, which F4SE co-saves also use.
- **W-8:** `TESDataHandler::GetNextID` (`0x115740`):
  - takes IDs from `iNextID` (`+0xFA0`), keeping the `FF` byte;
  - wraps at local `0x3FFFFF` back to `0x800`, so created forms never exceed 22 bits, which is what the 3-byte RefID needs;
  - reuses released IDs after checking that nothing still holds them (the form map, the save tables, one more check `0x153090`).

### Verdict against the decision rule (`RESEARCH_TASKS_W.md`)
- The real ID bit handlers are well under "low hundreds" ✓, and the form map has few owners ✓.
- But saves use 3-byte RefIDs, and Papyrus handles have no spare bits. By the rule, **W stays on hold.**
- The cost of W is not the bit handling, which is small and central. It is the **storage**:
  - the 32-bit field in every form (W-3, ≥ 1,754 functions);
  - the save table;
  - the Papyrus handle;
  - every F4SE plugin that assumes 32 bits.
- An implementation via `f4_decomp_exe` would be a research build on the user's GOG copy only (RL-0044).

### New: index `0xFD` is special in previs culling (affects A4 and today's game)
- `BSPreCulledObjects` keeps one map from ID to 3D object (`UpdateIDto3DMap` `0x2809160`). References are registered by their form ID.
- The engine's runtime precombined meshes are registered with IDs it makes up: `0xFD000000 | (cellX % 32 << 5 | cellY % 32) << 14 | counter & 0x3FFF`. It does this in `TESObjectCELL::RegisterCombinedObjectVisibility` `0x3B46B0`, and in `0x3B4830`, `0x3CC930` and `0x3CCA00`.
- `UpdateIDto3DMap` tracks the highest index byte seen, except `0xFD`.
- The previs readers (`AddToCullingGroup` `0x2809EE0`, `0x280A160`, `0x280A3C0`):
  - look an ID up directly when its byte is `00` or `0xFD`;
  - otherwise try it under **every** index from 1 to that maximum, skipping `0xFD`. That is how previs data finds references whatever their plugin's index.
- **Consequences (CONFIRMED in code; effect in game UNVERIFIED):**
  - a full plugin that loads at index `0xFD` (today: the 254th full plugin) shares the ID space of the runtime precombined meshes. Its references can collide with them in this map, and previs lookups never try `0xFD` for other plugins' IDs;
  - **A4:** with 254 or more full plugins, `PlanIndexSharing` put the slot at `0xFD` (keep = limit − 1). **Decided by the user (2026-12-26), done in 0.10.19:**
    - the slot never takes `0xFD`: 252 real plugins keep `0x00`–`0xFB` and the slot takes `0xFC`;
    - the limit check (`WARNING: full plugin at index FD`) and the offline projection name a full plugin at `0xFD`;
    - **0.10.20 (also decided by the user):** A4 starts sharing at 254 full plugins instead of 255, so the 254th never gets `0xFD`. With exactly 254, two plugins share (positions 252 and 253) and the slot takes `0xFC`.

## 2026-12-26 · RL-0046 · Gate G3 in the decomp source: top-byte lookups and file-local IDs

- **Source:** f4_decomp `5269ab4` (RL-0044).
  - Callers come from the decomp's own reference tables with `atlas/tools/w-source-census/callers.py` (new). It catches calls under any name, but not calls through pointers or vtables.
  - Inlined copies were found by their shape in all engine code: `>> 24`, `== 0xFE`, then `>> 12` with `& 0xFFF`, or an array indexed by a value from `>> 24`.
- **Status:** the code is CONFIRMED by the byte match; names are the decomp's (STRONG); effects in game are UNVERIFIED. FERS xrefs on the GOG profile are the cross-check.

### A. Top-byte → plugin lookups: 7 functions, the complete set in the source

| Function | What it looks up | Callers | Under A4 (T1) |
|---|---|---|---|
| `TESDataHandler::GetCompiledFileForFormID` `0x11AE30` | data handler arrays (inline `TESFileCollection::GetFile`) | `Workshop::GetWorkshopMenuNodeOriginFileIndex` `0xBF7A10`, `0xBF7BB0` | the workshop menu's origin of an item: sharing plugins report the slot. Cosmetic (the origin of mod content), STRONG |
| `BGSConstructFormsInAllFilesMap::GetFileForFormID` `0x179780` | `GetFile(-1)` of the form if it exists; the top byte only for a form not yet loaded | `AddReference` (cell `0x178FD0`, worldspace `0x1791D0`) | a reference to a not-yet-loaded form of a sharing plugin is filed under the slot. Effect UNKNOWN |
| `0x1406135D0` (voice path) | data handler arrays, inline | `DialogueResponse` constructor `0xCA1BF0` | **breaks:** the voice folder becomes `Sound\Voice\AtlasSlot01.esp\…` |
| `PrecombinedCell::0x36A220` | data handler arrays, inline | — | precombine paths. Safe only because plugins with precombines/previs are excluded (decision 3) |
| `BGSFormStreamer::ReadForm` `0x30C030` | the streamer's own file collection | `TESNPC::LoadSharedPlayerData` `0x5BD020`, `0x5C9590`, `0x5C95C0`, `0x5C95F0` | UNKNOWN: depends on how that collection is filled |
| `0xCDE410` | the save's plugin table | (RL-0041) | the save path; C3 covers it |
| `0x128BB0` | an unidentified table (`self+0x18`, count `+0x28`) | none direct | UNKNOWN |

`0x148C40` (`CalcTemplateForRef`) matched the shape but indexes a CRC table: not a lookup.

### B. Top byte compared with a plugin's index: 1 function
- `TESObjectREFR::InitItemImpl` `0x3ED0F0`: `if ((formID >> 24) != GetFile(-1)->GetCompileIndex() || HasLocationRefType(0))` registers the reference with its location as a special reference.
- It catches references overridden by another plugin.
- **Under A4:** when one sharing plugin overrides a reference of another, both indices are `S`, so the registration is skipped. This is a behaviour change (STRONG).

### C. Runtime local ID used as the plugin's own ID: 9 functions (new class)
All of them take the plugin from the form's file list (`TESForm::GetFile(0)`, the real plugin under T1). Then they take `formID & (light ? 0xFFF : 0xFFFFFF)` as its ID inside that plugin. **Packing changes that value**, so for a sharing plugin:
- `TESNPC::GetFaceGenGeomFileName` `0x5B8F90`: the FaceGen head mesh (the format string is in `.rdata`, `0x142CBAE18`);
- `0x5B57F0` and `BSFaceGenUtils::UpdateFaceCustomizationTexturesFunctor` `0x6938A0`: face textures `Textures\Actors\Character\FaceCustomization\<plugin>\<id>_d/_msn/_s.dds`;
- `0x6124F0`: the voice file name `<id>_<n>`, called by the voice path above (whose folder is also wrong);
- `BGSStaticCollection::InitItemImpl` `0x2FCE40` and `BuildCreatedNIFName` `0x2FE850`: `SCOL\<plugin>\CM<id>.NIF`;
- `0x3AE720` and `0x3AE7B0`: the interior cell block (`id % 10`) and sub-block (`id % 100 / 10`), used by `BGSConstructCellBlocksMap` / `BGSConstructCellSubBlocksMap::AddCellForm` and `TESObjectLAND::CreateGroupData`. A new interior cell would be filed under a different block. Effect UNKNOWN;
- `0xB835D0` (called by `HolotapeMenu::Call` `0xB828A0`): a holotape program path, STRONG.

Not affected: `BSFaceGenManager::QueueHeadParts` `0x6795C0` names generated textures after the full runtime ID with no plugin folder, which already changes with the load order today.

### Verdict
- **G3 is not passed as designed.** Packing moves form IDs inside the slot's 24-bit space, and the engine names a plugin's assets after the original local IDs.
- Plugins with NPCs (FaceGen), voiced dialogue, SCOLs or new interior cells would lose or misplace assets. That is most content mods.
- **Options for the user:**
  - **(a) a fourth change, C4:** at these 9 sites plus the voice folder, translate a packed ID back to its plugin and file-local ID through the registry. That is about 10 sites, each a hook or patch, each needing its own gate.
  - **(b) wider exclusions** in the dry run, so only plugins without those records share.
  - **(c) both:** (b) first, then (a) site by site.
- **Next, read-only:**
  - the dry run could count, per sharing plugin, the NPC_, INFO, SCOL and new interior CELL records, to show how many plugins each option would keep;
  - FERS xrefs on the GOG profile should confirm the caller lists above.

### RL-0046 follow-up (0.10.21): options (b) and (c) started, (a) proposed
- **The dry run now applies option (b).** For each sharing plugin it counts:
  - new NPC_, INFO and SCOL records;
  - new interior cells. A cell's interior flag is read from its DATA subrecord. A cell without DATA counts as interior, which fails closed;
  - edits of placed references (REFR, ACHR, PGRE, PMIS, PARW, PBAR, PBEA, PCON, PFLA, PHZD), by master.
- A plugin with any of the local-ID records, or one that edits references of another plugin that still shares, is excluded and told to move up.
- The `A4 dry run done` line says how many would share with C4 (option a), i.e. excluded only by precombines or unreadable data. That shows what C4 would gain on the user's own load order.
- **Option (a), C4, is a proposal:** `PROPOSAL_A4_INDEX_SHARING.md` §2.7, 10 sites (L1–L10), with gates and a testing strategy. Nothing is hooked.
- The holotape site `0xB835D0` is left out: its record type and effect are UNKNOWN.

## 2026-12-26 · RL-0047 · Gates G2, G4, G5, the C1–C3 sites, precombines, and a map, from the decomp source

- **Source:** f4_decomp `5269ab4`, read only. Callers come from `callers.py` (RL-0046).
- **Status:** the code is CONFIRMED for 1.10.163 by the byte match, names are STRONG, and effects in game are UNVERIFIED.
- The bytes of every site below are not in any log yet. 0.10.22 adds them to the code comparison's default list (`bCompareCode=1`).
  - **Wrong for C3 (RL-0049 B):** all 335 bytes of `0xCDF570` were already in the December logs (RL-0042).

### A. How plugins get their index and are loaded (G2)
- `TESDataHandler::CompileFiles` `0x116C20` is called by `Main::InitTES` `0xD379E0` and `Main::PerformGameReset` `0xD3B800`. It runs in this order:
  1. walks the file list (`listFiles`, `+0xFB0`, load order). Each checked plugin not yet in the compiled collection is added to `files` (`+0xFC0`) or `smallFiles` (`+0xFD8`);
  2. sets the plugin's index with `TESFile::SetCompileIndex` `0x1304E0`, to `(uint8)array position`, or `FE` and a 16-bit light index;
  3. **immediately** calls `RegisterAdditionalArchivesForFile(name, index)` `0x11D410`;
  4. after the loop: `iNextID = 0xFF000800`, then every compiled file is opened (`OpenTES`) and its form count summed;
  5. loads the records with `0x120C80`. It walks `listFiles` in **load order** and calls `ConstructObjectList` `0x118750` for each file whose index byte is **not `FF`** (`0x130540`), with the active file last.
- **G2: passed in the source (STRONG).** The records are loaded by walking the load-order list, not by index, so sharing plugins load in load order like the rest. One condition: a sharing plugin's index must not be `FF`, and under C1 it is the slot's (`FC`). Stage 1 still observes it.
- `SetCompileIndex` `0x1304E0` also writes the index into the top byte of `+0x330` and passes it to an object at `+0x50` (`0x1B55BD0`, which stores it at `+0x1A8`), except for `FE`. **C1 must use this setter**, never write `+0x370` alone.
- **Today's behaviour beyond 254 full plugins (new, STRONG):**
  - the plugin at full position 255 gets `FF`, so **its records are never loaded**. `0x120C80` skips it, and `BGSFormStreamer::ReadHeader` `0x30BC80` also treats `FF` as missing;
  - the plugin at position 256 gets `00`. Its IDs collide with Fallout4.esm's, and **its BA2 archives are not registered**: `0x11D410` returns at once for index 0, the index meant for Fallout4.esm;
  - from position 257 on, IDs collide with an earlier plugin's.
  - The offline projection notes all three since 0.10.22.

### B. C1 moves (correction to the proposal)
- The proposal put C1 "after `0x116C20`". **That is too late:**
  - the archives are registered inside the index loop with the index of that moment. A sharing plugin at `00` would keep no archives, and the CDX index (below) would get the wrong byte;
  - the record load runs inside `0x116C20` too.
- **C1 is now a hook on `SetCompileIndex` `0x1304E0`.**
  - For a planned sharing plugin and a full index, it passes the slot's index instead. Everything else gets the original code.
  - Callers: `CompileFiles`, `HotLoadPlugin` `0x11B8C0` (console hot load) and `TESFile::AddToDataHandler` `0x130570` (via `0x1158C0`).
  - Only the `CompileFiles` path shares. The other two keep the original value, and Atlas logs it.
- The slot loads before every sharing plugin (position ≤ keep), so C1 can check that the slot really got index `S` **before its first change**, and refuse everything if not.
- ~~A second `CompileFiles` (`PerformGameReset`) does not call the setter again for files already in the collection (`IsInCollection`).~~ **Wrong (RL-0049 C):** the reset empties the collection first, so every index is set again.

### C. C2 and gates G4 and G5
- **`0x131FA0`, 55 bytes, a leaf (no calls):**
  - it clears the top byte;
  - then, if the light flag (`+0x334` bit 9) is set, it writes `FE`, the light index from `+0x372` and the low 12 bits;
  - otherwise it writes the `+0x370` index into the top byte.
  - This matches RL-0025.
- **10 direct callers.** These include `TESFile::ReadFormHeader` `0x132740` (every record) and `TESForm::AddCompileIndex` `0x1549F0`, which has **323 direct callers**: the loaders of form-ID fields.
- `AddCompileIndex` skips IDs `0x001`–`0x7FF`, so packing from `0x800` never meets them.
- **G4, cost (estimate):** a call per record plus one per form-ID field. That is millions of calls per start, the same order as the A3 trace, which measured no startup change (RL-0019).
  - C2's fast path is one byte compare (`+0x370 == S`), true only for the slot and sharing plugins.
  - Every other plugin pays a jump and a compare, a few ns. At 10–20 million calls that is roughly 20–80 ms per start (estimate, UNVERIFIED). Stage 1 measures it.
- **G5, hook site:** a 55-byte leaf can be replaced in full by a detour to Atlas code that does the same thing for every other owner.
  - The refusal rule is as A3's: the entry bytes must equal the bytes read in game, or there is no hook (RL-0042 found another mod's patch elsewhere).
  - A detail found in the source: a local of `0` (a null reference) should stay `0` (`S << 24`), as it is today, not become the reserved local.
- **`BGSFormStreamer::ReadForm` `0x30C030`, UNKNOWN in RL-0046, is covered by C2:**
  - the streamer builds its own table by **name** from the stream header (`0x30BC80`);
  - the top byte indexes that table;
  - then it converts through `0x131FA0`.
  - Its user is `TESNPC::LoadSharedPlayerData` `0x5BD020`.

### D. C3
- **`SavePluginList` `0xCDF570` writes `(uint8)files.size`, then that many names from `files[0..]`,** then a 16-bit count and the light names.
  - With 257 full plugins the count is `1`: only Fallout4.esm is written (CONFIRMED in the source, the cause RL-0036 inferred).
- **`LoadPluginList` `0xCDF6D0`:** looks each name up and keeps compiled files. A missing name gives a null entry and the "missing file" warning.
- **C3 is therefore only the count:** write `keep + 1`, the kept plugins plus the slot, which are `files[0..keep]` in load order. With the real limit that is 253 entries, `00`–`FC`. The sharing plugins are `files[keep+1..]` and are left out.
  - On load, a saved packed ID `S|p` is mapped to `files[S]` = the slot, then through `0x131FA0` (owner: the slot, not a sharing plugin) to `S|p` again. That needs the registry to be the same as when saving (§2.5 check).
- **The patch shape** (count read or entry hook) waits for the bytes. Changing `files.size` around the call is rejected: it would change an engine structure that other threads read.

### E. Precombines and previs (for decision 3 and the runtime baker)
- **The precombined mesh path** (`PrecombinedCell` `0x36A220`) is `PreCombined\<plugin>\<cell local ID>_<hash>_OC.NIF`, plus `_Physics.NIF`.
  - The plugin comes from the cell's **runtime ID top byte**, and there is no folder for `00` (Fallout4.esm).
  - So it is the plugin that **defines** the cell, never the one that edits it.
- **The previs file** (`TESObjectCELL::GetVisibilityFilename` `0x3BE490`) is `Data\Vis\<GetFile(0)>\<id & 0xFFFFFF>.uvd`.
  - It uses the defining plugin, and the ID from `+0xE8` (if set) or the cell's own.
  - That is one more local-ID site (L11). It matters only for new cells, which are excluded.
- **The CDX geometry index** (`CDX::Register` `0x36DF80`, through `BGSCombinedCellGeometryDB::RegisterResourceIndexList` from `0x11D410`) reads `<plugin> - …cdx` keys.
  - Keys with top byte `0` (cells of Fallout4.esm) are kept as they are.
  - Every other key gets the registering plugin's **index**, so under sharing it would get `S`.
- **Consequence (STRONG, a candidate, not applied):** a plugin that only edits **Fallout4.esm** cells' precombines or previs is reached through Fallout4.esm's name and index everywhere above, so sharing does not move its files.
  - The open part is the previs readers' index loop (RL-0045: an ID whose byte is not `00`/`FD` is tried at indices 1..max). Do they handle refs of a plugin at `S`?
  - If an in-game test shows it works, decision 3's "override cells only" exclusion could be narrowed to override cells of masters other than Fallout4.esm.
- **For a runtime baker:** precombined files are looked up by the defining plugin's name and the cell's file-local ID. The `CDX` keys carry the index, and the previs table uses `FD`-prefixed runtime IDs (RL-0045). A baker that writes new files must name them by those rules.

### F. The map
`PLUGIN_INDEX_MAP.md` (new) lists every engine function found so far that assigns, stores, converts, compares or looks up a plugin index or a form ID's plugin. It notes the A4 change that covers each, or why none is needed. It is the checklist for future designs.

### RL-0047 follow-up (0.10.23): the candidate and the save count are measured
- **The dry run now measures the RL-0047 E candidate.** For each sharing plugin it counts the edits of Fallout4.esm cells (its first master, by name) apart from other edits.
  - A plugin excluded only for precombines/previs, all in Fallout4.esm cells, is flagged as a candidate. It stays excluded.
  - `A4 dry run done` gives the number of candidates, and how many of them also have no local-ID records. Those would share if the candidate is proven in game.
- **New line `A4 save plugin list (C3, RL-0047)`:** the 8-bit count the save writes today (`full plugins & 0xFF`), and `keep + 1` with C3.
- Nothing else changed: the exclusions, the packing and the registry are as in 0.10.21.

## 2026-12-30 · RL-0048 · Review: keeping pace with the decomp and the scene

**Why:** the decomp is renamed by many people every day, and the modding scene has moved to a new game build. This entry checks that our evidence still holds, and records what changed around us.

### A. The decomp moved 72 commits; our citations still hold (CONFIRMED)
- **New tool:** `atlas/tools/w-source-census/decomp_sync.py <atlas repo> <old clone> <new clone>`.
  - It collects every RVA Atlas cites: the address database, the code comparison's default list, the map and the A4 proposal.
  - For each RVA it compares the old and new commit: the function's name, its name source (`// src:`), and whether it is still a function start.
  - It prints names and addresses only, never decomp code.
- **Run:** pin `5269ab4` against `cd27b1b` (2026-12-30), 94 cited RVAs:
  - 91 unchanged in name and source;
  - none renamed;
  - 3 not function starts, all as expected:
    - `0x3C2F30` and `0x3C2F90`, the Multiplexer's rejected `LookupModByName` and `LookupByID`. In the decomp they fall inside unrelated functions: `TESObjectCELL::ActivateAllSubmergedReferencesIslands` (`0x3C2DA0`, +0x190) and `FUN_1403c2f70` (+0x20). That is independent support for RL-0005's rejection;
    - `0x58D36C8`, a global (the form map), not a function.
- **New pin:** `cd27b1b2ed6682f63bcf45d86d1a9aa11750cd2b`. Re-run the tool whenever the decomp has moved, before relying on one of its names.

### B. A code identity check that needs no GOG file
- The decomp publishes its own check of the plain 1.10.163 code (`build/image_check.json`): 16 byte ranges with SHA-256 hashes, of which 15 must match.
- With `bCompareCode=1`, AtlasDiagnostics now hashes the same 16 ranges in the running game. It logs `Code identity check (f4_decomp image_check)` with `Matched N of 16`.
  - 15 or more: the running code is the code the decomp, and so RL-0044 to RL-0047, describes.
  - Otherwise each mismatch is logged. Causes: another build, or a mod that patched that code.
- This replaces the GOG comparison for the question "is this the code we studied?". The GOG comparison is still needed for the per-function bytes of the hook sites.
- **Status:** UNVERIFIED until the next in-game log.

### C. The A4 dry run works offline and for any game version
- `atlas-inspect a4plan <Data> <plugins.txt> [--limit N] [--ccc Fallout4.ccc]` runs the same plan as the in-game dry run.
- It reads only plugin files and plugins.txt, so it needs neither the game nor 1.10.163.
- The helpers that put the implicit masters and Creation Club plugins first moved into Atlas.Research, so both use the same load-order model.

### D. The scene (web search, 2026-12-30; sources below)
- **Current build: 1.11.240** (Anniversary, August 2026), with F4SE 0.7.9, and Address Library for 1.11.240 since 2026-08-21. Many new mods support only that build.
- **No mod found that raises the 254 full-plugin limit.** ESL flagging and merging remain the community's answer, so A4's goal is still open.
- **Runtime precombine/previs tools now exist:**
  - Runtime Precombines (Precombines Baker), tested on 1.11.240;
  - Batched Runtime Object Combiner (BROC), which combines objects in memory;
  - Precombine And Previs Guardian F4SE;
  - Runtime Previs Breaker.
  - Their pages refuse automated reads, so how they work and which builds they support is UNKNOWN.
  - Two effects on Atlas:
    - they may patch functions we fingerprint;
    - if precombines are built in memory, decision 3's precombine exclusion might be relaxed for plugins they cover. That needs a test, not an assumption.
- **Belief, UNVERIFIED:** F4SE 0.7.x loads only plugins that export `F4SEPlugin_Version`. Our DLL exports only `F4SEPlugin_Query` and `F4SEPlugin_Load`, so it would not load on 1.11.240. This does not matter for 1.10.163, which uses F4SE 0.6.23.

### E. Decision for the user
Atlas's evidence (the decomp, the GOG analysis, the 951-plugin match) is all for 1.10.163. A port to 1.11.240 would need:
- its own address database (rule: one per version);
- its own verification, with no decomp of that build;
- the `F4SEPlugin_Version` export.

The offline tools already work there. Whether to start that port is the user's decision, not a research result.

**Decided (user, 2026-12-30): Atlas stays on 1.10.163.** That is the build it is being made for. No 1.11.240 research or address database is planned. The offline tools stay version-independent, as they are today.

**Sources:**
- https://www.nexusmods.com/fallout4/articles/6251
- https://steamcommunity.com/app/377160/discussions/0/3195868146177980162/?l=english
- https://www.nexusmods.com/fallout4/mods/111987
- https://www.nexusmods.com/fallout4/mods/109796
- https://www.nexusmods.com/fallout4/mods/107272
- https://www.nexusmods.com/fallout4/mods/112003
- https://www.nexusmods.com/fallout4/mods/46403
- https://github.com/ianpatt/f4se/releases
- https://modlag.com/fallout4
- https://en.univers-simu.com/news/fallout-4-update-aout-2026-mods-f4se-126359/

## 2026-12-31 · RL-0049 · Second review against the decomp: a design bug found, C3 reduced to 7 bytes, and a packing rule that keeps local IDs

- **Source:** f4_decomp `cd27b1b`, read only, and the user's December logs (the RL-0042 second run).
- **Status:** the code is CONFIRMED for 1.10.163 by the byte match, names are STRONG, and effects in game are UNVERIFIED. Nothing is hooked or patched.

### A. Design bug in C2: files are copied per thread (STRONG)
- `TESFile::GetThreadSafeFile` `0x1322B0` returns the original file object on the main thread. On any other thread it returns a **copy** made by `GetThreadSafeFileForThread` `0x132B60`.
  - The copy gets the original's index (`+0x370`) and light index (`+0x372`), and a link to the original at `+0x08`.
  - The index is written inline, not through `0x1304E0`.
- `0x1322B0` has 17 callers. Most run while the world streams in:
  - cells: `LoadAllTempData` `0x3BD6A0`, `LoadCell` `0x492560`, `PrefetchCellData` `0x492160`;
  - references: `ConstructUnloadedRef` `0x18CBB0`, `LoadPersistentRefChunk` `0x37F3D0`;
  - landscape `0x3A09E0` and `0x492D60`, quests `0x5DE450`, descriptions `0x14FCB0`.
- **Consequence:** C2 as proposed finds the sharing plugin by its file pointer. A copy's pointer is in no table, so its records would resolve to nothing. Start-up and the main menu would look right, and references would go missing only during play.
- **Fix, now part of the design:** C2 follows `+0x08` to the end before it looks the file up. The model test below fails without it.
- RL-0030 saw this copy and judged T1 safe there. That was right about the index and missed the pointer.

### B. C3 is a 7-byte change, and its bytes were already known
- **Correction:** RL-0047 and the proposal said the C3 bytes were pending the next log. All 335 bytes of `0xCDF570` were in the December logs, and equal to the GOG file (RL-0042).
- The save's full-plugin count is read once, at **`0xCDF598`: `0F B6 9F D0 0F 00 00`** (`movzx ebx, byte ptr [rdi+0xFD0]`). That value is both the byte written and the loop's bound.
- **Proposed replacement, the same 7 bytes long: `BB <keep+1 as 4 bytes> 66 90`** (`mov ebx, keep+1`, then a 2-byte no-op). With the real limit: `BB FD 00 00 00 66 90`.
  - The address is 8-byte aligned, so it is one atomic write. The eighth byte (`8D`) stays the same.
  - No jump lands inside it, and neither form changes the CPU flags.
  - No detour is needed, and undoing it restores 7 bytes.

### C. C1 can be one redirected call, and must work on every pass
- `CompileFiles` `0x116C20` sets a full plugin's index with a call to `0x1304E0`. Redirecting that call, instead of hooking the shared setter's entry, has three advantages:
  - no instructions are moved;
  - no test of who the caller is;
  - the console hot load `0x11B8C0` and `AddToDataHandler` (via `0x1158C0`) are not touched at all.
- The address of the call comes from the bytes of `0x116C20`, which are in the default list.
- **Correction to RL-0047 B:** `PerformGameReset` `0xD3B800` calls `ClearData` `0x1170B0` first. That sets every index to `FF` (`0x130530`) and empties both compiled arrays. The next `CompileFiles` then sets **every** index again. So C1 must act on each pass, and must check each time that the slot got `S`.

### D. A better packing rule: keep the record's own local ID when it is free (proposed, decision 5)
- **Accepted by the user (2026-12-31).** The dry run plans with it since 0.10.26. The numbers from the user's load order are still to come.
- RL-0046 C found that the engine names FaceGen, face textures, voice files, SCOL meshes, interior cell blocks and `.uvd` files after the form's **real plugin** and its low 24 bits. The plugin is already right under T1. Only the 24 bits change, and only because A4 packs from `0x800` upwards.
- **So do not change them.** A sharing plugin's record keeps its own local ID in the slot if no other sharing plugin has it. Only records that clash move, to the top of the slot (`0xFFFFFE` downwards).
  - Records the engine finds by local ID (NPC_, INFO, SCOL, new interior CELL) **must** keep it. They are placed first, and a plugin with a clash among them may not share.
  - Eight of the ten C4 sites (L1–L4, L6–L9) then need no hook. Left are **L5**, the voice folder `0x6135D0`, for plugins with dialogue, and **L10**, `0x3ED0F0`, for plugins that edit another sharing plugin's references.
  - New cells with precombines stay excluded: `0x36A220` finds their plugin by the index byte.
  - A DLL or script that computes `index << 24 | local` gets the right form for every record that kept its ID.
- **Previs:** the readers (`0x2809EE0`, `0x280A160`, `0x280A3C0`) take an ID whose top byte is not `00` or `FD` and try it under every index `1..max`. They find a reference by its 24-bit local ID alone. So a plugin with precombines in Fallout4.esm cells (the RL-0047 E candidate) could only work if its **references** keep their IDs too. Under the old rule it would have failed.
- **Cost:** the registry is append-only, so the IDs of a removed plugin stay taken. A later plugin that must keep one of them is refused until the registry is rebuilt, and that needs a new save or the user's consent.
- **Measured, not applied:** the dry run reports this rule beside the accepted one (`A4 if records keep their local IDs (RL-0049)`).

### E. Unknowns resolved
- **Readers of the index byte:** `0x1304D0` has 8 callers: `CompileFiles`; the "mods loaded" checks `0x11E4D0` and `0x1204B0`; `BGSFormStreamer::ReadHeader` `0x30BC80`; `InitItemImpl` `0x3ED0F0` (L10); `TESNPC::Load` `0x5AF310`; `0x5BDB50`; and `CheckNPCUsesPreCalcFace` `0x679B20`. In all but L10, `S` behaves like any normal plugin's index.
- `0x128BB0`: "get file by form ID" of the plugin-file collection, out of line. It has no direct callers.
- `0xB835D0`: gives the holotape menu the local ID of a text-replacement form. A kept ID stays right.

### F. The logged Steam code agrees with the decomp (CONFIRMED for 14 functions)
- **New tool:** `atlas/tools/w-source-census/log_vs_decomp.py <decomp> <log>`. It takes the bytes in an AtlasDiagnostics log and checks each function's size and every call target against the decomp's tables.
- **Run on both December logs:** 14 functions, 258 calls out, **all 258** to the address the decomp names. 135 of 137 data references are named too (the other two are in `0x5BD020`; unnamed constants are normal).
- **Controls:** one changed call byte gives a MISMATCH, an entry jump is reported as a patch, and a lost line is reported as missing bytes.
- **Limit:** it cannot see a small patch that changes no call. It reports `0x112FB0` as agreeing, although another mod changed 4 bytes in it (RL-0042). That still needs the GOG comparison.

### G. Errors found in our own code, all fixed
- The fingerprints used `.pdata`, which covers only the first part of a function the compiler split: 54 of 234 bytes for `0x132740`, 82 of 624 for `0x1558D0`. `0x1304E0` was logged as 64 of 68. The default list now has every function's full size, and the log holds every byte.
- The plugin reader:
  - stopped at a structural error, but the plugin still counted as checked for precombines. It is now excluded as not readable to its end;
  - did not count a record with an unknown master byte as the plugin's own, though the engine does (RL-0031).

### H. The A4 core as tested code
- `atlas/identity` holds the registry and the C2 translation as plain functions: no hook, no game memory. The dry run uses the registry. Nothing calls the translation except its tests.
- The tests run both against a **model** of the engine, built only from the findings in this log: 300 full plugins, a game reset, per-thread copies, saves with a changed load order, and plugins that start or stop sharing. The unmodified model shows today's failures (one plugin never loaded, IDs colliding, two names in the save).
- A model is a design check. It is not evidence about the game.

## 2027-01-01 · RL-0050 · Medium plugins: what the MediumMasters mod does, and two design bugs in A4 it exposed

- **Source:** three files the user supplied from Nexus mod 113060 by Jaymach ("Medium Masters"): the 1.10.163 DLL (1.0.0 beta 13), the xEdit script that sets the flag, and a plugin counter. The mod's page could not be found by web search. Checked against f4_decomp `cd27b1b`.
- **Method:** read only. The DLL was disassembled, never run. Every address it patches was matched to its decomp function.
- **Licence:** none is stated. This entry records facts and behaviour. None of its code is in this repository, and none may be copied.
- **Status:** what the files do is CONFIRMED by reading them. How the mod behaves in game is UNVERIFIED. The engine facts in A and B are CONFIRMED in the code, and their effect in game is UNVERIFIED.

### The format
- TES4 flag `0x400`, and not light. Runtime ID `FDxxyyyy`: `xx` = which medium plugin (256), `yyyy` = the record, `0001`–`FFFF`.
- 253 full plugins (`00`–`FC`) fit beside it, and 4,096 light ones. A full plugin at `FD` clashes (the mod warns).
- The unmodified 1.10.163 engine ignores the flag and loads such a plugin as a full one.

### What the DLL does
- It keeps its **own list** of medium plugins. They are not in the engine's two compiled lists. It sets the file's index to `FD` and keeps the medium number in the light-index field.
- A flagged plugin whose next object ID is above `0x10000`, or the 257th, loads as a full plugin.
- It replaces the file-local → runtime conversion (`0x131FA0`) and patches over 50 places: load, asset names, previs and precombines, terrain, lookups, `coc`, Papyrus. It checks the original bytes at each place and patches nothing if one differs.
- **Cells of medium plugins with precombines or previs:** it keeps `FDxxyyyy` out of the previs map, where the engine puts its own `FD` IDs (RL-0045), and draws those objects as ordinary ones.
- **Saves:** medium plugins are not in the save's plugin list. The mod writes them to `<save>.fos.mm` and F4SE's co-save. **A save loaded without the mod loses the medium plugins' forms.**

### What the script does
- It sets the flag and the next object ID, and gives new IDs to records above `FFFF`, keeping the last four digits where it can. It refuses light plugins, and plugins into which others inject records above `FFFF`.
- It keeps voice files working by writing the old file name into each renumbered line (`IOVR`).
- Left to the user: FaceGen files of renumbered NPCs, SCOL meshes, and rebuilt precombines for renumbered cells. A renumbered record is a new form to an existing save.

### A. Design bug in C1: one file cache, keyed by the index byte (code CONFIRMED)
- `0x1304E0` sets the index and then calls `0x1B55BD0` (except for `FE`). That attaches the file to **one page cache for all plugin files**. Per-thread copies are attached the same way, in `0x132B60` (the call at `0x132CD0`).
- Reads (`0x1B54590`) look a page up by `((index << 24) | (offset >> 16)) + 1`, with 64 KB pages. On a hit, the file itself is not read. The default size is 5,000 pages (`uESMPageCacheMaxPageCount`), about 312 MB.
- **Consequence:** under C1 every sharing plugin has the slot's index, so each would get pages of the others.
- **Fix, now part of the design: C5.** `0x1B55BD0` (47 bytes, two callers) returns without attaching when the index is the slot's. That is how light plugins work today, and what the mod does for `FD`.
- **Correction:** PLUGIN_INDEX_MAP.md said this field was "set through C1's setter" and needed nothing more.

### B. More records must keep their local ID (code CONFIRMED)
- While the game runs, it goes back to plugin files for data it did not keep: cells, terrain, quest data, references in unloaded cells. `TESFile::FindForm` `0x130A20` walks the file's groups and asks the form whether a group is its own. The answer compares **the low 24 bits** of the form's ID with the group's label (`0x1547E0`).
  - Group labels are WRLD, CELL, QUST and DIAL records.
  - A single reference is found the same way, by `0x3BD030` (from `ConstructUnloadedRef` `0x18CBB0`).
- **Consequence:** a cell, worldspace, quest, topic or reference that **moved** in the shared slot is not found again in its file. Terrain, cell contents, quest data or references would be missing during play.
- **Fix, now in the planner (0.10.27):** these records must keep their ID too, or the plugin may not share. Two optional hooks (L11 `0x1547E0`, L12 `0x3BD030`) would lift that.
- RL-0049 D listed only the records that name files. That list was too short.

### C. Agreement with our own findings
- The mod's author found the same places independently: the index setter's callers, `0x131FA0`, the save's plugin list, and all ten of our C4 sites (L1–L10) plus the holotape one. That makes our list more trustworthy.
- The DLL checks the original bytes in the running game before it patches. One of its patterns lies in code our December logs contain, and it is equal.

### D. What it means for A4 and `.espx`
- **`.espx`:** the useful part of the idea is a new kind of plugin with its own ID space, made by converting existing ones. Medium plugins are that, with no new extension and no 64-bit IDs. Recommendation: do not build `.espx`.
- **A4:** medium plugins cannot clash with each other, because each has its own 16-bit space. Finding B makes A4's shared space look worse. A4's advantage is that nothing is converted, and that it takes plugins with more than 65,535 records.
- **The two cannot run together:** they patch the same functions.
- **Recommended (M1, DESIGN Option M):** work beside the mod, measure how many of the user's plugins fit it, and hold A4's hooks until then. The user decides.

### E. New in 0.10.27, all read-only
- `atlas-inspect medium`; medium plugins in the load-order prediction; the medium check, the longer must-keep list and the L11/L12 count in the A4 dry run; five more functions in the code comparison; a page-cache test in the engine model, which fails without C5.

## 2027-01-01 · RL-0051 · Decision: work alongside the MediumMasters mod; Atlas's checks made ready for it

- **Decision (user, 2027-01-01):** option M1 of RL-0050. Atlas works alongside the mod, and **A4 stays on hold**. What lifts or ends the hold: how many of the user's full plugins fit the medium format (`atlas-inspect medium`), and how many clash under A4 (the dry run).
- **Checked:** the mod's patched addresses (RL-0050) against everything Atlas reads or hooks.
  - **No overlap:** `TESForm::LookupByID` `0x152C90` (the A3 lookup trace), and all 16 ranges of the code identity check.
  - **Overlap:** 17 of the 39 compared functions. With the mod installed they differ from the plain game. The log now marks them.
- **Found and fixed:** the mod leaves medium plugins in the engine's file list, active, with index `FD`, and keeps them out of both plugin arrays. `File list (G1)` compares the list with the arrays, so it would have reported a wrong order. Medium plugins are now counted apart.
- **Status:** from reading the mod's code. UNVERIFIED in game until a log with the mod installed is in (TESTING §4.5 step 8).
