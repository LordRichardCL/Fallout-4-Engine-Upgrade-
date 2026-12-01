# Fallout Engine Research Suite (FERS)

A Windows desktop tool for read-only static analysis of Fallout 4's engine, built on Ghidra.
FERS uses Ghidra as its analysis engine and builds a searchable, annotatable function database
from Ghidra's output. It does not try to replace Ghidra's decompiler.

**Current release: Phase 7 (hook-site research).**

FERS is the executable-analysis half of **Project Atlas** (Atlas.Research), the effort to understand and extend
Fallout 4's plugin indexing. The remaining phases are ordered by what Atlas needs first; see [docs/ATLAS.md](docs/ATLAS.md).

| Phase | Deliverable | Status |
|---|---|---|
| 1 | Windows application, executable importer, Ghidra integration | ✅ done (reworked in Phase 2) |
| 2 | Function database and decompiler viewer | ✅ done |
| 3 | Assembly explorer and call graph | ✅ done |
| 4 | Cross-references and subsystem discovery | ✅ done |
| 5 | **Atlas research support**: verify documented addresses against a profile; FormID/plugin-index pattern finder | ✅ done |
| 6 | **Findings export**: Atlas function records and address-database rows from your notes; byte signatures | ✅ done |
| 7 | **Hook-site research**: entry detours, call sites, pointers, registers, side effects; Atlas hook gate | ✅ **this release** |
| later | Old Gen / Next Gen comparison (secondary target) | planned |

## What it does

**Executable Analysis**
- Reads the PE header and version resource, computes SHA-256, and identifies the build:
  - *Verified*: the hash matches a build **you** registered in `known-builds.json`.
  - *Unverified*: identified from the version resource only (1.10.163 → Old Gen, ≥ 1.10.980 → Next Gen).
  - FERS ships with no hard-coded hashes, so it never claims a build it hasn't been told about.
- Warns when a `.bind` section (SteamStub DRM wrapper) is present, because encrypted code on disk makes static analysis meaningless.
- Copies the executable into the workspace, marks the copy read-only and checks its hash. **Ghidra only ever sees the copy.**
- Runs Ghidra headless with the FERS export script, then imports the result into a per-build SQLite database. Each build gets its own profile.
- Can be cancelled; re-importing an existing report keeps your notes.

**Function Explorer / Decompiler**
- Searches tens of thousands of functions by name, your research name, tags, VA, RVA, or any address inside a function.
- **Full-text search across all pseudocode** (identifiers and string literals), e.g. search `ba2` or `archive` to find candidate code paths.
- Filters: hide thunks, annotated only, decompile failures. Sort by entry, name, size, callers or calls.
- For each function:
  - **Pseudocode**: Ghidra's decompiler output with C++ highlighting and Ctrl+F.
  - **Assembly**: address, raw bytes, instruction.
  - **Calls**: *called by* and *calls*, with every call site. Indirect calls and indirect tail calls (`JMP RAX`) are recorded even though their target is unknown.
  - **Inspector**: VA, RVA, address range, section, calling convention, return type, parameters with storage, name and signature provenance, thunk target, stack frame, reference counts.
  - **Confidence**: a rule-based level with the reasons behind it (see below).
  - **Notes**: your research name, status (*Hypothesis* / *Confirmed* / *Rejected*), tags, comment and free-form notes.
- **Navigation**: double-click a `FUN_…` name, a function name or a `0x…` address in the pseudocode or assembly to jump to it. Double-click a row in the call lists. Back/forward with Alt+←/→. The *Go to* box takes a VA, an RVA (`+0x1234`) or a name.
- **Re-decompile in Ghidra**: re-runs the decompiler on a single function with a longer timeout (read-only against the Ghidra project) and updates the database and search index.

