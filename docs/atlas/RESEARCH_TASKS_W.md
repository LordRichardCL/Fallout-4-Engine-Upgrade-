# Measuring Option W: where would the engine need patches?

**Purpose:** Option W widens form IDs inside the engine, and Option F-engine needs W first (`DESIGN_A4_IDENTITY_MODEL.md` §3). Both are on hold because the number of engine places that build, split or store a 32-bit form ID is unknown. These tasks **count those places** in FERS (static, read-only, on the GOG profile; RL-0042 shows the plugin-loading and save code is identical in Steam). The counts decide whether W is reopened. They change nothing in the current direction (T1).

**What W would have to change, and the task that measures it:**

| Area | Why W must touch it | Task |
|---|---|---|
| Splitting an ID into plugin index + local ID | every `>> 24`, `& 0xFFFFFF`, `<< 24` assumes an 8-bit index | W-1, W-2 |
| The form's own ID field `TESForm +0x14` | 32 bits wide; widening moves every field after it in every form class | W-3 |
| The global form map | keyed by 32 bits (B4) | W-4 |
| The plugin arrays indexed by the top byte | `TESDataHandler +0xFC0` (full), `+0xFD8` (light) | W-5 (also gate G3 for T1) |
| Saves | IDs written into `.fos` (B8) | W-6 |
| Papyrus | 64-bit handles built from the 32-bit ID (B9) | W-7 |
| Runtime-created forms | the `FF` allocator (B10) | W-8 |

## Quick start: one button (FERS 0.10.17)

**Atlas Research → W measurement → Run all W searches**, then **Export report…**.
- It runs every regex search below (W-1, W-2, W-3, W-5, W-6, W-8) in one pass, and lists sites and distinct functions per pattern.
- It lists the **ID-handler candidates**: functions with 2 or more distinct ID patterns.
- The report (`w-measurement_<profile>.txt`) has the totals, the candidates and every function with a hit. Send that file.
- W-4 and W-7 start from known functions and RTTI, so they stay manual. The searches below remain the reference for what each pattern means and for sampling.

## How to work

- **Profile:** the GOG 1.10.163.0 profile.
- **Instruction search:** Assembly Explorer → Instruction search.
  - Choose **Regular expression**, and raise **Limit** from 2000 to `50000`.
  - FERS shows instructions in Ghidra's style, for example `SHR EAX,0x18` and `MOV EAX,dword ptr [RCX + 0x14]`. Matching ignores case.
- **Saving results:** right-click the result list → **Export all rows…** → `.txt`. Name the file after the task, e.g. `W-1_shr18.txt`.
- **What to send:** for each task, the exported file, or just the totals and the 10 functions with the most hits.
- **Status labels:** a match is a **lead**, not a finding. Only a function you have read and understood gets a research name and a *Confirmed* note.

---

### W-1 · Top-byte extraction: `>> 24`

- **Search (regex):** `SHR (E[A-Z]{2}|R[0-9]+D),0x18$`
  - This is a 32-bit shift right by 24, which takes the plugin index out of an ID.
- **Then:** sort by function and note how many **distinct functions** contain it.
- **Also run:** `SAR (E[A-Z]{2}|R[0-9]+D),0x18$` (the signed variant), and `MOVZX .*,byte ptr \[.* \+ 0x17\]` (reading the top byte of `+0x14` directly: `0x14 + 3 = 0x17`).
- **Tells us:** an upper bound on code that reads a plugin index from an ID. Not every hit is a form ID (colour values and packed flags use `>> 24` too), so the next step is a sample of 20 hits, sorted into "form ID" or "something else".

### W-2 · Splitting and composing: `& 0xFFFFFF`, `<< 24`, `0xFF000000`

- **Searches (regex), one at a time:**
  1. `AND (E[A-Z]{2}|R[0-9]+D),0xffffff$`: the local-ID part.
  2. `SHL (E[A-Z]{2}|R[0-9]+D),0x18$`: composing an index back into an ID.
  3. `0xff000000`: the index mask, and the runtime prefix.
  4. `0xfe000000`: the light prefix.
- **Shortcut:** Atlas Research → **FormID / plugin-index patterns** → **Scan all functions**, then export the list. It ranks functions by how many of these patterns they contain, together with `+0x370/+0x372` accesses.
- **Tells us:** the functions with **several** patterns are the real ID handlers. That count is the core of the W estimate.

### W-3 · Who reads or writes `TESForm +0x14`

- **Search (regex):** `dword ptr \[R[A-Z0-9]+ \+ 0x14\]`
  - This one is broad: many structures have a field at `+0x14`.
- **Narrow it:** keep only functions that **also** appear in W-1 or W-2. Then open 5 of them and check that the object really is a form (its other uses should include `+0x1A`, the form type byte, RL-0015).
- **Tells us:** whether widening the field itself (not just the index) is conceivable. If thousands of functions read `+0x14` as a form ID, a wider field is ruled out. W would then have to keep 32 bits in the form and add a side table, which is really T1 again.

### W-4 · The global form map

1. Open `0x152C90` (`TESForm::LookupByID`, verified) in the Function Explorer.
2. In its first instructions, find the **global** it reads the map from: a `MOV R..,qword ptr [0x14…]` after the lock call. Note that address.
3. Open **Cross References** on that global, and export every function that reads or writes it.
4. Among them, find:
   - the **insert** function (called when a form is created or loaded);
   - the **remove** function;
   - any **iteration** (a loop over buckets).
