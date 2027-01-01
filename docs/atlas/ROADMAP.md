# Project Atlas — Roadmap and Research Plan

Each stage has an exit gate. Nothing proceeds on hope: a stage that cannot meet its gate is documented as a failure with the exact failure point.

## Stages

| Stage | Deliverable | Exit gate | State |
|---|---|---|---|
| **A0 Foundation** | Assessment, architecture, databases, test strategy; `atlas/` core libraries; CI | docs reviewed; all component tests green on MSVC, GCC and Clang | ✅ this change (pending your review) |
| **A1 Executable research** | Phase 1 answers (§R below), driven by FERS on 1.10.163 | each §R question answered with evidence, or marked "unknown" with what was tried; FN-0001 reaches `located` | **in progress**: the file analysis of the Steam exe is unusable (SteamStub, RL-0011); the in-game probe and lookup test replace it. FN-0001 is **verified** (RL-0016); FN-0002 is located |
| **A2 Passive diagnostics** | F4SE plugin `AtlasDiagnostics.dll`: runtime detection, read-only dump of the file arrays and indices, comparison with `atlas-inspect loadorder` | runs on a disposable install without changing gameplay or saves; predicted vs observed indices match, or the differences are explained | **criterion met** (RL-0015): the loaded-file observation and the load-order prediction agree on all 951 plugins of a real 218 + 733 load order on 1.10.163 Steam |
| **A3 Traced diagnostics** | lookup/translation tracing via hooks on `verified` addresses only | each hook verified (§TESTING 3); no crashes across the test protocol; switchable per channel | **done (RL-0019)**: stable in every hook-on run; measured cost 0.03 % of a save load: read-only tracing hook on `TESForm::LookupByID` (`PROPOSAL_A3_LOOKUP_TRACING.md`, approved; 0.10.0; TESTING §4.4) |
| **A4 Identity model** | Phase 3 design document: translation layer vs widening, with every boundary from `BOTTLENECKS.md` addressed | design reviewed with evidence for every boundary | **design chosen (T1 index sharing), stage 0 done:** read-only dry run in game (0.10.14+) and offline (`atlas-inspect a4plan`, 0.10.24). Gates: G1 not a blocker (RL-0043), G2 passed in the source, G3 audited (RL-0046; mostly solved by decision 5, L5 and L10 open), G4 estimated, G5 and the C1–C3 hook sites proposed (C3's bytes known, C1's and C2's come with the next log; RL-0047, RL-0049). A4's registry and ID translation exist as tested code without hooks (`atlas/identity`, 0.10.25). Decision 5 (records keep their local IDs) accepted 2026-12-31, which leaves two C4 hooks (L5, L10) instead of ten. **RL-0050 (2027-01-01):** C5 added (page cache), more records must keep their ID, and medium plugins (the MediumMasters mod) are an alternative to A4. **On hold (decision 6, 2027-01-01):** Atlas works alongside the mod. Next: the medium and clash counts from the user's load order. They decide whether A4 is still needed |
| **A5 Proof of concept** | 255+ full plugins (target 257, i.e. 3 beyond the documented 254) on a disposable install | Atlas spec §8 success criteria, incrementally | on hold with A4. With the MediumMasters mod, more than 254 plugins that are not light may already be reachable: to be tested on a copy |
| **A6 Compatibility** | `COMPATIBILITY.md` matrix filled by testing | no claim without a test | ongoing from A5 |

## Keeping pace (RL-0048)

- **The decomp moves daily.** `atlas/tools/w-source-census/decomp_sync.py` checks every address Atlas cites against a newer f4_decomp commit: names, name sources, and function starts. Run it whenever the decomp has moved, before relying on a name.
- **A log can be checked against the decomp:** `atlas/tools/w-source-census/log_vs_decomp.py` compares the code bytes in an AtlasDiagnostics log with the decomp's sizes and call targets (RL-0049 F). Run it on every new log with `bCompareCode=1`.
- **The game moved on:** the scene's current build is 1.11.240 (F4SE 0.7.9). **Decided (2026-12-30): Atlas targets 1.10.163 only.** That is the build it is made for, and where the evidence is. No 1.11.240 port is planned. The offline tools work for any version.
- **Runtime precombine tools exist** (RL-0048). They are tracked in `COMPATIBILITY.md`, as they bear on decision 3.

## FERS re-plan (executable-analysis side of Atlas.Research)

FERS Phases 1–4 are done: function database, decompiler, CFG/call graph, xrefs, subsystem evidence.
The original FERS phases 5–7 are re-ordered so that FERS answers Atlas questions first:

| FERS phase | Was | Now (Atlas-aligned) |
|---|---|---|
| 5 ✅ | Old Gen / Next Gen comparison | **Atlas research support (done):** import `atlas/data/addresses/*.tsv` and check each entry against a profile (function at that RVA? signature shape? callers?), producing `located` evidence. A **FormID-pattern finder** flags instructions and functions that manipulate plugin-index bits (`SHR …,0x18`, `AND …,0xFFFFFF`, `0xFE`/`0xFF` comparisons, `0xFE000000`, `SHR …,0xC` + `AND …,0xFFF`), plus accesses to `+0x370`/`+0x372`/`+0xFC0`/`+0xFD8`. A new "Plugin indexing" subsystem. |
| 6 ✅ | Hook research and signatures | **Findings export (done):** Atlas function records (all rule-10 fields) and address TSV rows from FERS annotations; byte signatures for verified functions (used by the hook manager's install-time check) |
| 7 ✅ | Export | Hook-site research (prologues, relocatable bytes, side effects) for A3 |
| later | — | Old Gen / Next Gen comparison (secondary target; never weakens Old Gen) |

## §R — Reverse-engineering research plan (Atlas Phase 1)

Method for every question:
1. Start from evidence that exists in the binary: strings, imports, RTTI, constants, documented addresses.
2. Locate candidates in FERS.
3. Read the decompilation and CFG.
4. Record the finding in `RESEARCH_LOG.md`, with its status, in `FUNCTION_DATABASE.md`/`STRUCTURE_DATABASE.md`.
5. Only then plan a runtime observation (A2/A3) to verify it.

| # | Question | Starting evidence | FERS method |
|---|---|---|---|
| R1 | Where are plugins registered and indices assigned? | strings `Plugins.txt`, `.esp`, `.esm`, `.esl`, `TES4`; F4SE `TESDataHandler` RVA; writes to `TESFile +0x370/+0x372` | string xrefs → call paths; instruction search `MOV byte ptr [… + 0x370]` |
| R2 | What happens at full index 0xFD → 0xFE? | R1 functions | CFG of the index increment; comparisons against `0xFD/0xFE/0xFF` |
| R3 | Where are file FormIDs translated at load? | FID-004; `formMapping +0xFF0` | xrefs to `+0xFF0`; FormID-pattern finder |
| R4 | How does lookup work, and where are the registry and caches? | FN-0001; CL map/lock IDs | locate FN-0001; callers; decompile; hash/bucket code |
| R5 | How are runtime (`0xFF`) IDs allocated? | constant `0xFF000000` | FormID-pattern finder; xrefs |
| R6 | How do saves store the plugin list and FormIDs? | strings in save code (`PLGN`? to be found), `Saves\`, `.fos` | subsystem "Save" (FERS Phase 4) + xrefs; offline save reader |
| R7 | How do Papyrus handles and natives carry FormIDs? | RTTI `BSScript::…`, `IObjectHandlePolicy` vtable | Engine Systems (Papyrus) + vtable slots |
| R8 | Which F4SE / CommonLib APIs bake in 8-bit indices? | E1–E3 | source review (done for F4SE 0.6.23; extend to popular plugins) |

## Tools and dependencies (Phase 0, task 8)

| Tool | Use | Status here |
|---|---|---|
| Fallout 4 1.10.163 (Steam), a **separate disposable install** | target executable; experiments | user-provided |
| Ghidra 11.4.x + JDK 21 | analysis engine for FERS | used in CI and tests |
| FERS | executable research | this repository (`src/`) |
| x64dbg / Cheat Engine | A2/A3 runtime verification on the disposable install | user-installed |
| IDA Pro (optional) | cross-check FERS/Ghidra results | optional |
| F4SE 0.6.23 source | API, co-save, documented addresses | read-only reference (git tag `v0.6.23`) |
| CommonLibF4 | structure layouts; future runtime code; Address Library IDs | reference |
| Address Library for F4SE (1.10.163 database) | map CommonLib IDs to RVAs (documented evidence) | **needed; not in the repo** |
| xEdit (FO4Edit), LOOT/libloadorder, MO2/Vortex | compatibility testing, load-order ground truth | user-installed |
| Visual Studio 2022 (MSVC v143), CMake ≥ 3.20 | Atlas build on Windows | CI |
| `esplugin` (Rust crate) | independent plugin-format oracle in verification | `tools/verification` |