**Assembly Explorer**
- **Control-flow graph** of the selected function, built from Ghidra's basic blocks. Edges are coloured by kind
  (taken / fall-through / jump / switch), loops are dashed back edges, the entry block has a green border and returning blocks a red one.
  Zoom with Ctrl+wheel, drag to pan, export as PNG or Graphviz DOT. Double-click a block to jump to it in the listing.
- **Annotated listing**: block headers with predecessors and successors, call targets resolved to function names,
  indirect calls marked *unresolved*. Double-click a jump target to go to its block, or a call target to open that function.
- **Instruction search across every function** in the profile:
  - *Instruction text*, e.g. `CALL qword ptr [RAX + 0x` to find virtual calls through a vtable slot.
  - *Regular expression*.
  - *Byte pattern* with `??` wildcards, matched across consecutive instructions, e.g. `48 8B 05 ?? ?? ?? ??`.

**Call Graph**
- The caller/callee neighbourhood of any function, with configurable depth and node limit. Callers are drawn above the root and callees below.
- **Call-path finder**: shortest call paths from one function to another. This answers questions such as "how does
  this entry point reach the archive-registration code?"
- Nodes show indirect call counts and whether more callers or callees exist off-screen. Click to inspect, double-click to re-centre,
  then open the function in the Function Explorer or Assembly Explorer. Export as PNG or DOT.
- Only **resolved direct calls** become edges. Virtual dispatch and function pointers are counted per node but never drawn as
  guessed edges, so a missing path may run through an indirect call.

**Cross References**
- **References to any address**: calls and tail calls, data reads and writes, address-taken references, function pointers taken in code,
  pointers stored in data tables, and **RTTI vtable slots** (e.g. `BSResource::Archive2::vftable slot 3`).
- **String search**: find string literals the code references (e.g. `.ba2`, `Papyrus`, an INI setting name), then the functions that use each one.
- **Imported APIs**: every import the program calls (`HeapAlloc`, `D3D11CreateDevice`, `CreateFileW` …), with all call sites.
- The Function Explorer's new **References** tab shows the function's data references, its vtable slots and its subsystem evidence.

**Engine Systems**
- Groups functions into Memory, Archive (BA2), Plugin (ESP/ESM/ESL), Papyrus, Rendering, World, Actor and Save systems.
- **Evidence-based**, and every assignment lists its evidence:

  | Evidence | Weight | Example |
  |---|---|---|
  | Your annotation tag or research name | 5 | tag `ba2` |
  | RTTI class whose vtable contains the function | 3 | `BSScript::Internal::VirtualMachine` |
  | Imported API called | 2 each (max 4) | `KERNEL32.DLL::HeapAlloc` |
  | String literal referenced | 2 each (max 4) | `"Data\\Fallout4 - Textures1.ba2"` |
  | *Inferred*: no direct evidence, but most (≥2) classified callers/callees share it | 1 | one hop only, never chained |

  *Strong* = your tag, or several independent kinds of evidence. *Moderate* = one kind. *Inferred* is shown separately and can be hidden.
- The indicators are an editable **`subsystem-rules.json`** in the workspace (**Edit rules…** creates it from the commented defaults).
  The defaults are starting heuristics from publicly known engine naming. Refine them as you confirm functions, then re-run the classification.
- Classification runs automatically after every import. Re-run it after changing tags or rules.

**Atlas Research** (Project Atlas support)
- **Address verification:** load an Atlas address database (`atlas/data/addresses/<runtime>.tsv`, found automatically) and check every
  entry for the profile's exact runtime:
  - *Located*: a function entry or referenced data exists at that RVA, with an independent cue (callers, references, pointers);
  - *Weak*: it exists, but nothing references it;
  - *Mismatch*: the middle of a function, or code where data was claimed;
  - *Not found*;
  - *Skipped*: a rejected entry or another runtime. Addresses are never shared between versions.

  Documented entries that check out can be exported as suggested `located` rows for review. FERS never marks anything `verified`,
  because that requires runtime observation.
