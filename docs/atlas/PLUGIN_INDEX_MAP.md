# Map: where Fallout 4 1.10.163 handles plugin indices

**What this is:** every engine function found so far that assigns, stores, converts, compares or looks up a plugin's index, or a form ID's plugin. For each one it gives what A4 (T1, `PROPOSAL_A4_INDEX_SHARING.md`) does about it. Use it as the checklist for any new design (A4 changes, W, a runtime baker).

**Sources:**
- FERS on the GOG exe (RL-0025 to RL-0041);
- the byte-matched f4_decomp source (RL-0044 to RL-0049), searched in full by pattern (`atlas/tools/w-source-census/`), with callers from its reference tables (`callers.py`). `decomp_sync.py` re-checks every address here against newer decomp commits (RL-0048: all still hold at `cd27b1b`).

**Limits:**
- calls through pointers and vtables are not in the caller lists;
- a source search can miss an inlined copy written in another shape;
- names are the decomp's (STRONG), behaviour in game is UNVERIFIED unless the RL entry says otherwise.

Status of each address: *located* = in `atlas/data/addresses/1.10.163.0.tsv` (matched in the running Steam game); *decomp* = from the source only, compared in game from 0.10.22 (`bCompareCode=1`).

## 1. Building the load order and assigning indices

| Function | RVA | What it does | A4 |
|---|---|---|---|
| `TESDataHandler::SortAndLoadPluginsFromPluginsFile` | `0x117D80` | reads `plugins.txt` into the file list | none (by name) |
| `BuildFileList`, `FindAndInsertFiles`, `SortFileListByParentage`, `AddDownloadedContentToFileList`, `ResolveLoadedFileMasters` | `0x115990`, `0x116020`, `0x116460`, `0x1189D0`, `0x1166B0` | build and order the file list (`+0xFB0`) and resolve masters | none (by name) |
| `TESDataHandler::CompileFiles` | `0x116C20` *(located)* | adds files to the `files`/`smallFiles` arrays, sets each index, registers archives, loads records. Runs again after a game reset | **C1**: its call to the setter is redirected, on every pass |
| `TESFile::SetCompileIndex` | `0x1304E0` *(located)* | writes `+0x370`, the top byte of `+0x330`, and the `+0x50` object's `+0x1A8` | unchanged; C1's fallback site |
| read the index | `0x1304D0` *(decomp)* | 8 callers (RL-0049 E) | `S` behaves like any plugin's index, except in L10 |
| `TESDataHandler::ClearData` (from `PerformGameReset`) | `0x1170B0` *(decomp)* | sets every index to `FF` (`0x130530`) and empties both arrays | C1 runs again on the next `CompileFiles` |
| `TESFile::AddToDataHandler` → `0x1158C0` | `0x130570`, `0x1158C0` *(decomp)* | adds one file and sets its index | not touched by C1 |
| `TESDataHandler::HotLoadPlugin` | `0x11B8C0` *(decomp)* | console hot load | not touched by C1 |

## 2. Uses of the index right after it is set

| Function | RVA | What it does with the index | A4 |
|---|---|---|---|
| `RegisterAdditionalArchivesForFile` | `0x11D410` *(decomp)* | registers the plugin's BA2s; **returns at once for index 0** | C1 gives `S`, so the archives register |
| `CDX::Register` (via `RegisterResourceIndexList`) | `0x36DF80` *(decomp)* | puts the index in the top byte of the plugin's CDX keys, except keys for Fallout4.esm cells | plugins with precombines are excluded (decision 3) |
| `0x1B55BD0` | *(decomp)* | attaches the plugin file (`TESFile+0x50`) to the one page cache for all plugin files, **keyed by the index byte**. Called by `0x1304E0` (not for `FE`) and for per-thread copies `0x132B60`. **Corrected (RL-0050):** earlier this row said C1's setter was enough | **C5:** not for a sharing plugin |

## 3. Loading records

| Function | RVA | What it does | A4 |
|---|---|---|---|
| per-plugin load loop | `0x120C80` *(decomp)* | walks the load-order list; **skips index `FF`**; active file last | G2 passed in the source |
| index-is-not-`FF` test | `0x130540` *(decomp)* | also used by `0x1204B0`, `LoadQuestChildDataFromCompiledFiles` `0x5E9120`, `0x11E4D0`, `0x153500`, `0x13C10A0`, `0x13C1B10` | `S` is never `FF` |
| `TESDataHandler::ConstructObjectList` | `0x118750` *(decomp)* | loads one plugin's records | none |
| `TESDataHandler::ConstructObject` | `0x118C50` *(located)* | record → form; inlines the ID conversion twice | C2 (the inlined copies call `0x131FA0`) |

## 4. File-local → runtime ID

