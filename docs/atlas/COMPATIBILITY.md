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
| Game versions (RL-0048) | 1.10.163 only (decided) | AtlasDiagnostics and every engine address are for 1.10.163 (Old Gen), and the decomp is of that build. The scene's current build is **1.11.240** (Anniversary, August 2026, F4SE 0.7.9). On it the DLL is not supported (other addresses, other F4SE plugin interface). `atlas-inspect loadorder`, `a4plan` and `plugin` read only plugin files and plugins.txt, so they work for any version | the offline A4 dry run on a 1.11.240 load order. No engine port is planned (decided 2026-12-30) |
| Runtime precombine/previs mods (RL-0048) | untested | Runtime Precombines (Precombines Baker), Batched Runtime Object Combiner (BROC), Precombine And Previs Guardian and Runtime Previs Breaker change precombine/previs handling at runtime. Supported versions unknown (their pages refuse automated reads). Two effects: (1) they may patch functions Atlas fingerprints (a code comparison DIFFER, or an identity mismatch); (2) if precombines are built in memory, the A4 precombine exclusion (decision 3) might be revisited for plugins they cover | code comparison with each installed; then the A4 dry run's candidates with and without them |
| Medium plugins: MediumMasters (Nexus 113060, 1.0.0 beta 13, 1.10.163 only; RL-0050) | untested | Plugins with header flag `0x400` load as `FDxxyyyy`, up to 256 of them, 65,535 records each. They are not in the engine's own plugin lists; the mod keeps them in `<save>.fos.mm` and F4SE's co-save, so a save made with it needs the mod. **Read-only Atlas features should work beside it:** the prediction counts medium plugins apart, and they show as "only predicted". **Checked against its patch list (RL-0051):** it does not patch `LookupByID` (the lookup trace) or any range of the code identity check. It does patch 17 of the compared functions; the log marks them, and a DIFFER there is expected. **A4 cannot run beside it:** both patch the index setter's callers, `0x131FA0` and the save's plugin list. The dry run warns | `atlas-inspect medium`; then a game start with the mod and one medium plugin on a copy |
| Original aSWMultiplexer | **do not combine** | hooks quarantined by default since RL-0005; an `ASW_ENABLE_LEGACY_HOOKS=1` build patches unverified addresses (H3/H4) | — |

## Unsupported / out of scope (current)

- Next Gen (1.10.984) and Anniversary (1.11.x) runtimes: a separate address database each; no claims until verified on that runtime. The offline tools are version-independent (row above).
- Any runtime modification: none exists yet.
