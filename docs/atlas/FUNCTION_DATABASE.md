# Project Atlas — Function Database

Human-readable companion to the machine-readable `atlas/data/addresses/<runtime>.tsv`, which runtime code reads through `atlas::core::AddressDatabase`.
Every function record carries the fields required by engineering rule 10.
**Only `verified` entries may ever be hooked**, and the code enforces this.

**Status:** `rejected` < `documented` < `located` < `verified`. **Confidence:** low / medium / high, for the identification itself.
A `documented` address with *medium* confidence means a trusted secondary source states it, but Atlas has not yet checked it.

---

## FN-0001 · TESForm lookup by FormID

| Field | Value |
|---|---|
| Identifier | `TESForm::LookupByID` (F4SE name `LookupFormByID`) |
| Runtime | 1.10.163.0 |
| RVA | `0x00152C90` |
| Signature | `TESForm* (*)(UInt32 formID)`: declared by F4SE; **observed** (RL-0015/RL-0016): one 32-bit argument, returns the form object or null |
| Calling convention | Microsoft x64 (assumed for a free function) |
| Parameters | `formID` in `ECX` (assumed from the convention) |
| Return | `TESForm*` or null: observed. `0x7` → an `NPC_` (0x2D) object, `0x14` → an `ACHR` (0x41) object, each with `formID` at +0x14 equal to the argument; an unused full index → null |
| Referenced structures | global form map (`STRUCTURE_DATABASE.md` §2) — hypothesis |
| Known callers / callees | **observed by the A3 lookup trace (RL-0017):** 902 distinct return addresses in one session, all of the top 25 in `Fallout4.exe`. Busiest return RVAs: `0x00152C6D` (likely a wrapper right before this function), `0x012E2925`, `0x001188FA` and `0x00118D2D` (load phase). Their identities are unknown. Called on several threads concurrently |
| Verification method | **Located** (RL-0012) by the in-game AtlasDiagnostics address probe. The FERS file analysis is unusable for the SteamStub exe (RL-0011). In the running game (image TimeDateStamp `0x5DDC40FA` = 2019-11-25), the exception directory lists an unchained function `0x00152C90`–`0x00152D39` in `.text`. Entry bytes `48 89 5C 24 08 48 89 74 24 18 57 48 83 EC 20 8B F9 48 8D 0D <rel32> E8 <rel32> 48 8B 1D …`: save registers; `mov edi, ecx` (one 32-bit argument); `lea rcx, [rip+…]` (RVA `0x058D4130`, a candidate lock object); a call (RVA `0x01B10930`, a candidate lock acquire); a load of a global pointer. These fit "read lock + all-forms map lookup"; the lock remains a hypothesis. **Verified** (RL-0016) by the opt-in lookup behaviour test (TESTING §4.3): 3/3 in two separate game sessions, called from `GameDataReady` on the main thread under an SEH guard. Not covered: other threads, gameplay, `FE`/`FF` IDs |
| Status / confidence | **verified** / high (exe SHA-256 `55F57947…9C36` only) |
| Source | F4SE v0.6.23 `f4se/GameForms.cpp:4` |

## FN-0002 · TESDataHandler singleton (global, not a function)

| Field | Value |
|---|---|
| Identifier | `TESDataHandler::Singleton` |
| Runtime | 1.10.163.0 |
| RVA | `0x058CF080` (pointer to `TESDataHandler*`) |
| Status / confidence | **located** / high |
| Source | F4SE v0.6.23 `f4se/GameData.cpp:4` (F4SE signature reference `856197F1…3588+305`) |
| Verification method | **Located** (RL-0013) by the in-game probe on exe SHA-256 `55F57947DB9E…`. The pointer is null at PostPostLoad and set at GameDataReady to the statically stored object at RVA `0x058D0B00` (`.data`). That object's plugin arrays read 218 full and 733 light plugins, all consistent, with `Fallout4.esm` first |

## FN-0003 to FN-0030 · Plugin-loading and save functions (located, RL-0042)

Found with FERS in the GOG `Fallout4.exe` 1.10.163.0 (SHA-256 `5B2A5800…9623`; RL-0025 to RL-0041). **Located** for the Steam exe `55F57947…9C36` by RL-0042. With `bCompareCode=1`, AtlasDiagnostics hashed the running Steam code at each RVA, and the hash equals the same byte range of the GOG file.
- Ids starting `Research.` are Atlas research names, not engine names. `BGSSaveLoadGame::SaveGame` is named by the engine's own error message.
- None of these is used by Atlas code. None can be hooked at this status.

