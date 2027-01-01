# A4: plugins beyond 254 by index sharing (T1)

**On hold since 2027-01-01 (decision 6, §7):** Atlas works alongside the MediumMasters mod, which reaches the same goal with medium plugins (DESIGN Option M, RL-0050, RL-0051). Nothing here is to be hooked or reviewed for hooking until the user lifts the hold.

**Status: proposal; decisions 1–4 accepted (2026-12-20) and decision 5, keep local IDs, accepted (2026-12-31, §7). Stage 0 (the read-only dry run) is implemented in 0.10.14. Nothing that changes the engine is implemented or approved.** It follows the Atlas rules:
- evidence first, then the proposed change, then a testing strategy;
- no invented addresses;
- no silent changes to save files.

Every address below is **located** for the Steam exe `55F57947…9C36` (RL-0042: the running Steam code is byte-identical to the GOG code FERS decompiled), except those marked *decomp* (RL-0046, RL-0047). Those are from the byte-matched f4_decomp source and are not yet compared with the running game; 0.10.22's code comparison logs them. None is **verified** yet, and hooking requires verified. Raising each hook site to verified is part of the plan (§6, stage 1).

Background and the options considered (W rejected for now, T1 chosen, X as the fallback) are in `DESIGN_A4_IDENTITY_MODEL.md`. This document turns T1 into a concrete mechanism.

---

## 1. Evidence: how the engine handles plugin IDs today

| What | Where | Finding | Research |
|---|---|---|---|
| Plugin list | `0x046610` reads `Plugins.txt`; the file arrays have 32-bit counts | no plugin limit on loading | RL-0023, RL-0027 |
| Index assignment | `0x116C20` → `0x1304E0` | full file: **index = array position & 0xFF**, no count check; light: `FE` + 16-bit index | RL-0026, RL-0027 |
| The limit | the index is one byte | position 254 → `FE` (light marker), 255 → `FF` (runtime forms), 256 → `00` (collides with `Fallout4.esm`) | RL-0027 |
| File-local → runtime ID | **`0x131FA0`** | `id = owner.index << 24 \| (id & 0xFFFFFF)`, or the light form. **Every conversion seen ends here** (11 direct callers) | RL-0025, RL-0032 |
| Record headers | `0x132740` | owner = master by the ID's top byte; unknown byte → this file; then `0x131FA0` | RL-0031 |
| References in records | `0x1549F0` (647 call sites) and inlined copies | same rule through `0x12F980`; then `0x131FA0` | RL-0033, RL-0034 |
| Papyrus `GetFormFromFile` | `0x13C10A0` | file by **name**, then `0x131FA0`, then `LookupByID` | RL-0024 |
| Save: plugin list | write `0xCDF570`, read `0xCDF6D0` | written from the full array **in order**, with a **1-byte count** (it wraps past 255); read back **by name** | RL-0039, RL-0041 |
| Save: form IDs | write `0xCDB3E0`, read `0xCDB4D0` → `0xCDE410` → `0x131FA0` | written unconverted; on load the top byte is replaced by the named file's current index and **the low 24 bits are kept**; `FF` unchanged; a missing plugin's IDs are dropped | RL-0036 to RL-0041 |
| Form → file (reverse) | e.g. `0x36A220` (precombined mesh paths) | indexes the file arrays by the ID's top byte | RL-0025 |

**What this tells us:**
1. Nothing stops a 255th full plugin from loading. Its records simply get a colliding index byte.
2. Every file-local → runtime conversion passes through **one function, `0x131FA0`**, which receives the **owning file** and the ID. That is the place to give plugins beyond 254 their own IDs.
3. Saves keep the low 24 bits and resolve plugins by **name**. So IDs packed under one shared, named slot survive a save and reload, as long as the packing is the same in the next session.

---

## 2. The design

### 2.1 One dedicated slot plugin

Atlas ships an **empty plugin**, `AtlasSlot01.esp`. It is a real, normal plugin with no records, placed in the load order like any other, so it holds one ordinary index (≤ `0xFC`; `0xFD` is left unused, RL-0045).
- Every plugin beyond the 254 limit (a **sharing plugin**) has its own new records packed into this slot's 24-bit local space, `0x000001`–`0xFFFFFE`, about 16.7 M records. A record keeps its own local ID there when it is free (§2.9).
- Because the slot plugin has no records of its own, **packed IDs can never collide with a real plugin's IDs**.
- More slots (`AtlasSlot02.esp`, …) are possible later; one is enough for the first target (257 plugins).