- **FormID / plugin-index patterns:** ranks functions by distinct patterns of plugin-index handling:
  - the light prefix `0xFE000000` and runtime prefix `0xFF000000`;
  - comparisons with `0xFE`/`0xFD`;
  - `SHR …,0x18`, `SHL …,0x18`, `AND …,0xFFFFFF`;
  - 12-bit light shifts and masks;
  - accesses to `TESFile +0x370/+0x372` and the `TESDataHandler` file collections.

  Every match lists its instruction; double-click to open the Assembly Explorer at it.
  These are leads for Atlas research questions R1–R5, not proof.
- **Findings export:** functions you mark *Confirmed* in Notes are exported as:
  - `atlas-findings.md` and `atlas-findings.json`: Atlas function records with every rule-10 field;
  - `addresses-located.tsv`: address rows with status `located`;
  - `signatures.tsv`: byte signatures.

  *Hypothesis* notes can be included as records, but never as address rows.
- **Byte signatures:** the shortest unique prefix of a function, in whole instructions. Call/jump displacements and address operands are
  wildcarded **exactly**: the address in the operand is re-encoded (rel32, abs64, abs32) and only the matching bytes become `??`.
  Atlas (`atlas-inspect signature`) checks a signature against the executable on disk, which is the hook manager's install-time check.
- **Hook sites** (also ⚓ in the Function Explorer header): static research for Atlas phase A3.
  - **Entry detours** (5-byte JMP rel32 to a nearby trampoline, and 14-byte absolute JMP). Each lists the instructions it would relocate,
    flagging RIP-relative operands, relative branches and control leaving the function. It is **unsafe** when anything jumps into the
    patched bytes (taken/jump/switch edges, branch targets, or branches from other functions) or when the function is shorter than the patch.
  - **Call sites:** `CALL rel32` → Write5Call (recommended), tail `JMP rel32`, short branches (unsafe).
  - **Pointer swaps:** vtable slots and data pointers, flagging read-only pages.
  - **Entry-block registers:** argument registers read before being written, callee-saved pushes, stack allocation, frame pointer.
  - **Side effects:** globals written, imports, synchronisation calls, indirect calls.
  - `hook-sites.md` is included in the findings export.
  - Atlas's **hook gate** (`atlas::core::EvaluateHook`, `atlas-inspect hookgate`) is the one decision a future hook installer needs.
    It allows a hook only for a `verified` address with a recorded signature that matches the bytes in the executable.

A **profile selector in the sidebar** drives all research views. Every view can hand the current function to the others.

### Accuracy rules FERS follows
- Addresses belong to one build. Search, navigation and notes are always scoped to a profile, which is identified by SHA-256. An address from 1.10.163 is never assumed to be valid in a Next Gen executable.
- Pseudocode is Ghidra's reconstruction, not Bethesda's source code.
- **Confidence** measures how much recovered metadata backs a record: name source, signature source, decompiler result. It does **not** measure whether the function's behaviour is understood. A stripped `FUN_…` with an inferred signature is *Low*. *Medium* needs naming evidence (e.g. an analyzer/RTTI-derived name). *High* needs symbol-backed name and signature. Fallout4.exe is stripped, so expect almost everything to be *Low* until you name it.
- Research status is only what you set. FERS never marks anything *Confirmed* by itself.
- Indirect calls (virtual dispatch, function pointers) are listed as call sites with **unresolved** targets. They are not guessed.
- A subsystem label means "this code touches strings/APIs/classes associated with X". It points you at code to read; it is not proof of behaviour.
  Shared helpers (string formatting, containers) will pick up evidence from many systems. Check the evidence list.
- Vtable membership requires Ghidra's RTTI analysis to have labelled the vtable (`ClassName::vftable`). Inherited methods appear in every derived class's vtable.
- Control-flow graphs are Ghidra's basic-block model. A computed jump whose table Ghidra could not recover appears as a block with no successors.

## Requirements

