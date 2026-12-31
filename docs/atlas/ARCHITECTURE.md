# Project Atlas — Architecture

Status: Phase 0. The research and diagnostics foundations exist; no runtime hooks exist, by design.

## 1. Principles

1. **Research and runtime are separate deliverables.**
   - Research code (FERS, `atlas/research`) reads files and executables offline.
   - Runtime code is the only part that runs inside the game, and it may only use `verified` addresses.
2. **One definition of every engine fact.** FormID layouts live in `atlas/formid`; addresses in `atlas/data/addresses/<runtime>.tsv`; structures in `docs/atlas/STRUCTURE_DATABASE.md`. There are no magic numbers in feature code.
3. **Evidence travels with the fact.** Every address carries a status, a confidence, a source and evidence. Code refuses to act beyond what the evidence supports.
4. **Exact runtime keying.** Nothing is shared between 1.10.163 and any Next Gen build. Next Gen gets its own address file and its own verification.
5. **Independently testable components** with no unnecessary dependencies (enforced by the CMake targets).

## 2. Components

```
                     ┌──────────────────────────┐
                     │  FERS (C#/Ghidra)        │  executable analysis: functions, xrefs,
                     │  Atlas.Research (binary) │  CFG, subsystems, evidence → address status
                     └────────────┬─────────────┘
                                  │ verified/located addresses (TSV), function records
┌────────────────┐   ┌────────────▼─────────────┐   ┌───────────────────┐
│ Atlas.FormID   │◄──┤ Atlas.Research (files)   │   │ Atlas.Diagnostics │
│ codec, file→   │   │ plugin reader, load-order│   │ [ATLAS] log, per- │
│ runtime xlate  │   │ projection, (save reader)│   │ channel switches  │
└───────▲────────┘   └──────────────────────────┘   └─────────▲─────────┘
        │                                                     │
┌───────┴─────────────────────────────────────────────────────┴─────────┐
│ Atlas.Core  runtime detection · address DB + evidence policy ·        │
│             (later) hook manager that only accepts Resolve(…, Hook)   │
└───────▲──────────────────────────────▲──────────────────────────▲─────┘
        │                              │                          │
 Atlas.PluginManager            Atlas.Serialization         Atlas.Papyrus     ← Phase 2+ runtime modules
 (index monitoring, later        (save analysis,            (VM handle
  extended indexing)              FormID persistence)        diagnostics)
```

| Component | Location | Exists | Depends on | Purpose |
|---|---|---|---|---|
| Atlas.FormID | `atlas/formid` | ✅ | — | FID-001..006 model; `Decode`, `EncodeFull/Light`, `TranslateFileFormId` |
| Atlas.Core | `atlas/core` | ✅ (no hooks) | — | `RuntimeVersion`, `ReadExecutableVersion`, `DetectHostRuntime`, `AddressDatabase` with an evidence policy |
| Atlas.Diagnostics | `atlas/diagnostics` | ✅ (no hooks) | — | structured `[ATLAS]` events, INI switches per channel, rate limits, sinks |
| Atlas.Identity | `atlas/identity` | ✅ (0.10.25; not hooked) | — | A4's identity registry and ID translation as pure logic (RL-0049). The dry run uses the registry; only tests use the translation |
| Atlas.Research (files) | `atlas/research` | ✅ | FormID | plugin reader (validated against esplugin), load-order projection; a save reader is planned |
| Atlas.Research (binary) | FERS repo | ✅ (Phases 1–4) | Ghidra | function database, xrefs, CFG, subsystem evidence, export of findings |
| Atlas.PluginManager (observer) | `atlas/pluginmanager` | ✅ (read-only) | Research | reads `TESDataHandler` file arrays through a `MemoryReader` (no write operation exists), compares with the projection |
| Atlas Diagnostics plugin (A2) | `atlas/f4se` | ✅ (passive, no hooks) | PluginManager, Core, Diagnostics | `AtlasDiagnostics.dll` for F4SE 0.6.23: lifecycle messages, gated loaded-file observation |
| Atlas.Serialization | — | ❌ | Core, FormID, Diagnostics | save analysis (offline first), FormID persistence |
| Atlas.Papyrus | — | ❌ | Core, FormID, Diagnostics | handle and native diagnostics |
| `atlas-inspect` | `atlas/tools` | ✅ | all | research CLI |

Runtime modules (PluginManager, Serialization, Papyrus) will be F4SE plugins, or one plugin with separable modules. They link Core, FormID and Diagnostics and never each other.

## 3. Address resolution and hook policy

```
caller ──Resolve(runtime, "TESForm::LookupByID", Purpose::Hook)──► AddressDatabase
                                                                     │
       exact runtime match? ── no ──► refuse ("never shared between versions")
       status rejected?      ── yes ─► refuse
       status ≥ required?    ── no ──► refuse ("documented; hook requires verified")
                                 yes ─► RVA
```