| FN | RVA | Id | What it does | Research |
|---|---|---|---|---|
| 0003 | `0x00119D70` | `Research.PluginLoad.RecordCheck` | per-record check in the plugin record loop | RL-0028/0029 |
| 0004 | `0x00131FA0` | `Research.FormID.LocalToRuntime` | file-local → load-order ID; every conversion ends here | RL-0025/0032 |
| 0005 | `0x001549F0` | `Research.FormID.ConvertReference` | converts a form ID read from plugin data (647 call sites) | RL-0033/0034 |
| 0006 | `0x0012F980` | `Research.TESFile.MasterByNumber` | master by number; out of range → null | RL-0034 |
| 0007 | `0x001541F0` | `Research.FormID.IsHardcoded` | IDs `0x001`–`0x7FF` | RL-0032 |
| 0008 | `0x00132740` | `Research.TESFile.ReadRecordHeader` | reads a record header and converts its ID | RL-0031 |
| 0009 | `0x00132830` | `Research.TESFile.ReadSubrecordHeader` | subrecord header | RL-0031 |
| 0010 | `0x00131110` | `Research.TESFile.NextRecord` | next record or group | RL-0031 |
| 0011 | `0x00130F70` | `Research.TESFile.NextRecordSkipIgnored` | skips records flagged `0x1000` | RL-0030 |
| 0012 | `0x00118C50` | `Research.PluginLoad.RecordToForm` | record → form; TES4 `ONAM`/`TNAM` | RL-0029/0033 |
| 0013 | `0x001558D0` | `Research.FormID.ResolveList` | converts and resolves a form ID list | RL-0033 |
| 0014 | `0x00116C20` | `Research.PluginLoad.AssignIndices` | index = position & 0xFF, no count check | RL-0026/0027 |
| 0015 | `0x001304E0` | `Research.TESFile.SetIndex` | writes the full index | RL-0025/0026 |
| 0016 | `0x0030C030` | `Research.SaveData.ReadFormThroughTable` | reads an ID through a stream's file table | RL-0035 |
| 0017 | `0x00CDE410` | `Research.SaveData.ConvertThroughTable` | save position → current file → `0x131FA0` | RL-0035/0036 |
| 0018 | `0x00CDE4F0` | `BGSSaveLoadGame::SaveGame` | writes the save | RL-0040 |
| 0019 | `0x00CDE9F0` | `Research.BGSSaveLoadGame.LoadGame` | loads the save | RL-0038 |
| 0020 | `0x00CDF570` | `Research.BGSSaveLoadGame.WritePluginList` | full (8-bit count) and light (16-bit) names, in order | RL-0041 |
| 0021 | `0x00CDF6D0` | `Research.BGSSaveLoadGame.ReadPluginList` | saved position → loaded file by name | RL-0039 |
| 0022 | `0x00CDB3E0` | `Research.SaveFormIDArray.Write` | runtime IDs, unconverted | RL-0041 |
| 0023 | `0x00CDB4D0` | `Research.SaveFormIDArray.Read` | converts plugin IDs; `FF` unchanged | RL-0036 |
| 0024 | `0x00CDBC60` | `Research.BGSSaveLoadGame.Create` | creates the singleton (`0x5A73360`) | RL-0037/0038 |
| 0025 | `0x00CDBCD0` | `Research.BGSSaveLoadGame.Destroy` | destroys it | RL-0037/0038 |
| 0026 | `0x00CDB990` | `Research.BGSSaveLoadGame.Construct` | constructor (object layout) | RL-0039 |
| 0027 | `0x005BD020` | `Research.SaveData.DeserializeObject` | loads one class of object from a stream | RL-0036 |
| 0028 | `0x00113520` | `Research.Cell.ListByEditorID` | COC cell list | RL-0035 |
| 0029 | `0x00153500` | `Research.FormID.ParseText` | "plugin + hex ID" or editor ID text | RL-0033 |
| 0030 | `0x013C10A0` | `Research.Papyrus.Game.GetFormFromFile` | Papyrus native | RL-0024 |

**Not located:** `0x00112FB0` (find a cell by editor ID, RL-0035). Its Steam code differs at `0x001130D3` because of an in-memory patch (RL-0042).

## Rejected addresses (never use)

| ID | Claimed identity | RVA | Why rejected |
|---|---|---|---|
| R-0001 | `TESForm::LookupByID` | `0x003C2F90` | Self-described placeholder in the original `relocations.hpp:41-47`; equals `0x3C2F70 + 0x20`; contradicts F4SE (`0x00152C90`). Was hooked at start-up by `Plugin.cpp`. |
| R-0002 | `DataHandler::LookupModByName` | `0x003C2F30` | Not an engine function: an F4SE C++ helper (`GameData.cpp:31`). No source for this address exists. |
| R-0003 | `DataHandler::GetLoadedModIndex` | `0x003C2F70` | Same: an F4SE helper (`GameData.cpp:67`). |

## Functions to discover (Phase 1 targets)

None of these names are assumed to correspond to a single function. They are research questions (see `ROADMAP.md` §R).

| Target | What to establish |
|---|---|
| Plugin list construction | where `plugins.txt` is read, the order files are opened, and where `compileIndex`/`smallFileCompileIndex` are written |
| Index exhaustion | what happens at the 254th/255th full plugin: skip, wrap, assert or crash |
| File→runtime FormID translation | the routine(s) applying FID-004 when records are read |
| Form registration / unregistration | insert and erase on the all-forms map |
| Runtime form ID allocation | the `0xFF` allocator |
| Save: plugin table write/read | how saves persist the load order and remap on load |
| Save: FormID write/read | per change form |
| Papyrus: handle ↔ form conversion | `IObjectHandlePolicy` implementation |
