# Project Atlas — Compatibility Matrix

**Rule:** no entry says "compatible" without a recorded test. Everything is **untested** until Phase A5/A6.
The "Known constraint" column lists what is already established from source review, so the tests know what to look for.

| Area | Status | Known constraint (source) | Planned test |
|---|---|---|---|
| ESM/ESP full plugins | untested | 8-bit runtime index; documented capacity 254 (FID-001) | load-order projection vs in-game diagnostics (A2) |
| ESL / light plugins | untested | `0xFE` + 12-bit index + 12-bit local ID; ESL flag `0x200` (corroborated) | projection + light plugin with more than 0xFFF records (expect a reader error) |
| ESL record range | untested | community guidance is new records at `0x800–0xFFF` for light plugins (unverified; `atlas-inspect plugin` reports both counts) | A2 with records below 0x800 |
| F4SE (0.6.23) | untested | co-save `ResolveFormId`/`ResolveHandle` assume 8-bit / `0xFE` light indices; plugins keyed by their 8-bit index byte, last entry wins; the `UInt8` count is legacy-only (E1, RL-0043) | F4SE serialization round-trip with more than 254 plugins |
| F4SE plugins (DLLs) | untested | `UInt8 GetLoadedModIndex` (E2); hard-coded plugin names/FormIDs (E5) | DLL string scan + diagnostics |
| CommonLibF4-based plugins | untested | `uint8_t compileIndex` (E3) | build a probe plugin against CommonLibF4 |
| Papyrus scripts | untested | 64-bit handles embed FormIDs (B9) | script calling `Game.GetFormFromFile` on high-index plugins |
| MCM | untested | unknown | menu registration with high-index plugins |
| Existing saves | untested | save plugin table and FormID width unknown (B8) | load the controlled save before and after; **never modify the original saves** |
| Mod managers (MO2, Vortex) | untested | `plugins.txt` format; limits unknown (E4) | write and read back a load order with more than 254 plugins |
| LOOT / libloadorder | untested | unknown | sort a more-than-254 list |
| FO4Edit (xEdit) | untested | unknown (E4) | open more than 254 plugins |
| Creation Kit | untested | unknown | load more than 254 masters (expected to fail) |
| Original aSWMultiplexer | **do not combine** | hooks quarantined by default since RL-0005; an `ASW_ENABLE_LEGACY_HOOKS=1` build patches unverified addresses (H3/H4) | — |

## Unsupported / out of scope (current)

- Next Gen runtimes: a separate address database; no claims until verified on that runtime.
- Any runtime modification: none exists yet.
