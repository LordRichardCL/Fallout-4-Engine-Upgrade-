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