| Function | RVA | Callers | A4 |
|---|---|---|---|
| local → runtime ID | `0x131FA0` *(located)* | 10 direct | **C2 hook** |
| `TESFile::GetThreadSafeFile` → `GetThreadSafeFileForThread` | `0x1322B0` → `0x132B60` *(decomp)* | 17 (cell and reference streaming, quests, descriptions): off the main thread they read through a **copy** of the file, linked to the original at `+0x08` | C2 must follow the link before its lookup (RL-0049 A) |
| `TESForm::AddCompileIndex` | `0x1549F0` *(located)* | 323 field loaders; skips `0x001`–`0x7FF` | through C2 |
| `TESFile::ReadFormHeader` | `0x132740` *(located)* | every record header | through C2 |
| `TESFile::GetIndexFile` | `0x12F980` *(located)* | master by number | none |
| form ID list resolve | `0x1558D0` *(located)* | inlined conversion | through C2 |
| `BGSFormStreamer::ReadHeader` / `ReadForm` | `0x30BC80` *(decomp)* / `0x30C030` *(located)* | the streamer's own name table, then `0x131FA0` | through C2 |

## 5. Runtime IDs and lookups

| Function | RVA | What it does | A4 |
|---|---|---|---|
| `GetNextID` | `0x115740` *(decomp)* | runtime `FF` IDs from `0xFF000800`, wrap at `0x3FFFFF` | none |
| `TESForm::GetFormByNumericID` / `LookupByID` | `0x152C90` *(verified)* | form map `0x1458D36C8`, keyed by CRC32 of the 32-bit ID | none: packed IDs are unique |
| Papyrus handles | `0x12E2370`, `0x12E28C0` *(decomp)* | 32-bit form ID in the handle | none |
| previs runtime meshes | `0x2809160`, `0x3B46B0`, … *(decomp)* | `FD`-prefixed runtime IDs | `FD` kept free (RL-0045) |

## 6. Form ID → plugin, and comparisons (RL-0046)

| Function | RVA | A4 |
|---|---|---|
| `TESDataHandler::GetCompiledFileForFormID` (workshop origin) | `0x11AE30` *(decomp)* | reports the slot: cosmetic |
| `BGSConstructFormsInAllFilesMap::GetFileForFormID` | `0x179780` *(decomp)* | UNKNOWN for forms not yet loaded |
| voice folder | `0x6135D0` *(decomp)* | needs the L5 hook; until then plugins with INFO are excluded |
| precombined mesh folder | `0x36A220` *(decomp)* | defining plugin; new cells excluded |
| save table convert | `0xCDE410` *(located)* | through C3 and C2 |
| "get file by form ID" of the file collection | `0x128BB0` *(decomp)* | no direct callers; would report the slot |
| `TESObjectREFR::InitItemImpl` index comparison | `0x3ED0F0` *(decomp)* | needs the L10 hook; until then such plugins are excluded |

## 7. Names built from the file-local ID (RL-0046 C, RL-0047 E)

L1–L9 in the proposal (§2.7):
- FaceGen and face textures: `0x5B8F90`, `0x5B57F0`, `0x6938A0`;
- voice: `0x6124F0`;
- SCOL: `0x2FCE40`, `0x2FE850`;
- interior cell blocks: `0x3AE720`, `0x3AE7B0`.

Two more sites:
- L11, `.uvd` previs files: `TESObjectCELL::GetVisibilityFilename` `0x3BE490`;
- `PreCombined\<plugin>\<local>_…` meshes: `0x36A220`.

Both of these matter only for new cells. With the first design (packing from `0x800`) all of these broke.

**Records that keep their local IDs (decision 5, proposal §2.9):** L1–L4, L6–L9 and L11 are right without a hook. L5 (the voice folder) and the precombined mesh path still go by the index byte.

## 8. Saves

| Function | RVA | What it does | A4 |
|---|---|---|---|
| `SaveGame` / `LoadGame` | `0xCDE4F0` / `0xCDE9F0` *(located)* | the save | — |
| `SavePluginList` | `0xCDF570` *(located)* | **8-bit** count of full plugins, then names | **C3**: count `keep + 1`, 7 bytes at `0xCDF598` (RL-0049 B) |
| `LoadPluginList` | `0xCDF6D0` *(located)* | name → file; missing → null and a warning | none |
| form ID table, RefIDs | `0xCDB160`, `0xCFF4E0`, `0xCFF490` *(decomp)* | 32-bit IDs, 3-byte RefIDs | none: packed IDs are saved under the slot |
| F4SE co-save `PLGN` | F4SE 0.6.23 | 16-bit count, keyed by index byte | G1: not a blocker (RL-0043) |

## 9. Still unknown
- whether previs works in game for references of a plugin at `S`. The readers (`0x2809EE0`, `0x280A160`, `0x280A3C0`) find a reference by its 24-bit local ID under any index, so it needs kept local IDs (RL-0049 D);
- ~~`0x128BB0`, `0xB835D0`~~: resolved in RL-0049 E;
- calls through pointers or vtables, which no source search finds. FERS xrefs on the GOG exe are the cross-check.
