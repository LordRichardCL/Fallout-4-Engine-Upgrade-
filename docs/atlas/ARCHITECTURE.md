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
| Atlas.Research (files) | `atlas/research` | ✅ | FormID | plugin reader (validated against esplugin), load-order projection; a save reader is planned |
| Atlas.Research (binary) | FERS repo | ✅ (Phases 1–4) | Ghidra | function database, xrefs, CFG, subsystem evidence, export of findings |
| Atlas.PluginManager | — | ❌ | Core, FormID, Diagnostics | Phase 2: observe registration and indexing; Phase 4: experiment |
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

## 4. Diagnostics design (Phase 2 plan)

- **Channels:** Runtime, PluginRegistration, PluginIndexing, FormIdConstruction, FormIdTranslation, FormLookup, ReferenceResolution, Serialization, Papyrus. All are off by default.
- **Hot paths** (FormLookup) use `IsEnabled()` (one relaxed atomic load) and per-second rate limits; suppressed counts are reported.
- **First runtime observers** need no engine hooks:
  - F4SE messaging events (`kMessage_PostLoad`, `kMessage_GameDataReady`) to read `TESDataHandler` file arrays once they are located. This is read-only: it logs every file's name, `compileIndex` and `smallFileCompileIndex`, then compares them with `atlas-inspect loadorder` (predicted vs observed).
  - F4SE serialization callbacks, to observe co-save plugin tables.
- **Hooks** (lookup/translation tracing) come only after FN-0001 and the translation routine reach `verified`.
- **Output:** `My Games\Fallout4\F4SE\Atlas.log`, plus an optional in-memory sink for an in-game console command.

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