| Purpose | Minimum status |
|---|---|
| Research (display/compare) | documented |
| Read memory / Call | located |
| Hook / patch | **verified** |

Status is raised only by a recorded procedure (`TESTING.md` §3): FERS evidence for `located`, plus runtime observation for `verified`.
The planned hook manager will accept only a resolved RVA, plus a byte signature checked at install time. If the bytes differ, the hook is not installed.
The check itself exists: `atlas::core::SignatureDatabase::Check` (signatures in `atlas/data/signatures/<runtime>.tsv`, generated by FERS Phase 6).
It refuses for another runtime, another RVA, a missing signature, too few bytes, or changed bytes.
`atlas::core::EvaluateHook` combines both checks into the single decision an installer must obtain (`atlas-inspect hookgate` runs it
offline against the executable). Choosing *where* to hook (entry detour vs call site vs pointer swap) is researched in FERS → Hook sites.

## 4. Diagnostics design (Phase 2 plan)

- **Channels:** Runtime, PluginRegistration, PluginIndexing, FormIdConstruction, FormIdTranslation, FormLookup, ReferenceResolution, Serialization, Papyrus. All are off by default.
- **Hot paths** (FormLookup) use `IsEnabled()` (one relaxed atomic load) and per-second rate limits; suppressed counts are reported.
- **First runtime observers** need no engine hooks:
  - F4SE messaging events (`kMessage_PostLoad`, `kMessage_GameDataReady`) to read `TESDataHandler` file arrays once they are located. This is read-only: it logs every file's name, `compileIndex` and `smallFileCompileIndex`, then compares them with `atlas-inspect loadorder` (predicted vs observed).
  - F4SE serialization callbacks, to observe co-save plugin tables.
- **Hooks** (lookup/translation tracing) come only after FN-0001 and the translation routine reach `verified`.
- **Output:** `My Games\Fallout4\F4SE\AtlasDiagnostics.log` (the previous run is kept as `AtlasDiagnostics.previous.log`), plus an optional in-memory sink for an in-game console command.

### 4.1 The A2 plugin as built

- `atlas/f4se/include/atlas/f4se/f4se_abi.hpp`: the F4SE 0.6.23 plugin ABI (PluginAPI.h), with x64 layout `static_assert`s.
- `atlas/f4se/src/diagnostics_plugin.cpp`: portable logic, unit-tested with a fake F4SE and fake engine memory.
- `atlas/f4se/src/dll_main.cpp`: Windows shell. It provides the exports, paths, and a `ReadProcessMemory`-based reader, so an unmapped page fails the read instead of crashing the game.
- **Gate:** the loaded-file read happens only if `Resolve(runtime, "TESDataHandler::Singleton", Purpose::Read)` succeeds. That needs a `located` (or better) entry for the exact running version. The shipped database is all `documented`, so a fresh install logs the refusal and reads nothing.
- **Sanity checks:** array sizes ≤ 8192; non-null pointers; printable, NUL-terminated names; `compileIndex` must equal the array position. Failures are logged as problems, never worked around.
- **Implicit masters:** `Fallout4.esm` and the DLC masters are prepended to `plugins.txt` before projecting, per the documented libloadorder model. Creation Club plugins listed in `Fallout4.ccc` (game folder) load right after them, in file order, when present in `Data` (libloadorder's early-loader model). Early loaders keep that position even if `plugins.txt` lists them elsewhere. Then masters (ESM flag or `.esm`/`.esl`) are moved ahead of non-masters, each group keeping its list order. Observed in-engine: this reproduces all 951 indices of a real load order (RL-0014).
- **`kMessage_GameDataReady`:** the readiness bool is carried in the pointer value itself (`Dispatch_Message(..., (void*)isReady, 1, ...)`, F4SE 0.6.23 `Hooks_GameData.cpp`), not behind it.

## 5. The translation boundary (Phase 3 research direction, not a design decision)

The documented model makes the engine-visible FormID the only identity. A future wider identity would be:

```
PersistentIdentity = (stable plugin identity: name/hash, local record ID: 24 bits)
RuntimeFormID      = engine 32-bit value (unchanged)
```

Atlas would own the mapping. Every place a FormID crosses between the engine and the outside world is a boundary that must translate:
- plugin load (FID-004);
- save write/read;
- the F4SE co-save (E1);
- Papyrus handles and natives (B9);
- F4SE/CommonLib plugin APIs (E2/E3);
- console/UI display.

`BOTTLENECKS.md` lists these, and Phase 1 must locate each of them before Phase 3 decides anything.

## 6. Relationship to the existing aSWMultiplexer

Kept as history under `legacy/aSWMultiplexer/` (`REPOSITORY_ASSESSMENT.md`). Atlas does not link it. Its hooks are quarantined by default (`ASW_ENABLE_LEGACY_HOOKS=0`) and must never be enabled in a release (H3/H4).
