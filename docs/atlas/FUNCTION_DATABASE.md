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
| Signature | `TESForm* (*)(UInt32 formID)`: as declared by F4SE, **not verified** |
| Calling convention | Microsoft x64 (assumed for a free function) |
| Parameters | `formID` in `ECX` (assumed from the convention) |
| Return | `TESForm*` or null (as documented) |
| Referenced structures | global form map (`STRUCTURE_DATABASE.md` §2) — hypothesis |
| Known callers / callees | not yet analysed (FERS profile required) |
| Verification method | none yet. Plan: FERS — function entry at this RVA, a single 32-bit argument, a read lock and a hash lookup on the all-forms map, ≥100 callers |
| Status / confidence | **documented** / medium |
| Source | F4SE v0.6.23 `f4se/GameForms.cpp:4` |

## FN-0002 · TESDataHandler singleton (global, not a function)

| Field | Value |
|---|---|
| Identifier | `TESDataHandler::Singleton` |
| Runtime | 1.10.163.0 |
| RVA | `0x058CF080` (pointer to `TESDataHandler*`) |
| Status / confidence | **documented** / medium |
| Source | F4SE v0.6.23 `f4se/GameData.cpp:4` (F4SE signature reference `856197F1…3588+305`) |
| Verification method | none yet. Plan: FERS — data xrefs from plugin-loading code; the pointed-to object has `files` at `+0xFB0` |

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
