# Project Atlas: core libraries

Research foundation for Project Atlas, a long-term effort to understand and extend Fallout 4's plugin indexing
(primary target 1.10.163, Old Gen). Start with the design documents in [`../docs/atlas/`](../docs/atlas/).

**Nothing in this tree installs hooks.** The one in-game component is `AtlasDiagnostics.dll` (below). It only reads, apart from the opt-in lookup test. Everything
else is portable C++20 libraries with their own tests. The only third-party code is **zlib 1.3.1** (zlib licence, © Jean-loup
Gailly and Mark Adler), which Atlas.Research uses to read compressed plugin records. The build fetches the official release
archive, checks its pinned SHA-256 and links it statically:

| Library | Purpose |
|---|---|
| `formid/` (Atlas.FormID) | the documented FormID model (full / light / runtime) and file→runtime translation |
| `core/` (Atlas.Core) | runtime version detection; version-specific **address database** that refuses unverified hook targets |
| `diagnostics/` (Atlas.Diagnostics) | `[ATLAS] …` structured events, per-channel INI switches, rate limiting |
| `research/` (Atlas.Research) | correct plugin-file reader (validated against LOOT's esplugin) and load-order index projection |
| `pluginmanager/` (Atlas.PluginManager) | read-only observer of the engine's loaded-file arrays; predicted-vs-observed comparison |
| `f4se/` | `AtlasDiagnostics.dll`, the passive F4SE 0.6.23 plugin (milestone A2); `tools/f4se-host` smoke-tests it |
| `tools/atlas-inspect` | research CLI |
| `data/addresses/` | address databases, one file per exact runtime version |

## Build and test

```bash
cmake -S atlas -B atlas/build
cmake --build atlas/build --config Release
ctest --test-dir atlas/build -C Release --output-on-failure
```

Visual Studio 2022: *File → Open → CMake…* and pick `atlas/CMakeLists.txt`.

The first configure downloads zlib 1.3.1 (and checks its SHA-256). To build offline, point CMake at an unpacked copy of the
same release instead: `-DFETCHCONTENT_SOURCE_DIR_ATLAS_ZLIB_SRC=<path>/zlib-1.3.1 -DFETCHCONTENT_FULLY_DISCONNECTED=ON`.

## atlas-inspect

```text
atlas-inspect version   "C:\Games\Fallout 4\Fallout4.exe"
atlas-inspect plugin    "C:\Games\Fallout 4\Data\SomeMod.esp"
atlas-inspect loadorder "C:\Games\Fallout 4\Data" "%LOCALAPPDATA%\Fallout4\plugins.txt"
atlas-inspect formid    FE012800
atlas-inspect addresses atlas\data\addresses\1.10.163.0.tsv 1.10.163 TESForm::LookupByID hook
atlas-inspect signature "C:\Games\Fallout 4\Fallout4.exe" atlas\data\signatures\1.10.163.0.tsv SomeFunction
atlas-inspect hookgate  "C:\Games\Fallout 4\Fallout4.exe" atlas\data\addresses\1.10.163.0.tsv atlas\data\signatures\1.10.163.0.tsv SomeFunction
```

`loadorder` reads plugin headers only, never writes anything, and reports the projected runtime index of every active
plugin, the full/light totals against the documented 254 / 4,096 capacity, missing or mis-ordered masters, and
non-masters ahead of masters. It is a prediction from the documented model; Phase A2 diagnostics will compare it with
what the engine actually assigns.

## AtlasDiagnostics (F4SE plugin, passive)

Download `AtlasDiagnostics-F4SE.zip` from the repository's **Releases → latest** and extract it into a *disposable copy* of
the game folder, then start through `f4se_loader.exe`. The log is written to `Documents\My Games\Fallout4\F4SE\AtlasDiagnostics.log`.

It logs the runtime and the F4SE lifecycle messages. Engine memory is read only when the address database marks
`TESDataHandler::Singleton` as `located` for your exact executable. Until then it logs
`Engine read refused by the address database`, which is the expected result today. Settings: `AtlasDiagnostics.ini`.
See `docs/atlas/TESTING.md` §4.1.

**Address probe (read-only, on by default).** At startup and again when game data is ready, the plugin checks each
`documented` address of your exact version against the decrypted in-memory game: is there really a function entry
there (exception directory), and does the global point to a plausible object? Each entry gets a `consistent`,
`INCONSISTENT` or `inconclusive` verdict, which is logged for review. Nothing is called, hooked, written or promoted.
Set `bProbeAddresses=0` to turn it off. See `docs/atlas/TESTING.md` §4.2.

**Lookup behaviour test (opt-in, `bVerifyLookup=1`, disposable install only).** At `GameDataReady` it calls
`TESForm::LookupByID` with `0x7`, `0x14` and one form ID that cannot exist, then reads back what each call returns.
It runs only if the address is `located`, the exe's SHA-256 is approved and the byte signature matches, and each call is
made inside an exception guard. See `docs/atlas/TESTING.md` §4.3.

**Lookup trace (opt-in, `bTraceLookup=1`, milestone A3).** The only place Atlas patches game code. When plugins finish
loading, it replaces the first instruction of `TESForm::LookupByID` with a jump to a detour that calls the original and
counts the lookup: index space (full, light `FE`, runtime `FF`), null results, thread, and the caller's return address.
Arguments and results pass through unchanged. Since 0.10.4 it also times the original call and its own recording per
thread (`Lookup trace cost`, `Lookup trace save-load cost`). Summaries go to the log at the main menu, after a save loads, and on save.
It installs only if the address is `verified`, the exe is approved, the bytes match the signature (so it refuses if
another mod hooked the function first) and the reviewed hook site in `data/hooksites` matches; the entry is swapped in
one atomic 8-byte write. Restart with `bTraceLookup=0` to remove it. See `docs/atlas/PROPOSAL_A3_LOOKUP_TRACING.md` and
`docs/atlas/TESTING.md` §4.4.