**Why not share a real plugin's slot:** its own record IDs would have to be avoided, and if it were later removed, every packed ID would go with it. An empty slot avoids both.

### 2.2 The identity registry

`(sharing plugin name, its file-local ID)` → packed 24-bit local, assigned **once and never changed**.
- **How an ID is assigned (decision 5, §2.9):** a record keeps its own local ID when that ID is free. Otherwise it moves to the top of the slot.
- It is built before game data loads, by reading the sharing plugins' record headers from disk (read-only; Atlas already reads plugin headers).
- It is kept in an Atlas file, `Data\F4SE\Plugins\AtlasDiagnostics\identity\registry.tsv` (path to be confirmed), **append-only**. New records get new packed IDs; existing ones keep theirs, so updating a mod does not move its old forms.
- **Why not in the co-save:** the mapping must be fixed when data loads, at startup, before any save is chosen. Each save instead records which registry it was made with (§2.5).

### 2.3 The engine changes (each one gated; nothing beyond these)

| # | Where | Change | Why |
|---|---|---|---|
| C1 | the call to `TESFile::SetCompileIndex` `0x1304E0` inside `CompileFiles` `0x116C20` (redirected, §2.8), as each index is assigned. **Moved (RL-0047):** "after `0x116C20`" is too late, because archives are registered and records loaded inside it | when `CompileFiles` gives a planned sharing plugin a full index, pass the **slot's** index instead. Any other call: the original value | code that reads the index directly (the F4SE API, reverse lookups) then sees the slot, not a wrapped `FE`/`FF`/`00`. **Required by the F4SE co-save** (RL-0043). It also keeps the records loading (`FF` is skipped) and the BA2 archives registered (`00` is skipped), both RL-0047 |
| C2 | `0x131FA0` (hook) | if the owner is a sharing plugin: `id = slot << 24 \| registry[owner][id & 0xFFFFFF]`; an ID not in the registry → a reserved local that never exists, so it resolves to null. **Any other owner: the original code, unchanged.** The owner may be a **per-thread copy** of the file: follow `+0x08` to the original before the lookup (RL-0049 A) | gives every record and reference of a sharing plugin a unique runtime ID. One site covers record headers, references, Papyrus `GetFormFromFile` and save loading |
| C3 | `0xCDF570` (save plugin-list writer), 7 bytes at `0xCDF598` (§2.8) | write the list **without the sharing plugins**: the count becomes `keep + 1`, i.e. `files[0..keep]` (RL-0047) | otherwise the 1-byte count wraps (257 → 1) and the save is corrupted. Their forms are already saved under `AtlasSlot01.esp` (C2), so they are not needed in the list |

| C4 (proposed, RL-0046; **not implemented**; reduced by decision 5) | **2 sites:** the voice folder lookup (L5) and the reference comparison (L10). The other 8 (§2.7: L1–L4, L6–L9) use the local ID, which no longer changes | for a form of a sharing plugin, use its **file-local** ID and **real** plugin from the registry, not the packed ID and the slot | without it a sharing plugin's FaceGen, face textures, voice files, SCOL meshes and interior cell blocks are looked up under the wrong name. Kept local IDs solve this for all but the voice folder and the reference comparison. Until L5 and L10 exist, plugins that need them are excluded (§2.4) |
| C5 (**new**, RL-0050 A; not implemented) | `0x1B55BD0` *(decomp)*, 47 bytes, called only by `0x1304E0` and `0x132B60` | when the index is the slot's: return without attaching the file to the page cache. Any other index: the original code | the cache's key is **(index byte, 64 KB page)**, not the file. All sharing plugins carry the slot's index, so each would read the others' pages and load garbage. Light plugins are never attached either, and read from disk; the slot plugin is empty and loses nothing. **Required:** C1 must not be active without it |

- **C3 changes what a new save contains, so it is called out here explicitly.** It is still a valid save in the engine's own format. No existing save is ever opened for writing.
- Without C3 the engine itself writes a broken save, as it does today with more than 255 plugins.

### 2.4 Which plugins share

