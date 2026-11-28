# Project Atlas: core libraries

Research foundation for Project Atlas, a long-term effort to understand and extend Fallout 4's plugin indexing
(primary target 1.10.163, Old Gen). Start with the design documents in [`../docs/atlas/`](../docs/atlas/).

**Nothing in this tree runs inside the game or installs hooks.** These are dependency-free, portable C++20 libraries
with their own tests:

| Library | Purpose |
|---|---|
| `formid/` (Atlas.FormID) | the documented FormID model (full / light / runtime) and file→runtime translation |
| `core/` (Atlas.Core) | runtime version detection; version-specific **address database** that refuses unverified hook targets |
| `diagnostics/` (Atlas.Diagnostics) | `[ATLAS] …` structured events, per-channel INI switches, rate limiting |
| `research/` (Atlas.Research) | correct plugin-file reader (validated against LOOT's esplugin) and load-order index projection |
| `tools/atlas-inspect` | research CLI |
| `data/addresses/` | address databases, one file per exact runtime version |

## Build and test

```bash
cmake -S atlas -B atlas/build
cmake --build atlas/build --config Release
ctest --test-dir atlas/build -C Release --output-on-failure
```

Visual Studio 2022: *File → Open → CMake…* and pick `atlas/CMakeLists.txt`.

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