- Windows 10/11, .NET 8 SDK (or the .NET 8 Desktop Runtime for a published build)
- Ghidra (tested with **11.4.2** and **12.2**) and the JDK it requires (JDK 21 for 11.x, JDK 25 for 12.x). No Python setup is needed: the FERS Ghidra scripts are Java.
- A Fallout 4 executable you are entitled to analyse

## Build and run

```powershell
dotnet build .\FERS.sln -c Release
dotnet run --project .\src\FERS.App\FERS.App.csproj -c Release
```

Or open `FERS.sln` in Visual Studio 2022 and start `FERS.App`.

**Download:** the repository's **Releases** page has a `latest` pre-release that is rebuilt on every push to `main`:
- `FERS-win-x64.zip`: extract and run `FERS.exe`. It is framework-dependent and needs the .NET 8 Desktop Runtime.
- `AtlasDiagnostics-F4SE.zip`: the passive Atlas F4SE plugin.

Every push is built and tested on Windows by GitHub Actions, and the same files are attached to each run as artifacts.

To publish yourself:

```powershell
dotnet publish .\src\FERS.App\FERS.App.csproj -c Release -r win-x64 --self-contained false -o publish\FERS
```

The `GhidraScripts` folder is copied beside `FERS.exe` automatically. Keep it there.

## Use

1. Launch Ghidra's GUI once so it completes first-run setup.
2. **Executable Analysis** → browse to `Fallout4.exe` → check the identification evidence.
   - Once you have confirmed the build, click **Register hash as verified build…**.
3. Browse to `…\ghidra_<version>_PUBLIC\support\analyzeHeadless.bat` and choose a workspace folder on a drive with plenty of space.
4. Choose export options and click **Analyze executable**.
   - Full decompilation of Fallout4.exe takes a long time (expect hours). For a first pass, untick *Decompile every function*; you can re-decompile individual functions later.
   - *Per-function .c/.asm files* writes hundreds of thousands of files. Leave it off unless you need them.
5. When the import finishes, click **Open in Function Explorer**.

> **Validate first.** Before analysing Fallout4.exe, run FERS once on the bundled test target
> (`tests/TestTarget`, see the build line in the `.c` file). You should see `register_archive`
> at `0x140001050` being called from `main`, and a full-text search for `registering` should find it.

### Workspace layout

```
<workspace>\
  known-builds.json                 hashes you registered as verified
  subsystem-rules.json              your subsystem indicators (optional; built-in defaults otherwise)
  Targets\<profile>\Fallout4.exe    read-only, hash-verified working copy (what Ghidra analyses)
  GhidraProjects\<profile>.gpr      Ghidra project per build
  Reports\<profile>\                Ghidra export (functions.jsonl, vtables.jsonl, metadata.json, CSVs, logs)
  Profiles\<profile>\fers.db        FERS database (functions, calls, blocks, data refs, strings, vtables,
                                    subsystem classification, pseudocode, search index, your notes)
  Profiles\<profile>\profile.json   profile metadata
```

`<profile>` is `<exe name>_<first 12 hex chars of SHA-256>`, e.g. `Fallout4_1A2B3C4D5E6F`.

## Repository layout

```
FERS.sln
src/FERS.Core/          platform-independent core: PE reader, identification, workspace, Ghidra runner,
                        export importer, SQLite database, assembly model and instruction search,
                        call-graph builder and path finder, layered graph layout, DOT writer,
                        cross-reference queries, subsystem rules and classifier
src/FERS.App/           WPF application (Executable Analysis, Function Explorer, Assembly Explorer,
                        Call Graph, Cross References, Engine Systems)
GhidraScripts/          FERS_Export.java, FERS_DecompileOne.java (used by FERS); .py versions with identical output for manual use
atlas/                  Project Atlas C++ libraries (FormID model, address database, diagnostics,
                        plugin reader) and the atlas-inspect CLI; see atlas/README.md
docs/atlas/             Project Atlas design, research log, function/structure databases
legacy/aSWMultiplexer/  the earlier multiplexer plugin (hooks quarantined by default), kept for reference
tools/verification/     scripts that reproduce the Atlas assessment findings
tests/FERS.Core.Tests/  unit tests + an end-to-end test against real Ghidra
tests/TestTarget/       small C program used to validate the pipeline against known ground truth
docs/                   scope notes and export format
```

