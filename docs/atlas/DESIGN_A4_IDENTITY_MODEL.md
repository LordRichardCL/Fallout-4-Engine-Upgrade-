# Project Atlas — A4 Identity Model (design document)

**Status: DRAFT, not reviewed, not approved.** Nothing in this document is implemented, and nothing may be implemented from it until it is approved (ROADMAP A4 exit gate: "design reviewed with evidence for every boundary").
It is written under the Atlas rules:
- no invented addresses or layouts;
- confirmed facts, strong hypotheses, unverified assumptions and unknowns are labelled as such;
- no save file is ever modified silently.

Evidence labels used below:

| Label | Meaning |
|---|---|
| **CONFIRMED** | observed in the running 1.10.163 game by Atlas, or read in primary source (F4SE/CommonLibF4 code) |
| **STRONG** | two or more independent secondary sources agree, not yet observed |
| **UNVERIFIED** | one source or an inference |
| **UNKNOWN** | no evidence yet |

## 1. Problem and target

- **Goal:** more than 254 full plugins: 257 as the first target, i.e. 3 beyond the documented limit (ROADMAP A5).
- **Documented model** (FID-001..003, corroborated):
  - a full plugin's runtime FormID is `index:8 | local:24`, with index `0x00`–`0xFD`;
  - `0xFE` marks light plugins (`0xFE | lightIndex:12 | local:12`);
  - `0xFF` marks forms created at runtime.
- **So the limit comes from the encoding, not from a counter:** a 255th full plugin has no high byte left to receive.
- **What the user's own setup shows (RL-0015):** 218 full and 733 light plugins load and are indexed exactly as the load-order model predicts, so the model is right up to 218. Nothing has been observed above 254: no load order that large has been tested.

## 2. What the evidence says so far

### 2.1 Confirmed in the running game

| Fact | Evidence |
|---|---|
| `TESForm::LookupByID` (RVA `0x00152C90`) takes a 32-bit ID and returns the form or null | RL-0015/RL-0016 (verified), RL-0017–RL-0019 (traced) |
| `TESForm +0x14` holds the form's own 32-bit ID; `+0x1A` its form type | RL-0015/RL-0016 (read back from returned objects) |
| `TESFile +0x370` (`compileIndex`) equals the plugin's position in the full array, and `+0x372` (`smallFileCompileIndex`) its position in the light array, for all 951 plugins | RL-0014/RL-0015 |
| **Light and runtime-created IDs go through the same lookup function as full IDs** | RL-0017: 94.5 % full, 4.9 % light, 0.6 % `FF`, all in the same function |
| The lookup is called from **many threads at once**, during load and in play | RL-0017–RL-0019: 7 threads during data load, 24 in a session |
| **14 other DLLs call the lookup directly** (PRKF, f4ee, f4pm, XDI, RustyFaceFix and 9 more), at 37 call sites | RL-0018 |
| About 23.8 M lookups happen before the main menu, and about 5.5 M during a save load; the average lookup takes about 37 ns | RL-0017, RL-0019 (889 ms over 23.8 M) |
| Lookups above the loaded full count happen (1,005 per start, all null), using indices `F0` and `F6` only, from two engine call sites | RL-0018 (callers and code under study: TESTING §4.4 step 9a) |

### 2.2 Strong or unverified, not yet observed

- **B2:** `compileIndex` is 8 bits wide. STRONG (F4SE, CommonLibF4).
- **B4:** the global form map is keyed by a 32-bit ID. UNVERIFIED (CommonLibF4 only).
- **B9:** Papyrus handles are 64-bit, with the FormID in the low 32 bits. STRONG for the width; the upper 32 bits are UNKNOWN.
- **E1:** the F4SE co-save remaps 8-bit or `0xFE000 | light` indices, keyed by each plugin's index byte. CONFIRMED in F4SE 0.6.23 source. *Corrected by RL-0043:* new co-saves (`PLGN`) have a 16-bit count; the 8-bit count is only in the deprecated `MODS` reader.
- **E2/E3:** the F4SE and CommonLibF4 APIs expose `uint8` indices. CONFIRMED in source.