- Automatically, **the full plugins from position 252 on** (not counting the slot), in load order. Plugins 0–251 keep their normal IDs (`0x00`–`0xFB`), the slot takes `0xFC`, and `0xFD` stays unused (RL-0045), so DLLs and scripts that compute `index << 24 | local` for them keep working.
- **Excluded from sharing (stay below the limit, or Atlas refuses):** plugins with precombined meshes or previs. Precombines are found from the form's plugin through the reverse lookup (`0x36A220`), which would point at the slot. Atlas detects them by scanning the plugin (read-only) and tells the user to move them up the load order.
- **Also excluded (decision 5, RL-0049; since 0.10.26):**
  - a plugin with an **ID clash**: a record that must keep its local ID (the list is in §2.9) has an ID that another sharing plugin already has. The log names both;
  - until the L5 hook exists, plugins with dialogue (INFO): the voice folder is found by index byte;
  - until the L10 hook exists, plugins that edit placed references of another sharing plugin (`TESObjectREFR::InitItemImpl` compares their index bytes, which would both be the slot's).
  The dry run says how many more would share with each hook.
- **Candidate, not applied (RL-0047 E):** plugins whose precombines or previs are only in edits of **Fallout4.esm** cells may be able to share. The mesh path, the `.uvd` path and the CDX keys all go through Fallout4.esm's name and index. Open: the previs readers' index loop (RL-0045). It needs an in-game test before decision 3 is narrowed.
- Masters: a sharing plugin may be a master of another sharing plugin. Overrides go through `0x131FA0` with the master as owner, so C2 handles them the same way.

### 2.5 Saves and Atlas's co-save

- A save made with sharing active stores, in Atlas's own co-save, the **registry id and hash** and the list of sharing plugins.
- **On load:**
  - same registry: nothing to do;
  - registry missing or older (a packed ID unknown): **a warning naming the plugins**; the forms concerned resolve to nothing. Never a silent repair.
- **Without Atlas,** the save loads with `AtlasSlot01.esp` (empty) in the list. The packed forms resolve to nothing and are dropped by the engine's normal missing-form handling. They are never misread as another plugin's forms. The `.fos` is never rewritten.

### 2.6 Known, accepted limitations

| Limitation | Effect | Decided |
|---|---|---|
| DLLs that compute `index << 24 \| local` for a sharing plugin | right for every record that kept its ID (§2.9); wrong for the moved ones of that plugin | accepted (DESIGN §8) |
| Reverse lookups (form → plugin) for sharing plugins' forms | report `AtlasSlot01.esp` | listed per site as found; precombines excluded (§2.4) |
| Saves made with sharing need Atlas and the registry | §2.5 | accepted (DESIGN §8) |

---

### 2.7 C4: the local-ID sites (proposal; RL-0046)

**Reduced by decision 5 (§2.9):** with kept local IDs, only **L5** and **L10** still need a hook. The other sites stay listed because they show which records must keep their ID, and what would break if one moved.

**Status:** a proposal for review. Nothing here is implemented, hooked or patched. Every address is from the f4_decomp source (byte-matched to 1.10.163, so the code is CONFIRMED for that build). Each one must still be checked against the game's own bytes before it is used, as for C1–C3 (§6 step 3).

**Evidence.** These functions take the plugin from the form's own file list (`TESForm::GetFile(0)`: the real plugin, which T1 keeps). They then use `formID & (light ? 0xFFF : 0xFFFFFF)` as the record's ID in that plugin. Under T1 that is the packed ID, not the ID in the file.

| Site | Function | Builds | C4 change |
|---|---|---|---|
| L1 | `TESNPC::GetFaceGenGeomFileName` `0x5B8F90` | the FaceGen head mesh name | replace the masked ID with the file-local ID |
| L2 | `0x5B57F0` | face customization textures (`_d`, `_msn`, `_s`) | same |
| L3 | `BSFaceGenUtils::UpdateFaceCustomizationTexturesFunctor` `0x6938A0` | the same textures, on update | same |
| L4 | `0x6124F0` | the voice file name `<id>_<n>` | same |
| L5 | `0x6135D0` | the voice folder (plugin by **top byte**, via the data handler) | use the form's real plugin |
| L6 | `BGSStaticCollection::InitItemImpl` `0x2FCE40` | `SCOL\<plugin>\CM<id>.NIF` | replace the masked ID |
| L7 | `BGSStaticCollection::BuildCreatedNIFName` `0x2FE850` | the same name, when it is created | same |
| L8 | `0x3AE720` | interior cell block (`id % 10`) | same |
| L9 | `0x3AE7B0` | interior cell sub-block (`id % 100 / 10`) | same |
| L10 | `TESObjectREFR::InitItemImpl` `0x3ED0F0` | "is this reference edited by another plugin" (index byte vs the last plugin's index) | compare the real plugins |

**Added by RL-0050 B (proposed, optional):** two places compare the local ID with the plugin **file** while the game runs. Without them, the records concerned must keep their ID (§2.9). With them, they could move.

| Site | Function | Compares | C4 change |
|---|---|---|---|
| L11 | `TESForm::FormIDMatchesWithoutIndex` `0x1547E0` *(decomp)*, 14 bytes | the low 24 bits of a form's ID with a group's label in the file (used through `TESFile::FindForm` `0x130A20`) | compare with the file-local ID |
| L12 | `0x3BD030` *(decomp)*, find a reference in a file | the same, for one placed reference | same |

Left out for now:
- `0xB835D0`, which gives the holotape menu the local ID of a text-replacement form (RL-0049 E): right when the record keeps its local ID (§2.9), wrong when it moved;
- the 6 other top-byte lookups of RL-0046 A: cosmetic, already covered, or UNKNOWN. They are to be re-checked if C4 goes ahead.

**Approach.**
- One helper: `RealIdentity(formID) → (plugin, fileLocal)`, which reads the registry. It returns nothing for a form that is not packed, and then the site keeps its original code.
- Each site calls it only where it masks the ID, or (L5, L10) where it looks up the plugin.
- Two ways to hook:
  - at the function entry, rebuilding the result: safer to reason about, but some sites are large;
  - at the mask instruction: smaller, but tied to the exact bytes.
- The A3-format hook-site proposal picks one per site, with the bytes.

**Gates for C4.** Each site must pass all of these:
- the bytes are read from the running game (GOG or a decrypted Steam image) and match the decomp;
- the site's callers are confirmed by FERS xrefs;
- a test plugin with one record of the type, loaded as a sharing plugin with a simulated limit, finds its asset: the head mesh, a face texture, a voice line, a SCOL mesh, or the interior cell after a save and reload.

**Testing strategy.**
1. Build a test plugin with one NPC_ that has FaceGen, one voiced INFO, one SCOL and one interior cell.
2. Load it with a simulated limit so that it shares, and check each asset in game: with C4 off (expected to fail, which proves the site matters) and with C4 on (expected to pass).
3. Run the same test with the plugin below the limit, as the control.
4. Save, reload and compare. Reload with Atlas off: the packed forms are dropped and nothing else is affected.

**Cost.** Two sites (L5, L10) after decision 5, each its own hook and gate. The dry run's `A4 sharing totals` line says how many more plugins each one would allow.

### 2.8 Hook-site proposals for C1–C3

**Status:** a proposal for review, like A3 §3 was. Nothing is hooked or patched. Each site moves to **verified** only with in-game evidence (§6 step 3).

| | C1 | C2 | C3 |
|---|---|---|---|
| Site | the call to `SetCompileIndex` `0x1304E0` in the main loop of `CompileFiles` `0x116C20` *(located)* | `0x131FA0` *(located)*, 55-byte leaf | `0xCDF598`, in `BGSSaveLoadGame::SavePluginList` `0xCDF570` *(located)* |
| Bytes | the call's address comes from the next log (`0x116C20`, 1153 bytes, is in the default list) | entry bytes come from the next log | **known:** `0F B6 9F D0 0F 00 00`, from the running Steam game and equal to GOG (RL-0042, RL-0049 B) |
| What it does | sets the plugin's index: `+0x370`, the top byte of `+0x330`, and the object at `+0x50` (not for `FE`) | file + local ID → runtime ID: `FE`+light index, or the `+0x370` byte | reads the full-plugin count, cut to 8 bits. It is written to the save and bounds the name loop |
| Patch | change the call's target to an Atlas function. For a planned sharing plugin and a full index it passes `S`, then calls the original setter | entry detour to an equivalent Atlas function. **Fast path:** light, or `+0x370 != S` → the original result. Otherwise follow `+0x08` to the original file, then `S << 24 \| registry[owner][local]`. Local `0` stays `0`; not in the registry → the reserved local | the same 7 bytes: `BB <keep+1 as 4 bytes> 66 90` (`mov ebx, keep+1`; 2-byte no-op). With the real limit `BB FD 00 00 00 66 90`. One aligned 8-byte write |
| Not affected | the console hot load `0x11B8C0` and `AddToDataHandler` `0x130570` call the setter themselves | every plugin that keeps its index | the light-plugin list |
| Refused when | the call does not go to `0x1304E0`; no plan; the slot's own call did not get `S`. Checked on **every** pass: a game reset clears all indices and assigns them again (RL-0049 C) | entry bytes ≠ the bytes read in game; C1 not active | the 7 bytes differ; C1 not active |
| Undo | restore the call target; assigned indices stay until the next reset or restart | remove the detour | restore the 7 bytes; saves made meanwhile need Atlas (§2.5) |

- **Alternative for C1,** if the call cannot be redirected: an entry detour on `0x1304E0` that acts only when called from inside `0x116C20`. It is more intrusive, so it is the fallback.
- The logic of C2 exists as tested code without a hook (`atlas/identity`, RL-0049 H).

**Tests (stage 1 on a copy of the game folder):**
- C1: with a simulated limit, the log shows each sharing plugin's `+0x370` = `S`, its archives registered, and its records loaded (the lookup test finds one of its forms). Repeat after loading a save, which can reset the game's data;
- C2: the stage-1 timing (G4), and lookups of packed IDs. **Also while playing:** walk through cells that hold references of a sharing plugin, because the per-thread copies are used only then;
- C3: save, reload and compare the plugin list (stage 2).

### 2.9 Keep each record's own local ID (decision 5, accepted 2026-12-31; RL-0049 D)

**The problem it solves:** the engine names FaceGen, face textures, voice files, SCOL meshes and interior cell blocks after a record's local ID. The first design packed every record from `0x800`, which changed that ID. Plugins with NPCs, dialogue, SCOLs or interior cells were then excluded, or needed the ten C4 hooks.

**The rule:**
1. Records the engine finds by local ID keep it. They are placed before any other record:
   - named after the ID: NPC_, INFO, SCOL, new interior CELL;
   - **read again from the file during play (added 0.10.27, RL-0050 B):** every new CELL, WRLD, QUST and DIAL, and every new placed reference.
2. If one of them is already taken by another sharing plugin, the later plugin may not share. The log names the record and the plugin that has the ID.
3. Every other record keeps its ID if it is free. Otherwise it moves to the highest free ID (from `0xFFFFFE` down).
4. Plugins that need no extra hook take their IDs first, then those that need L5 or L10, then the RL-0047 E candidates. Within each group, load order decides.
5. Assignments never change (§2.2).

| | First design: packing from `0x800` | Decision 5: keeping local IDs |
|---|---|---|
| NPCs, SCOLs, interior cells | excluded until C4 | share with C1–C3 alone |
| Dialogue with voice files | excluded until C4 | needs one hook (L5) |
| Edits of another sharing plugin's references | excluded until C4 | needs one hook (L10) |
| C4 sites to hook | 10 | 2 |
| Precombines in Fallout4.esm cells only | could not work: previs finds references by local ID | possible, if the references keep their IDs; needs an in-game test |
| DLLs and scripts that compute `index << 24 \| local` | wrong form | right form for every record that kept its ID |
| New limitation | none | two plugins whose NPCs (or dialogue, SCOLs, interior cells) use the same local IDs cannot both share. New Creation Kit plugins all start at `0x800`, so clashes will happen; the dry run counts them |

**The longer list means more clashes** than 0.10.26 counted, above all through placed references. The dry run says how many the hooks L11 and L12 would remove.

**If clashes turn out to be common** in real load orders, the choices are to let the plugins that clash least share, or to add a second slot plugin. Neither is designed: the user's log decides whether it is needed.

**Status:** the dry run plans with this rule since 0.10.26 (0.10.25 reported it next to the first design). Effects in game are UNVERIFIED.

## 3. Open gates (must close before stage 2)

| Gate | Question | How |
|---|---|---|
| **G1 · F4SE co-save (E1)** · *source reviewed, RL-0043: not a blocker* | ~~F4SE writes its own plugin list with a `UInt8` count.~~ **Corrected:** 0.6.23 writes `PLGN` with a `UInt16` count. It keys each plugin by its **index byte** (`+0x370`), lets the last entry with a key win, and leaves out files whose byte is `FF`. With **C1** every sharing plugin and the slot are written and read back as `S`, so packed IDs resolve to themselves. **Remaining risk:** if the plugin behind the *last* `S` entry is missing at load, F4SE drops every packed form in every F4SE plugin's co-save data (fail-safe: dropped, never misread). | stage 2: (a) a round trip of F4SE Papyrus registrations on sharing plugins' forms; (b) one sharing plugin removed: forms dropped, with Atlas's warning. The `modInfoList` order and `+0x372` on full files are logged read-only since 0.10.17 (`File list (G1)`) |
| G2 · which list the record loader walks | sharing plugins must load in load order like the rest | **Passed in the source (RL-0047, STRONG):** `0x120C80` walks the load-order list and loads every file whose index is not `FF`, so sharing plugins at the slot's index load in load order. Stage 1 still observes it |
| G3 · other reverse lookups | any code that indexes the file arrays by an ID's top byte | **Audited in the decomp source (RL-0046): not passed as designed.** 7 top-byte lookups, 1 index comparison, and 9 places that use the runtime ID's low bits as the plugin's own ID in file names (FaceGen, face textures, voice, SCOL meshes, interior cell blocks). Packing breaks the last kind. Needs a fix (C4) or wider exclusions before stage 1; to be confirmed with FERS xrefs. **Decision 5 (§2.9) avoids all of the last kind but the voice folder.** Still open: L5 and L10 |
| G4 · hook cost | `0x131FA0` runs for every record and reference (millions per start) | **Estimate from the source (RL-0047):** one call per record plus one per form-ID field (`AddCompileIndex`, 323 loaders). The fast path is one byte compare, so roughly 20–80 ms per start (UNVERIFIED). Stage-1 measurement; target: no measurable startup change (as the A3 trace, RL-0019) |
| G5 · `0x131FA0` hook site | it is a 55-byte leaf function | **Proposal written (§2.8), C2's bytes pending the next log:** the leaf makes no calls, so a full detour is possible. Exact entry bytes come from the next code comparison. Refused if another mod already patched it (RL-0042 found one such patch elsewhere) |

---

## 4. Risks

| Risk | Mitigation |
|---|---|
| **Index `0xFD` is special in previs culling (RL-0045; decided 2026-12-26).** `BSPreCulledObjects` keys its ID → 3D map by form ID, and the engine registers its runtime precombined meshes there as `0xFD` + cell + counter. With 254 or more full plugins the slot would sit at `0xFD` (keep = limit − 1). Today, unmodified, the 254th full plugin sits there too | **done in 0.10.19:** the slot never takes `0xFD` (252 real plugins keep `0x00`–`0xFB`, the slot takes `0xFC`; an installed slot at `0xFD` or later is planned at `0xFC` with a warning), and the limit check warns about a full plugin at `0xFD` (`WARNING: full plugin at index FD`). **0.10.20:** sharing starts at 254 full plugins, so under A4 no plugin ever gets `0xFD`. Effect in game UNVERIFIED |
| **Packed local IDs break asset names (RL-0046, NEW).** FaceGen head meshes (`0x5B8F90`), face textures (`0x5B57F0`, `0x6938A0`), voice files (`0x6124F0`, folder by top byte in `0x6135D0`) and SCOL meshes (`0x2FCE40`, `0x2FE850`) are named after the form's runtime local ID, which packing changes. Interior cell blocks (`0x3AE720`, `0x3AE7B0`) are computed from it too | **decision 5 (§2.9):** those records keep their local ID, or the plugin does not share. Dialogue waits for the L5 hook. Effect in game UNVERIFIED (missing FaceGen may fall back to a runtime head; missing voice gives silent lines) |
| **Per-thread file copies (RL-0049 A, NEW).** Cells and references stream in through copies of the file object. A lookup by file pointer misses them, so a sharing plugin's references would vanish during play while start-up looks fine | C2 follows the copy's link (`+0x08`) to the original first. Covered by the model test; the stage-1 test must include walking through cells |
| **Sharing plugins would read each other's pages from the file cache (RL-0050 A, NEW).** Records would be garbage, at start-up and in play | C5: sharing plugins stay out of the cache. Covered by the model test. Cost: their reads go to disk, as for light plugins today; stage 1 measures it |
| **The MediumMasters mod is installed (RL-0050).** It patches the same functions and uses index `FD` | A4 refuses to start; the dry run warns |
| A missed conversion path gives wrong forms silently | all 11 direct callers of `0x131FA0` are known; G3; stage-1 diagnostics compare every lookup of a slot ID against the registry |
| Another mod hooks the same functions | byte checks before any patch (as A3); refuse and log |
| Save corruption | C3; never write to existing saves; test only on copies; the registry check (§2.5) |
| Thread safety | the registry and the sharing table are built before data loads and never change after; C2 only reads them |
| F4SE co-save (G1) | reviewed (RL-0043): safe with C1. If the last `S` entry's plugin is missing, F4SE data for packed forms is dropped; Atlas warns. Stage-2 tests (a), (b) |

---

## 5. Testing strategy

All tests run on a **disposable copy of the game and saves** (TESTING.md).

| Stage | What | Changes the engine? |
|---|---|---|
| **0 · dry run** | Atlas reads the load order and plugin files and logs what A4 *would* do: the plugins that would share, the slot, the registry it would build, record counts, excluded plugins (precombines), and the G1 risk. Unit-tested with fakes. | **No.** Read-only, like the current observer. |
| 1 · trace on a test install | generated test plugins (a few records each, known IDs, one overriding another) to make 257 full plugins. The existing lookup trace records what loads and which IDs collide today. Then C1 + C2 behind a switch. Each record's ID, form type and editor ID is checked against the registry. | yes (C1, C2), opt-in, test install |
| 2 · saves | save, reload, compare. Reload with Atlas off: packed forms dropped, nothing else affected. F4SE co-save round-trip (G1). Papyrus `GetFormFromFile` on a sharing plugin. | yes (C3 added) |
| 3 · real load order | the user's own setup, on a copy, after stages 1–2 pass | yes |

Each stage ends with a log review before the next starts. **Rollback** at any stage: switch off and restart. Saves made with sharing then lose only the sharing plugins' forms (§2.5).

---

## 6. Plan

1. **Stage 0 (dry run).** Read-only. Can start on approval of this document.
2. ~~Close G1 (F4SE source)~~ done in source (RL-0043; stage-2 tests remain); close G2/G3 (FERS).
3. A hook-site proposal for C1/C2/C3 in the A3 format: exact bytes, patch, refusal rules. Promote those three addresses to **verified** with in-game evidence. This needs separate approval.
4. Stages 1–3.

## 7. Decisions (recorded 2026-12-20)

The user accepted the first five, and chose M1 in the sixth. The gates in §3 stay open; C1–C3 still need their own hook-site proposal (§6 step 3).

| Question | Decision |
|---|---|
| 1. A **dedicated empty slot plugin** (`AtlasSlot01.esp`) rather than sharing a real plugin's slot? | **Accepted** |
| 2. **C3:** new saves written while sharing is active leave the sharing plugins out of the save's plugin list? | **Accepted** |
| 3. **Plugins with precombines/previs** may not share (Atlas asks the user to move them below 254)? | **Accepted** |
| 4. **Start stage 0** (the read-only dry run) now? | **Accepted**; implemented in 0.10.14 (§8) |
| 5. **Keep each record's own local ID** when it is free (§2.9), instead of packing from `0x800`? (2026-12-31) | **Accepted** (2026-12-31); in the dry run since 0.10.26. The user's next log shows how many plugins clash |

| 6. **Medium plugins (DESIGN Option M) or A4?** M1: work beside the MediumMasters mod. M2: continue A4. M3: Atlas's own medium support (2027-01-01) | **M1, and A4 stays on hold** (2027-01-01). The hold is looked at again when the medium and clash counts from the user's load order are in |

## 8. Stage 0: the dry run (0.10.14)

`bA4DryRun=1` in `AtlasDiagnostics.ini`. At PostPostLoad, before game data loads, Atlas:
1. reads `plugins.txt`, the implicit masters and `Fallout4.ccc`, and projects the load order (the same projection as the prediction check, RL-0014);
2. if there are more full plugins than A4 lets use (the limit, without `0xFD`: 253 with the real limit, so from 254 full plugins on), places the slot (its own position if `AtlasSlot01.esp` is installed early enough, otherwise right after the kept plugins). The first limit − 1 real full plugins keep their index, but never more than 252, so nothing is planned at `0xFD` (RL-0045; with the real limit: `0x00`–`0xFB` kept, slot `0xFC`); the rest would share;
3. reads each sharing plugin in full (record headers, plus the subrecords of every CELL record, compressed ones inflated with zlib since 0.10.15), and logs:
   - its position and the index byte the engine gives it **today** (`FD`, `FE`, `FF`, `00`, …);
   - its new and override record counts, and any masters that are themselves sharing plugins;
   - precombine/previs markers (`PCMB`, `XCRI` / `VISI`, `RVIS`, `XPRI`, as in xEdit's `wbDefinitionsFO4`), counted **separately for new cells** (cells it defines) **and override cells** (edits of a master's cells). Since 0.10.15. Any marker **EXCLUDES** the plugin (decision 3), and the reason says which kind:
     - **new cells:** their precombined meshes and previs files are named after this plugin and the cell's FormID (`meshes\precombined\<plugin>\<cell>_…`, `vis\<plugin>\<cell>.uvd`). Under sharing the game would look under the slot's name, so the files would have to move, as the Multiplexer does when it compiles a new cell (its `PRECOMBINED_CELLS_DESIGN.md`), or be rebaked;
     - **override cells only:** the files are named after the master, which keeps its index. What would change is the numbering of the previs ID table, which follows the winning plugin (Multiplexer P2b). **UNVERIFIED** for A4: whether the game resolves these paths from the defining plugin under sharing. Until that is shown in game, these plugins stay excluded;
   - CELL records that could not be read (a corrupt compressed record). Such a plugin is excluded too (fail closed), since its precombines are not ruled out;
   - since 0.10.21, its new NPC_, INFO, SCOL and interior CELL records (`Named by local ID`), and the sharing plugins whose references it edits (RL-0046);
   - since 0.10.23:
     - for the edits of cells, how many are of Fallout4.esm cells. A plugin excluded only for precombines in Fallout4.esm cells is flagged as an RL-0047 E candidate (still excluded), and `A4 dry run done` counts them;
     - the `A4 save plugin list (C3, RL-0047)` line: the 8-bit count the game writes today, and the count with C3;
   - since 0.10.26, its IDs under decision 5: how many records keep theirs, how many move, and any clash. A clash, dialogue (L5) or edits of another sharing plugin's references (L10) exclude it. `A4 sharing totals (decision 5, RL-0049)` counts how many would share now, and with each further hook or test. A plugin that cannot be read to its end is excluded (0.10.25);
   - since 0.10.27 (RL-0050): the longer list of records that must keep their ID (`Read again by local ID`), the clashes L11 and L12 would remove, and whether the plugin fits the medium format instead. A warning if `MediumMasters.dll` is installed;
   - three sample assignments (`file-local → slot-local`), moved records first;
4. logs the registry size against the slot's capacity, and the G1 result (RL-0043).

Nothing is stored: the registry exists only in memory for the log. Nothing is hooked, called or written.

`iA4DryRunLimit=N` (2–254) **simulates** a lower limit so the plan can be checked on a load order under 254 (e.g. `200` on a 218-plugin setup makes the last 19 full plugins "share"). The log says SIMULATED.

Unit tests (`test_research`, `test_f4se`):
- 257 full plugins give the slot at `FC` (`FD` left unused), five sharing plugins, today's bytes `FC`, `FD`, `FE`, `FF`, `00`; the first keeps its IDs, and two others with the same IDs move to the top of the slot;
- an installed slot at `FD` is planned at `FC`, with a warning;
- a plugin defining a PCMB cell is excluded for its new cells, one editing a master's compressed XPRI cell for override cells only, one with a corrupt compressed cell as unreadable;
- a sharing plugin can be a master of another;
- a simulated limit with the slot installed;
- the CELL marker scan, new and override cells counted apart, compressed records inflated;
- NPC_, SCOL and new interior cells share when their IDs are free and clash when not; INFO waits for L5; a cell without DATA counts as interior; editing a reference of another sharing plugin waits for L10; a previs candidate must also keep its references' IDs (0.10.26);
- the setting is off by default.