## Testing

```powershell
dotnet test .\tests\FERS.Core.Tests
```

The end-to-end test runs only when both variables are set (otherwise it is skipped):

```powershell
$env:FERS_GHIDRA_HEADLESS = "C:\Tools\ghidra_11.4.2_PUBLIC\support\analyzeHeadless.bat"
$env:FERS_TEST_TARGET     = "C:\path\to\fers_test_target.exe"
dotnet test .\tests\FERS.Core.Tests
```

It runs the whole pipeline: identify, read-only copy, Ghidra analysis, export, import, queries, basic blocks,
call paths, instruction search, cross-references, subsystem classification, single-function re-decompile. It also checks that the original file's hash and timestamp are unchanged.

## Troubleshooting

- **"metadata.json missing"**: the Ghidra export did not finish. Check `Reports\<profile>\ghidra.log` and `analysis.log`. If the log shows "Analysis saved to the Ghidra project", run again: with *Reuse saved Ghidra analysis* ticked, only the export is repeated.
- **Long export:** the export resumes from its last checkpoint (at most about 100 functions are redone), so it is safe to stop it and run again later.
- **Analysis too slow or out of memory:** tick *Lighter analysis*. It switches off *Decompiler Parameter ID* and *Create Address Tables*, and keeps functions, calls, cross-references, strings and vtables. For the most complete result, leave it unticked (full analysis). Ghidra cannot pause and resume its own analysis; to split it over days, use Windows Sleep or Hibernate, not shutdown.
- **Is it still running?** Every 5 minutes the log shows `Ghidra still running: … elapsed, last Ghidra output … ago; Java using … GB memory, … CPU cores busy`. Ghidra's analyzers can be silent for an hour or more; the CPU figure shows it is working. A warning appears if Java has been idle for 15 minutes.
- **"Ghidra ran out of memory" / `java.lang.OutOfMemoryError: Java heap space`**: raise *Java memory (GB)* in Export options. Fallout4.exe needs about 8 GB or more. Auto (0) uses 60% of RAM, between 4 and 32 GB. This setting needs Ghidra 12 or later; older launchers are fixed at 2 GB.
- **"Ghidra was not started with PyGhidra. Python is not available"**: you are running an old FERS with `.py` scripts on Ghidra 12. Update FERS; current versions use Java scripts.
- **Re-decompile returns no result**: close the project in the Ghidra GUI. A headless run cannot open a project that the GUI holds locked.
- **Java errors**: install the JDK version your Ghidra release requires.
- **Phase 1 reports**: Phase 1's CSV output can't be imported. Re-run the analysis to produce a current export.
- **No data references, strings or vtables**: the database came from an export before Phase 4. Re-run the analysis; your notes are kept.
- **No vtables at all**: Ghidra's RTTI analysis did not label any (check that the *Windows x86 PE RTTI Analyzer* ran, see `ghidra.log`).
- **"No basic blocks" in the Assembly Explorer**: the database came from a Phase 2 export. Re-run the analysis to get control-flow graphs.
  Everything else keeps working, and your notes are preserved.
- **Huge functions**: the graph view draws up to 500 basic blocks. For larger functions use the Listing tab, or export DOT and render it with Graphviz.
- **Everything is `FUN_…` / Low confidence**: expected for a stripped executable. Use Notes to name functions as you confirm them.

## Legal and safety

Use FERS only with software you are entitled to analyse, in compliance with applicable law and licence terms.
FERS is an offline static-analysis tool. It does not patch, inject into, or modify Fallout 4, and it does not bypass DRM.