### 2.3 Unknown, and decisive for any design

- **B6:** where the engine translates a plugin's file-local FormIDs (master index → runtime index) while loading. **Record headers: located (GOG, RL-0031)** in `0x132740`, which picks the owner from the resolved master array and calls `0x131FA0`. References inside records: **located (GOG, RL-0033/0034)** in `0x1549F0` (647 call sites) plus inlined copies; every path ends in `0x131FA0` (11 direct callers). Steam check pending.
- **B8:** how saves store FormIDs and the plugin table. UNKNOWN for this build.
- **B10:** the width of the runtime (`FF`) ID allocator and whether IDs are reused. UNKNOWN.
- **B11:** other caches keyed by FormID, besides the global map. UNKNOWN.

## 3. Options

### Option W — Widen the identity (e.g. a 16-bit plugin index, 64-bit FormIDs)

Every form stores its ID as 32 bits (CONFIRMED at `+0x14`). The form map is keyed by 32 bits (UNVERIFIED). Saves (B8), Papyrus (B9), the F4SE co-save (E1) and every F4SE and CommonLibF4 plugin (E2/E3) are built on 32-bit IDs and 8-bit indices.

Widening would change the size or meaning of a field the whole executable and ecosystem compile against. It would need patches at every read and write of these fields, none of which are located, and it would break every existing DLL.

**Assessment: not feasible** under the Atlas rules, which forbid modifying structures on guessed layouts and require verified hooks. **Rejected.** The rejection rests on CONFIRMED facts, not on difficulty alone.

### 3.1 Where a 64-bit identity fits (added after the user's question)

The aim of a 64-bit form identity is not dropped. The question is where it lives:

- **In the engine (W):** every form's `+0x14` field, the form map, the save format, Papyrus handles and every F4SE/CommonLibF4 DLL would change together. This would mean patching each instruction that reads or writes a form ID, in code that is encrypted on disk (RL-0011) and not located. No such site list exists yet.
- **In Atlas (T1):** the 64-bit identity is `(plugin, 24-bit local ID)`. It is real and persistent (Atlas's co-save, the Atlas DLL API, diagnostics), and Atlas maps it to the 32-bit runtime ID the engine already understands. The capacity gain is the same: plugins beyond 254 get distinct identities. The engine's view stays 32-bit.

**What would reopen W:** the measurement in `RESEARCH_TASKS_W.md` (W-1 to W-8). Concretely: evidence that the number of engine sites that read or write a form ID is small enough to patch and verify one by one. That is measurable: a FERS analysis of decrypted in-memory code would count the uses of the `+0x14` field and the form-map keys. Until then W stays out of the design, as a reasoned position, not a ruling against the goal.

### Option F — A new plugin file format with 64-bit IDs (e.g. `.espx`) (added 2026-12-21 at the user's request)

**Status: recorded for comparison. Not proposed, not being built.** Before this entry, no new file format had ever been part of the design. The 64-bit identity the user chose (§3.1, §8) lives inside Atlas, not in plugin files.

**The idea:** plugins in a new format whose records carry 64-bit form IDs (for example a 32-bit plugin number and a 32-bit local ID), so the format itself has no 254 limit and no 16.7 M-records-per-plugin limit.

**Two variants, very different in cost:**

| Variant | What happens to `.espx` | Engine change | Cost |
|---|---|---|---|
| **F-engine** | the game loads `.espx` itself | everything W needs (64-bit IDs in memory, the form map, saves, Papyrus, every DLL), **plus** a second record parser (`0x132740`, `0x132830`, `0x131110` read the TES4 format) and file discovery for the new extension | **highest of all options.** It depends on W being feasible, which the W measurement (`RESEARCH_TASKS_W.md`) must show first. No tool (CK, xEdit, LOOT, mod managers) could read the files |
| **F-offline** | a tool **compiles** `.espx` into ordinary `.esp`/`.esm` files before the game starts | none | a tooling project, not an engine one: this is close to what the Multiplexer already does (combining many plugins into fewer, translating FormIDs, previs and precombines). It removes no engine limit, it only moves records around |

**What F would add over T1:**
- more than 16.7 M new records in one plugin. No known mod needs this;
- a 64-bit identity stored in the file, rather than in Atlas's registry. T1 already gives each record a permanent `(plugin name, local ID)` identity, without a new format.

**What it would cost beyond W:** a format specification, writers in at least one authoring tool, and support in every tool that reads plugins. Until then a mod author could only make `.espx` files with tools written for it.

**User input (2026-12-21):** breaking the CK, LOOT and xEdit is acceptable. A **converter** would upgrade existing plugins to the new format, and the tools would be patched to recognise it. This removes the tooling cost from the comparison (F-offline's converter is the same kind of tool), but not the engine cost:
- **A converter changes files, not the engine.** The game must still parse the new records (a new reader in place of `0x132740`/`0x132830`/`0x131110`). After loading it must still hold each ID somewhere. If that is still the 32-bit `TESForm +0x14` field, the wider file IDs have to be translated down to 32 bits, which is T1 again.
- **Zero-padding alone adds no capacity.** Extending `0x05000801` to `0x00000000_05000801` keeps the 8-bit plugin byte. The converter must also **renumber** plugins into a wider field (e.g. a 16-bit plugin number), and the engine must read that field.
- **The CK is not open source**, unlike LOOT and xEdit. Patching it is a binary-patching project like the game itself.
- **So the deciding question is unchanged:** can the engine hold and use wider IDs (W)? The W measurement (`RESEARCH_TASKS_W.md`) answers it.

**Assessment:**
- **F-engine** stands or falls with W. It is not considered until the W measurement shows that W is feasible.
- **F-offline** needs no engine work. If it is ever wanted, it belongs with the Multiplexer, not Atlas.
- **Update 2027-01-01 (RL-0050): the useful part of `.espx` now exists, as Option M below.** A new kind of plugin does not need a new extension or 64-bit IDs. Recommendation: do not build `.espx`.

### Option M — Medium plugins (added 2027-01-01; RL-0050)

**The idea** comes from Starfield, and the MediumMasters mod brings it to Fallout 4 1.10.163: a header flag (`0x400`) marks a plugin as medium. Medium plugins share the one full index `FD`, and the next 8 bits say which of them it is: `FDxxyyyy`.

| | Full | Medium | Light |
|---|---|---|---|
| Plugins | 253 (`00`–`FC`) | 256 | 4,096 |
| New records each | 16.7 M | 65,535 | 4,096 |
| Runtime ID | `xxyyyyyy` | `FDxxyyyy` | `FExxxyyy` |

**Compared with what `.espx` was meant to do:** more plugins (yes: 253 full + 256 medium), a new kind of file that is converted once (yes: a flag, and new IDs where needed), 64-bit IDs (no, and not needed: the IDs still fit in 32 bits, so the engine, saves and DLLs keep their layouts).

**Compared with T1 (A4):**

| | T1, index sharing | M, medium plugins |
|---|---|---|
| Plugin files | unchanged | converted: the flag, and new IDs for records above `FFFF` |
| ID space | one 24-bit space for all sharing plugins, so **IDs clash** | 16 bits per plugin, so **no clashes** |
| Plugins with precombines | excluded | allowed: the mod draws such a cell's objects as ordinary ones |
| Registry file | needed, permanent | not needed: the file's own ID and the plugin's position give the ID |
| Existing saves | a plugin that starts to share gets new IDs for the records that move | a converted plugin gets new IDs for the records that were renumbered |
| Saves afterwards | need Atlas and its registry | need the mod and its `.fos.mm` file |
| Engine changes | C1–C3, C5, L5, L10 (and L11, L12): 6 to 8 sites | over 50 places |
| State | design and tested logic, no hook | released as a beta |

**Ways to use it:**

| | What Atlas does | Assessment |
|---|---|---|
| **M1** | works beside the existing mod: reports which plugins fit, reads medium load orders correctly, never runs A4 with it | **chosen by the user (2027-01-01).** No engine work, and it solves the plugin limit for plugins that fit |
| M2 | continues A4 for plugins that do not fit the medium format | **on hold.** Only if the numbers show a need. It cannot run beside the mod as designed |
| M3 | its own medium support, written from the engine research, without any of the mod's code. One thing it could add: plugins whose IDs all fit already could load as medium **without** being converted | possible, but it repeats work another author maintains. Only if the mod is abandoned or its author wants to work together |

### Option T — Translation layer: keep the engine's 32-bit IDs, change what an index means

The engine keeps seeing 32-bit IDs. Atlas owns a mapping between:
- a **persistent identity**, `(plugin name, local ID)`, which never changes;
- the **runtime FormID** the engine uses.

The 32-bit space has no free full index, so room for plugin 255+ must come from sharing. Three ways were considered:

| Variant | Idea | Verdict |
|---|---|---|
| **T1: index sharing** ("virtual plugins") | Two or more plugins share one runtime index. Atlas gives each a disjoint range of the 24-bit local space, and remaps their file-local IDs into it at load. | **Candidate.** It fits while the combined new-record count of the sharing plugins is below 2^24 (16.7 M). It needs B6 located and translated. Each sharing plugin's records stop living at `index << 24 \| original local`, and that is exactly what E5 code (and the 14 DLLs above) assumes. |
| T2: put full plugins in the light space | Load a full plugin's records under `FE` | Only for plugins with 4,096 records or fewer, which is what converting to ESL already does offline. **Adds nothing** over the existing tooling. |
| T3: use the `FF` space | Put plugin records in the runtime-created space | `FF` belongs to the engine's runtime allocator (B10, UNKNOWN). 34 % of `FF` lookups return null (RL-0017), so the space is live. **Rejected** while B10 is unknown: a collision would be silent. |

### Option X — No engine change (baseline)

Offline tooling (converting to ESL, merging plugins) already reaches the goal for many load orders. The user's own 218 + 733 setup is below the limit.

Any engine-side design has to beat this baseline on risk. It is kept here deliberately, as a valid outcome of A4.

## 4. Proposed direction (for review, not a decision)

**T1 (index sharing), gated on research that is not done yet.** If the gates in §6 can't be met, the outcome of A4 is Option X, documented as such.

### 4.1 Identity

```
PersistentIdentity = (plugin file name, file-local ID resolved to that plugin)   ; never changes
RuntimeFormID      = 32-bit engine value                                         ; unchanged in width
Mapping            = per sharing plugin: (runtime index, local offset, local range)
```

- Only plugins beyond the 254th share an index. Plugins 0–253 keep their documented runtime IDs, so mods that compute `index << 24 | local` for them keep working.
- The assignment must be **deterministic** from the load order, so the same load order always gives the same runtime IDs. A save made with the same load order then refers to the same forms.

### 4.2 Boundaries (each must translate; every row is an open requirement)

| Boundary | What crosses it | Evidence | Needed before approval |
|---|---|---|---|
| **Plugin load (B6, FID-004)** | file-local ID → runtime ID for each record and each reference inside records | record headers: `0x132740`; references: `0x1549F0` and inlined copies; all end in `0x131FA0` (GOG, RL-0031 to RL-0034) | verify in Steam; identify `0x112FB0`, `0x113520`, `0x30C030`, `0xCDE410` |
| **Form lookup (B4, FN-0001)** | runtime ID → form | CONFIRMED function; 14 DLLs and the engine call it on many threads | none for the lookup itself; a translation must be lock-free and well under the measured 37 ns average |
| **Save write/read (B8)** | runtime IDs of every changed form | load located (GOG, RL-0038): `0xCDE9F0` reads two form ID arrays and remaps each plugin ID through the save's plugin table (`0xCDB4D0` → `0xCDE410` → `0x131FA0`); `FF` IDs pass unchanged; the save's plugin list maps save index → file **by name**, 8-bit full / 16-bit light count (`0xCDF6D0`, RL-0039); written from the data handler's arrays in order, IDs written unconverted (`0xCDF570`, `0xCDB3E0`, RL-0041). **T1 must keep sharing plugins out of the full array** (the save's count byte wraps past 255) | a save reader on controlled saves; **no save is modified**: Atlas keeps its mapping in its own co-save, and the `.fos` is never rewritten |
| **F4SE co-save (E1)** | `PLGN` keyed by the 8-bit index byte (the 8-bit `numSavedMods` is legacy only, RL-0043), `ResolveFormId`, `ResolveHandle` | CONFIRMED from source | a compatibility shim at F4SE's resolve functions, or a documented incompatibility for DLLs that persist FormIDs |
| **Papyrus (B9)** | handles carrying 32-bit IDs; `Game.GetFormFromFile(local, name)` | STRONG width; upper bits UNKNOWN | locate `GetFormFromFile`'s native; it must map `(name, local)` through Atlas for sharing plugins |
| **F4SE / CommonLibF4 APIs (E2/E3)** | `GetLoadedModIndex` returns `uint8`; DLLs compute `index << 24 \| local` | CONFIRMED from source | for sharing plugins this gives the wrong form. Needs an Atlas API for DLLs plus a documented list of affected DLLs (start: the 14 from RL-0018) |
| **Runtime IDs (B10)** | `FF` allocator | UNKNOWN | must be shown not to interact with T1 (T1 never uses `FF`) |
| **Caches (B11)** | other maps keyed by FormID | UNKNOWN | FERS/runtime search for other users of the form map |
| **Console / UI** | displayed IDs | UNVERIFIED | display only; documented, not translated |
| **Tools (E4)** | xEdit, LOOT, mod managers, Creation Kit | UNVERIFIED | the COMPATIBILITY.md tests; tools only ever see real plugin files, which T1 doesn't change |

### 4.3 Properties the design must keep

- **No plugin file and no save file is modified.** The mapping lives in memory and in Atlas's own co-save.
- **Fail closed:**
  - If any gate check fails at startup (exe, addresses, signatures, hook sites), Atlas loads nothing past 254 and logs why. The game behaves as without Atlas.
  - A save made with sharing active is detected when loaded without Atlas, or with a different mapping, and the user is warned. Atlas never "repairs" it silently.
- **Thread safety:** the mapping is read on many threads (CONFIRMED). It is built once before any game data loads and is immutable afterwards.
- **Cost budget:** the average lookup is about 37 ns, and the trace's own recording, at 13 ns, was invisible in load times (RL-0019). A translation added to a hot path needs a comparable measured cost.

## 5. Risks

| Risk | Why | Mitigation |
|---|---|---|
| E5 DLLs and scripts that build FormIDs by arithmetic | they bypass any name-based mapping | T1 leaves plugins 0–253 unchanged; affected mods are listed per load order (the trace already lists direct lookup callers) |
| Unlocated translation sites (B6, B11) | one missed site gives wrong forms silently | research gates (§6); diagnostics that compare lookups against the mapping (as the A3 trace counts out-of-range lookups now) |
| Save portability | saves with sharing active depend on Atlas and on the mapping | deterministic mapping; detection and a warning; no save rewriting |
| Ecosystem tools assume 254 (E4) | mod managers may refuse or truncate | COMPATIBILITY.md tests; out of Atlas's control |

## 6. Gates before A4 can be approved

1. **B6 located:** the function(s) that translate file-local IDs at load are found in the in-memory code and documented with evidence.
2. **B8 understood:** the save format's plugin table and FormID storage, from a read-only save reader on controlled saves.
3. **B9:** the `GetFormFromFile` native located.
4. **E1:** the F4SE co-save path reviewed for a shim, or the incompatibility accepted and documented.
5. **B10/B11:** shown not to interact with T1, or located.
6. **Each boundary in §4.2** has evidence at least `located`, and a proposed hook site with a test plan in the format of the A3 proposal.

## 7. Next research steps (in order)

**Update (RL-0023 to RL-0025, GOG static analysis, not yet verified on Steam):**

- B9 located in the GOG file: the `GetFormFromFile` native resolves the file by name, then calls the local → runtime function at `0x131FA0`, then `LookupByID`.
- The local → runtime function uses an 8-bit full index (`TESFile +0x370`) and a 16-bit light index (`+0x372`), selected by the ESL flag (`+0x334` bit 9).
- The 8-bit index is set by `0x1304E0`, whose index argument is a byte.
- `Plugins.txt` is read without a count limit, and the loaded-file arrays have 32-bit counts. So the 254 ceiling is the byte-wide index, which T1 keeps.
- Precombined meshes are named by plugin name plus the 24-bit local ID, so T1's re-packing of local ranges must not change a plugin's own local IDs. That holds: only engine-side IDs are re-packed. Precombines need a check in the T1 test plan.

**Update (RL-0021):** the save's plugin table has an 8-bit full count (255 names at most) and a 16-bit light count. This fits T1: plugins beyond 254 are kept in Atlas's co-save, and the `.fos` is untouched.

**Update (RL-0020):** the GOG 1.10.163.0 exe is readable on disk and matches the Steam game's in-memory code at `LookupByID`, so FERS static analysis of the GOG file can now find the candidates for steps 2–4. Each candidate is then verified in the running Steam game.

1. **Out-of-range callers** (TESTING §4.4 step 9a, AtlasDiagnostics 0.10.7, now running): what the code reaching `F0`/`F6` IDs does. It may be the B6 path, or code that deliberately probes unused indices.
2. **B6 search from the loader side:** with the 0.10.6 reference scan, walk up from those callers to the plugin-loading code. Cross-check by tracing lookups while a single test plugin with a known master list loads.
3. **Save reader (B8):** first step done in 0.10.8: `atlas-inspect savescan`, a layout-free scan for the plugin-name lists in a copy of a save. The documented format page (UESP) could not be fetched from this environment, so no field layout is assumed. The scan output decides the next step.
4. **Papyrus (B9):** locate `GetFormFromFile` through its registered native name (string reference in the in-memory image).

**Update (RL-0042, 2026-12-20):** B6 and B8 are located for Steam: 29 functions, byte-identical to GOG. The concrete T1 mechanism is proposed in **`PROPOSAL_A4_INDEX_SHARING.md`**:
- a dedicated empty slot plugin;
- one conversion hook at `0x131FA0`;
- the index fix after `0x116C20`;
- a save plugin-list hook at `0xCDF570`;
- an append-only identity registry.

**New blocking gate there: G1, the F4SE co-save's 8-bit plugin count.** *(RL-0043: reviewed in source; the count is 16-bit in new co-saves, and G1 is not a blocker with C1. See the proposal.)*

## 8. Decisions (recorded 2026-12-16)

The user accepted all three. The document is still a draft: the gates in §6 stay open.

| Question | Decision |
|---|---|
| Reject W and T2/T3, take T1 as the candidate, with Option X as the fallback outcome? | Accepted, then **reopened by the user** (2026-12-16): the project's aim is a 64-bit identity. See §3.1. The user then chose the Atlas-owned 64-bit identity (T1) **for now**; W can be reopened on the evidence named in §3.1. |
| DLLs computing `index << 24 \| local` will be wrong for plugins beyond 254 under T1, unless they adopt an Atlas API? | **Accepted** |
| Saves made with more than 254 full plugins will need Atlas, with the same load order, to load correctly? | **Accepted** |

**2026-12-20:** the T1 mechanism is in `PROPOSAL_A4_INDEX_SHARING.md`. The user accepted its four decisions: the empty slot plugin, C3 (the save list leaves out sharing plugins), excluding plugins with precombines or previs, and starting stage 0. Stage 0 (a read-only dry run) is in 0.10.14.