- **Tells us:** how many functions own the map's key format, and whether the key is used as a 32-bit hash (B4, UNVERIFIED).

### W-5 · Arrays indexed by the plugin byte (also G3 for T1)

- **Searches (regex):**
  1. `\+ 0xfc0\]`: the full-plugin array data pointer in `TESDataHandler` (+`0xFB0` mod list, +`0x10`).
  2. `\+ 0xfd8\]`: the light-plugin array.
- For each function, check whether the index comes from an ID's top byte (a W-1 shift nearby) or from a loop counter.
- **Tells us:**
  - for **T1 (gate G3):** every place that maps a form back to its plugin. Under T1 each such place reports `AtlasSlot01.esp` for sharing plugins, so each one is listed and assessed. **This task helps the current direction directly.**
  - for **W:** the number of plugin-table lookups that would need a wider index.

### W-6 · How saves store form IDs

- Start from `0xCDE4F0` (SaveGame) and `0xCDB3E0` (writes the ID arrays). Open each callee that writes data, and look for how an ID is written:
  - 4 bytes as-is;
  - or a packed 3-byte "RefID" (2-bit type + 22-bit value; described by external save-format documentation, UNVERIFIED for this build).
- **Searches:**
  - `0x3fffff`: a 22-bit mask;
  - `SHR (E[A-Z]{2}|R[0-9]+D),0x16$`: a shift by 22;
  - and `0xc00000`.
- **Tells us:** whether the save format has room for wider IDs. A 3-byte RefID would mean W also needs a new save format, which is the costliest kind of change (old saves).

### W-7 · Papyrus handles

1. Cross References → RTTI. Search vtable names containing `HandlePolicy` (CommonLibF4 calls the class `GameScript::HandlePolicy`; UNVERIFIED that the name survives in this build's RTTI).
2. Open each slot function. Look for how a 64-bit handle is built from a form ID (`SHL R..,0x20`, `OR`, a `0x14` read).
3. Also: Function Explorer full-text search for `GetFormFromFile`. Its native is `0x13C10A0` (RL-0024).
- **Tells us:** whether Papyrus keeps the form ID in exactly the low 32 bits (B9), and how many functions build or split handles.

### W-8 · The runtime (`FF`) allocator

- **Search:** `0xff000000` (from W-2), restricted to functions that **write** `+0x14` or call a constructor.
- **Look for:** a global counter that is incremented and then `OR`ed with `0xFF000000`.
- **Tells us:** B10, the allocator's width and whether IDs are reused. Option T3 (rejected) depends on it, and so does the stability of every `FF` ID in a save.

---

## Results so far

**Source census (RL-0045):** `atlas/tools/w-source-census/w_source_census.py` over the f4_decomp source (RL-0044). The counts are for engine code (library code excluded) and per function. The FERS binary counts are still to come; send the W measurement report to compare.

| Task | Distinct functions | Sites | Sample checked (form ID / other) | Notes |
|---|---|---|---|---|
| W-1 | 76 (`>> 24`), 15 (`+0x17`) | 82, 16 | 8 / 25 | the rest: colours, flags (`iFormFlags >> 24`), byte order |
| W-2 | 144 (`& 0xFFFFFF`), 56 (`<< 24`), 35 (`0xFF000000`), 5 (`0xFE000000`), 27 (`+0x370/+0x372`) | 188, 66, 46, 5, 88 | 3 / 25, 6 / 25, 8 / 25 | 297 functions have any W-1/W-2 pattern; **68** also use a form ID by name, a TESFile index or the converter. Candidates (2+ patterns): 29, about 11 of 25 sampled are ID code |
| W-3 | ≥ 1,754 (by name only) | ≥ 5,163 | — | a lower bound: raw `+0x14` reads are not counted |
| W-4 | **11** | — | all read | map `0x1458D36C8`, lock `0x1458D4130`, CRC32 of the 32-bit ID |
| W-5 | 19 (`+0xFC0`), 3 (`+0xFD8`) | 62, 5 | all listed | top-byte lookups: `0x11AE30`, `0x179780`, `0x1406135D0` |
| W-6 | — | — | read | **3-byte RefIDs: CONFIRMED** (`0xCFF4E0`/`0xCFF490`). 2-bit type + 22 bits: `01` = `Fallout4.esm` local ID, `10` = created `FF`, `00` = index into the save's table of 32-bit IDs |
| W-7 | — | — | read | handle = `PackHandle(formID, 16-bit extra, type)`: the form ID fills the low 32 bits (`0x12E2370`, `0x12E28C0`) |
| W-8 | 1 | — | read | `GetNextID` `0x115740`: `iNextID` (`+0xFA0`), wraps at `0x3FFFFF` back to `0x800`; released IDs reused after checks |

**Decision rule (proposed):**
- **W reopens** only if the confirmed ID handlers (W-1/W-2 after sampling) number in the **low hundreds**, the form map has few owners (W-4), and saves do not use 3-byte RefIDs (W-6).
- Otherwise the result is recorded and W stays on hold. That outcome is still useful: W-5 closes gate G3 for T1.
