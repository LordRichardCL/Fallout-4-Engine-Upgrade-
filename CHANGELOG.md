# Changelog

## 0.10.28: Working alongside the MediumMasters mod (RL-0051)
- **Decided:** Atlas works alongside the MediumMasters mod. A4 (plugins sharing one index) is on hold until the numbers from your load order are in.
- **Fixed for games with the mod installed:** the `File list (G1)` check would have called medium plugins out of order. They are now counted as `Active medium`.
- **Code comparison:** with the mod installed, the 17 functions it patches are marked `(patched by MediumMasters)`, so an expected difference is not read as a problem. The code identity check and the lookup trace do not touch anything the mod patches.
- Still read-only: nothing is hooked, changed or written.

## 0.10.27: Medium plugins (the MediumMasters mod), and two A4 design bugs it showed us (RL-0050)
- **Medium plugins:** a mod brings Starfield's medium format to Fallout 4 1.10.163: up to 256 plugins share index `FD`, with 65,535 records each. Atlas now knows the format. It does not implement it.
  - **New offline command `atlas-inspect medium <Data> <plugins.txt>`:** for every full plugin, whether it fits as it is (only its header would change), needs new IDs, or has too many records.
  - The load-order prediction knows that medium plugins take no full index when `MediumMasters.dll` is installed.
  - The A4 dry run shows the same check for each plugin past the limit, and warns when the mod is installed: A4 and the mod patch the same functions, so they cannot run together.
- **A4 design bug 1:** the game keeps the plugin files' data in one cache, keyed by plugin index. Plugins that share an index would have read each other's data. New planned change C5: sharing plugins stay out of that cache, as light plugins do today.
- **A4 design bug 2:** during play the game finds cells, worldspaces, quests, topics and placed references in their files by local ID. Those records must keep their ID too. **The dry run now applies this, so expect more ID clashes than in 0.10.26.** A new count says how many would go away with two more hooks (L11, L12).
- **Code comparison:** 39 functions (was 34).
- Still read-only: nothing is hooked, changed or written.

## 0.10.26: Extra plugins' records keep their own IDs (decision 5)
- **The A4 dry run now plans with the rule you approved:** a record keeps its own ID in the shared slot when it is free, and only moves when another sharing plugin already has it.
  - Plugins with NPCs, SCOL meshes or interior cells are no longer excluded for having them, only if one of those IDs clashes. The log names the record and both plugins.
  - Plugins with dialogue, and plugins that edit another sharing plugin's references, wait for one hook each (L5, L10). Neither exists yet.
- **Log changes:** `A4 sharing totals (decision 5, RL-0049)` replaces `A4 if records keep their local IDs`. Each plugin line shows `IDs: kept, moved` or the clash. `atlas-inspect a4plan` prints the same.
- **A log from 0.10.25 is still fine:** it holds the same numbers under the older line.
- Still read-only: nothing is hooked, changed or written.

## 0.10.25: Second review against the decomp (RL-0049)
- **A design bug found before any hook exists:** while the world streams in, the game reads plugins through per-thread copies of its file objects. A4's ID change would have missed them, so a sharing plugin's references would have vanished during play while start-up looked fine. The design now follows each copy back to its original.
- **C3 (the save's plugin count) is now a 7-byte change** with known bytes. Correction: we said those bytes were waiting for your next log. They were already in your December logs.
- **C1 is now one redirected call** instead of a hook on a shared function, and works again after a game reset.
- **New packing rule proposed (decision 5):** a record keeps its own local ID in the shared slot when it is free. NPC faces, SCOL meshes and interior cells should then work without extra hooks (not yet tested in game), leaving two extra hooks instead of ten.
- **A4 dry run:**
  - new line `A4 if records keep their local IDs (RL-0049)`, and one per sharing plugin: how many could share under the proposed rule, and every ID clash. The accepted rule and its results are unchanged;
  - fixed: a plugin that could not be read to its end counted as checked. It is now excluded;
  - fixed: records with an unknown master byte now count as the plugin's own, as in the game.
- **Code comparison (`bCompareCode=1`):** 34 functions (was 31), each at its full size, with every byte in the log. Before, some were cut short (54 of 234 bytes).
- **New tool `log_vs_decomp.py`:** checks the code bytes in a log against the decomp. Your December logs agree: all 258 calls in 14 functions go where the decomp says.
- **New `atlas/identity`:** A4's registry and ID translation as plain, tested code. Nothing hooks the game. The tests run it against a model of the engine with 300 plugins, game resets, thread copies and changed load orders.
- **Release:** an older build can no longer replace a newer `latest` zip.

## 0.10.24: Keeping pace with the decomp and the scene (RL-0048)
- **Code identity check (`bCompareCode=1`):** the game's code is now checked against the f4_decomp project's own 16 published hashes of the 1.10.163 code. New line `Code identity check (f4_decomp image_check)`:
  - 15 or more matches: the running code is the code our research describes. No GOG file is needed for this;
  - fewer: each mismatch is logged. It means another build, or a mod that patched that code.
- **New offline command `atlas-inspect a4plan <Data> <plugins.txt> [--limit N]`:** the A4 dry run without starting the game. It reads only plugin files, so it works for any game version, including 1.11.240.
- **New tool `decomp_sync.py`:** checks every address Atlas cites against a newer decomp commit. After the decomp's latest 72 commits, all 94 citations still hold (RL-0048).
- **Docs:**
  - COMPATIBILITY.md: the 1.11.240 build, and the new runtime precombine/previs mods;
  - ROADMAP.md: a "Keeping pace" section;
  - RL-0048, with the scene review and the decision on 1.11.240.
- New tests: the identity check (match, mismatch, unreadable), and the offline plan's text.

## 0.10.23: Test summary log, and two more A4 dry-run measures
- **New `AtlasDiagnostics.summary.log`** next to the full log. It holds only the lines a test report needs: the version and executable, plugin limits, the prediction, File list (G1), every `A4 …` and `Code …` line, warnings, errors and refusals. Send this one instead of filtering the full log. The previous run's copy is kept as `.summary.previous.log`. See TESTING.md §4.5.
- **A4 dry run:**
  - each sharing plugin shows how many of its cell edits are of **Fallout4.esm cells**;
  - a plugin excluded only for precombines in Fallout4.esm cells is flagged as a candidate for sharing (RL-0047 E). It is still excluded until an in-game test shows it works;
  - `A4 dry run done` counts these candidates;
  - new `A4 save plugin list (C3, RL-0047)` line: how many plugin names the save would keep today (8-bit count) and with C3.
- New tests: the summary filter, a Fallout4.esm-cell candidate, an edit of another master's cell that is not a candidate, and the save counts.

## 0.10.22: A4 gates and hook sites from the decomp (RL-0047)
- **Research (RL-0047), from the f4_decomp source:**
  - **Gate G2 passes in the source:** the engine loads records by walking the load order, so sharing plugins would load in order.
  - **C1 moves:** it must run as each plugin gets its index, not after, because BA2 archives are registered at that moment. It is now proposed as a hook on the engine's own index setter.
  - **Gates G4 and G5:** a cost estimate (roughly 20–80 ms per start, unverified) and the hook-site proposal.
  - **C3:** the source confirms the save's 8-bit plugin count. C3 becomes a change to that count only.
  - **Precombines:** plugins that only edit Fallout4.esm cells' precombines may be able to share. This is a candidate needing an in-game test, not applied.
- **Hook-site proposals for C1–C3:** `PROPOSAL_A4_INDEX_SHARING.md` §2.8. The exact bytes are pending your next log.
- **New map:** `docs/atlas/PLUGIN_INDEX_MAP.md` lists every engine function found so far that handles plugin indices, and what A4 does about each.
- **Load-order projection (`atlas-inspect`, prediction check):** each plugin beyond the 254 limit now gets a note saying what the engine does with its wrapped index byte, from the decomp (not yet observed in game):
  - `FE` is read as the light-plugin marker;
  - **`FF` means its records are never loaded;**
  - `00` collides with Fallout4.esm, **and its BA2 archives are not registered;**
  - later bytes collide with earlier plugins.
- **Code comparison (`bCompareCode=1`):** 15 more functions in the default list, so the log carries their bytes from the running game:
  - the load loop and its index test;
  - archive registration;
  - the save plugin list writer and reader;
  - the 10 C4 sites.

## 0.10.21: A4 dry run counts what packing would break (RL-0046)
- **Why:** the decomp audit of gate G3 (RL-0046) found that the engine names some of a plugin's files after each record's own ID in that plugin, and A4's packing changes that ID:
  - FaceGen head meshes and face textures (NPC_);
  - voice files (INFO), whose folder would also become the slot's;
  - SCOL meshes;
  - the block an interior cell is filed under.
  It also found one check that compares a reference's index byte with its plugin's, which two sharing plugins would fail.
- **The A4 dry run now excludes those plugins**, with the reason and the counts:
  - plugins that define NPC_, INFO, SCOL or interior CELL records (new `Named by local ID` field);
  - plugins that edit placed references of another sharing plugin (new `A4 edits references of sharing plugins` line).
- **`A4 dry run done`** now gives the count for each kind of exclusion, and `Would share with C4`: how many could share if the proposed fix C4 existed.
- **C4 is proposed, not implemented:** `PROPOSAL_A4_INDEX_SHARING.md` §2.7 lists its 10 sites, the gates and the test plan.
- **New tool:** `atlas/tools/w-source-census/callers.py` lists an engine function's callers from the f4_decomp source.
- New tests: each new exclusion, an exterior cell that still shares, and a cell without DATA counting as interior.

## 0.10.20: A4 starts sharing at 254 full plugins
- **The A4 dry run now plans sharing from 254 full plugins on, not 255,** so no plugin is ever planned at index `FD` (RL-0045).
  - With exactly 254 full plugins, 252 keep their index, the slot takes `FC`, and two plugins would share: the ones at positions 252 and 253.
  - With 253 or fewer, nothing changes.
- The `A4 dry run` line has a new `Usable` field: 253 with the real limit (`FD kept free`), or the simulated limit. `Free full indices` counts from it.
- Simulated limits (`iA4DryRunLimit` 2–253) are unchanged.

## 0.10.19: Plugin index FD is kept clear (RL-0045)
- **Why:** the engine's previs culling registers its runtime precombined meshes under IDs that start with `FD`, and looks those IDs up directly (found in the f4_decomp source, RL-0045). A full plugin that loads at index `FD` shares that ID space. Today that is the 254th full plugin. The effect in game is not yet verified.
- **New warning:** `WARNING: full plugin at index FD: <name>`, logged with the plugin limits at the main menu. The offline load-order projection (`atlas-inspect`, and the prediction check) names that plugin too.
- **A4 dry run:** the slot plugin never takes `FD`.
  - With the real limit, 252 plugins keep `00`–`FB` and the slot takes `FC`, so one more plugin would share than before. The dry run says so in an `A4 dry run warning` line.
  - An installed `AtlasSlot01.esp` at position 253 or later is planned at `FC` instead, with a warning to move it.
  - Simulated limits below 254 (`iA4DryRunLimit`) never reach `FD` and are unchanged.
- **Research (RL-0045):** the W measurement over the decomp source. `atlas/tools/w-source-census/w_source_census.py` reruns it.

## 0.10.18: Code review fixes
- **The A4 dry run now fails closed on damaged cells.** Before, a cell whose subrecords did not parse cleanly (one running past the end of the record, or stray bytes after the last one) was still counted as "checked", so a precombine marker after the damage could be missed and the plugin wrongly allowed to share. Such a cell now counts as **not readable**, which excludes the plugin. Form IDs in these messages are now hex.
- **AtlasDiagnostics: each startup step is guarded on its own.** An unexpected error in one step (the address probe, the code comparison, the dry run, the loaded-file observation, the lookup test or the trace install) is logged as `Internal error; step skipped`, naming the step, and the other steps still run. Before, the DLL's last-resort handler caught it silently and the rest of that message's work was skipped.
- **`File list (G1)` is only compared when the plugin arrays were read completely.** Otherwise the log says `not compared` instead of reporting a misleading order mismatch.
- **Dry-run read problems are capped at 10 lines per plugin**, followed by a count of the rest.
- **FERS W measurement:**
  - stack-frame operands (`[RSP + …]`, `[RBP + …]`) are no longer counted as object fields. They would otherwise have inflated W-3 (`+0x14`) heavily, and W-1, W-2 and W-5 too;
  - instructions without a hex value are skipped before any pattern is tried, which makes a run much faster;
  - a failed search, or a report that cannot be saved, shows its error in the view;
  - switching profiles cancels a search that is still running, so its result is never shown under the other profile. The same applies to the FormID patterns scan.
- **Offline builds:** `atlas/README.md` explains how to use a local copy of zlib instead of the download.
- New tests: malformed and trailing-byte cells, the file-list gate, and the stack-operand cases.

## 0.10.17: W measurement in one click; F4SE file list order; dry-run timing
- **FERS: Atlas Research → W measurement.** One button runs every instruction search of `docs/atlas/RESEARCH_TASKS_W.md` (W-1, W-2, W-3, W-5, W-6, W-8) over the whole profile in one pass:
  - the number of sites and distinct functions per pattern;
  - the **ID-handler candidates**: functions using 2 or more ID patterns, the likely real form-ID code. Double-click one to open it;
  - **Export report…** saves everything as one `.txt`.

  It only reads the profile.
- **AtlasDiagnostics: `File list (G1)`.** At the main menu Atlas now also reads the engine's list of all plugin files, the order F4SE saves its co-save plugin list in (RL-0043). It logs whether that order matches the plugin arrays, whether full plugins come before light ones, and the light-index values found on full plugins. It is read-only and bounded, and a list that looks wrong is reported, not followed.
- **The A4 dry run reports its own time:** `Took ms` on its last line.
- Unit tests cover the W patterns (including near misses) and the report, the list reader (order, inactive files, a cyclic list, unreadable memory), and the new log lines.

## 0.10.16: Gate G1 reviewed in F4SE's source
- **F4SE's co-save does not wrap at 255 plugins** (RL-0043, from the F4SE 0.6.23 source). New co-saves store the plugin list with a 16-bit count; the 8-bit count only exists in the reader for very old co-saves. Earlier Atlas docs said otherwise; they are corrected.
- **What F4SE does instead:** it files each plugin under its one-byte index, and a later entry with the same byte replaces an earlier one. Past 254 full plugins this already mixes plugins up today. With A4's index change (C1), every sharing plugin is saved under the slot's byte and resolves back to it, so F4SE plugins' saved forms stay correct. C1 is therefore required.
- **One remaining risk:** if the sharing plugin saved last is missing when a save loads, F4SE drops its saved data for all of the slot's forms. They are dropped, never misread into another plugin. Stage 2 tests this explicitly.
- **The A4 dry run's G1 line** now reports this result instead of "open".

## 0.10.15: Dry run checks compressed cells; new cells and overrides counted apart
- **Compressed CELL records are now read.** Atlas includes zlib 1.3.1, fetched by the build at a pinned SHA-256 and linked statically, so the DLL needs nothing extra. The A4 dry run inflates compressed cells and checks them for precombines and previs, instead of reporting them as "not checked".
- **New cells and override cells are counted apart.** For each sharing plugin the log gives:
  - new cells (ones it defines) and override cells (edits of a master's cells), each with its precombine and previs counts;
  - how many compressed cells were checked, and how many cells could not be read.
- **Exclusions say why.** A plugin is still excluded for any precombine or previs data (decision 3). The reason now names which kind of cell triggered it: new cells (their files carry the plugin's name, so they would have to move to the slot's name), override cells only, or cells that could not be read (fail closed). The summary line counts each group.
- Unit tests cover compressed, override-only and corrupt cells.

## 0.10.14: A4 stage 0, the index-sharing dry run (read-only)
- **The A4 proposal's four decisions are recorded:**
  - a dedicated empty slot plugin, `AtlasSlot01.esp`;
  - new saves leave the sharing plugins out of their plugin list;
  - plugins with precombines or previs never share;
  - stage 0 starts now.
- **New AtlasDiagnostics setting `bA4DryRun`** (off by default). With `bA4DryRun=1`, at startup Atlas reads `plugins.txt` and the plugin files and logs what index sharing **would** do past 254 full plugins:
  - which plugins would share the slot, and the index byte each gets **today** (`FD`, `FE`, `FF`, `00`: the collisions);
  - their new and override record counts, and the IDs they would be given, with samples;
  - plugins **excluded** because they carry precombines or previs (CELL `PCMB`/`XCRI`/`VISI`/`RVIS`/`XPRI`), and compressed CELLs that could not be checked;
  - whether everything fits one slot, and the open F4SE co-save question (G1).

  Nothing is hooked, changed or written, and the ID table is not saved anywhere.
- **`iA4DryRunLimit`** simulates a lower limit (2–254), so the plan can be seen on a load order under 254. For example, `200` on 218 plugins makes the last 19 "share". The log marks it SIMULATED.
- The plugin reader can now collect new-record IDs and scan uncompressed CELL subrecords. Unit tests cover the planner, the scan and the setting.

## 0.10.13: Readable right-click menus; correct text in exported columns
- **Right-click menus now use the dark theme.** They have a dark panel background, light text, a green highlight on the hovered item, and a dark separator. Before, the light Windows default menu was nearly unreadable under FERS's light text.
- **Exports now contain the text a column shows.** Columns drawn with a template, such as **Kind** in Cross References ("data read", "call"), were exported as the raw internal record (`XrefEntry { … }`). Each bound text is now evaluated directly.

## 0.10.12: Export button in Cross References
- **Cross References → Export…** saves every reference in the list to a file:
  - **.txt** (tab-separated, the default), or `.md`, `.tsv` or `.csv`;
  - the first line names the target and the counts;
  - columns are Kind, From, In function and Detail.

  The button is enabled once a search has results.
- **The right-click export menu on lists is attached more reliably.** It is now also added at the first right-click, for lists that were never reported as loaded.

## 0.10.11: Steam/GOG code comparison (read-only)
- **Why:** the plugin-loading research (RL-0025 to RL-0035) was done on the GOG `Fallout4.exe`, which FERS can read. The Steam file is encrypted on disk, so a GOG address may only be used for Steam once the Steam code at that address is shown to be identical.
- **New AtlasDiagnostics setting `bCompareCode`** (off by default). With `bCompareCode=1`, at startup Atlas logs a SHA-256 fingerprint and the raw bytes of 16 functions:
  - the ID converters and record readers found with FERS;
  - two controls already known to match Steam.

  It only reads the game's own code: nothing is called, hooked or written. It runs on 1.10.163.0 only. `sCompareCode` replaces the built-in list.
- **New script `Tools/Compare-AtlasCode.ps1`** (in the AtlasDiagnostics download). It hashes the same byte ranges of your GOG `Fallout4.exe` and prints **MATCH** or **DIFFER** for each function. On DIFFER it shows the first differing byte. The script reads both files and writes nothing.
- The SHA-256 code, the range rule and the setting have unit tests. The build checks that the script parses.

## 0.10.10: Export from FERS
- **Every list and table in FERS** now has a right-click menu:
  - **Copy all rows (Markdown)** pastes as a readable table, in chat or in notes;
  - **Copy all rows (TSV, for spreadsheets)**;
  - **Copy selected rows (Markdown)**;
  - **Export all rows…** saves a `.md`, `.tsv` or `.csv` file.

  Rows are exported in the order shown, with the text shown. Lists over 20,000 rows ask before exporting.
- **Engine Systems → Export…** saves the whole view as one Markdown file:
  - a summary table of every subsystem;
  - for each subsystem, up to 200 functions (highest score first, under the current filters), with entry, RVA, level, score and evidence.
- The formatting lives in `FERS.Core/Export` and has unit tests.

## 0.10.9: Over-the-plugin-limit warning (RL-0027)
- **Why:** the GOG decompile of the engine's data loader (RL-0027) shows it gives each full plugin its array position cut to one byte, with no count check. Past 254 full plugins nothing stops the load:
  - the 255th gets `FE` (the light-plugin marker);
  - the 256th gets `FF` (forms created in game);
  - the 257th wraps to `00` and shares form IDs with `Fallout4.esm`.

  Light plugins wrap the same way after 4,096.
- **New, read-only, on the PluginIndexing channel** (on by default), after the loaded files are observed:
  - `Plugin limits | Full: N of 254 | Light: N of 4096`, every session;
  - `WARNING: over the full-plugin limit` (and the same for light plugins), with what it means and what to do;
  - one `Over limit: <plugin>` line per affected plugin, with its position, the form ID slot it actually gets, and what it collides with.
- It uses the same engine read as the existing loaded-file observation (gated by the address database), so nothing new is read and nothing is changed.
- The existing check that flags an index differing from its position caught wrap-around only from the 257th plugin. Positions `FE` and `FF` were missed; they are covered now.

## 0.10.8: Save scan (B8 research) and the A4 decisions recorded
- **`atlas-inspect savescan <copy of a .fos save>`** finds where plugin names sit in a save file without assuming any layout. It looks for names stored as a 16-bit length followed by the text, ending in `.esm`/`.esp`/`.esl`, and reports:
  - each run of consecutive names, with its offset;
  - the 8 bytes in front of each run, and whether the byte or 16-bit value just before it equals the run's length (a candidate count field);
  - the bytes after the last run.
  - It only reads the file it is given. Run it on a copy.
- **`atlas-inspect.exe`** is now in the release zip under `Tools/`, outside `Data`, so it isn't installed into the game.
- **A4:** the user's three decisions are recorded in `DESIGN_A4_IDENTITY_MODEL.md` §8. The save-format gate (§6.2) now has its first tool.

## 0.10.7: The out-of-range form IDs themselves
- For each full plugin index, the trace keeps the first 16 form IDs whose lookup found nothing. This is on the null path only, and it stops once 16 are stored. A new `Lookup trace out-of-range IDs` line lists them for each index above the loaded count.
- RL-0018 showed only the first and latest `F6` IDs (`0xF6000F85` … `0xF6039391`). With 16, the low 24 bits show whether the IDs follow a pattern, for example one plugin's local IDs carrying the wrong top byte. That pattern is a hypothesis to check; nothing about it is confirmed.

## 0.10.6: Out-of-range lookup callers, with their code
- **Why:** RL-0018 found that all 1,005 lookups above the loaded plugin count use indices `F0`/`F6`, and come from two places in `Fallout4.exe`. The exe is encrypted on disk (SteamStub, RL-0011), so those functions can't be read from the file. The decrypted copy in memory can.
- **Every caller is now captured.** For each full plugin index, the trace keeps up to 4 distinct callers of null lookups, with counts. Before, only the first and the latest caller were kept. This adds a few claim-once slots on the null path only (about 7 % of lookups). Each out-of-range index line now ends with `Null callers`.
- **Their code is logged once per session.** For each game-exe caller that looked up an ID above the loaded count, logged at most 8 times, the trace logs:
  - `Lookup caller`: the function it lies in, from `.pdata`, and how it calls the lookup;
  - `Lookup caller code`: the raw bytes of the code fragment that holds the call, and of the function's entry if the fragment is chained. 32 bytes per line, capped at 4 KB per part;
  - `Lookup caller references` / `Lookup caller reference`: the direct `call`/`jmp` sites in the exe that lead to that function, and the function each site is in.
- All of this is read-only and runs at reporting time, not in the hook.
- **`atlas/tools/caller-dump/disasm.py`:** turns the `Lookup caller code` lines into disassembly with `objdump`, for offline analysis.

## 0.10.5: Wall-clock times on F4SE messages
- Every `F4SE message` line now ends with `Clock: MM/DD/YYYY - HH:MM:SS.mmm` (local time, the style of `Papyrus.0.log`). In RL-0018 the extra save-load time fell between Papyrus's "VM is freezing" and "Loading game...", but the Atlas log had no times, so it could not show where `PreLoadGame` and `PostLoadGame` fall in that window. Now the two logs can be lined up.
- Logging only; the hook and its recording are unchanged from 0.10.4.

## 0.10.4: The trace measures its own cost (RL-0018)
- **Why:** in RL-0018 the save load took 214 s with the trace on against 96 s with it off, all before Papyrus reads its save data. The estimated hook cost (about 1 s for 6.2 M lookups) does not explain the gap, and two hook-off loads of the same save already differed by a third. So the trace now measures its cost directly instead of leaving it to inference.
- **The detour reads the CPU time-stamp counter** before and after the original lookup and after the recording. Each thread adds the cycles to its own slot with a plain load and store: no locked instruction and no counter shared between threads. The arguments and the result are still unchanged.
- **New log lines:**
  - `Lookup trace cost` in every summary: time inside the original lookup, time spent recording, recording time per lookup in ns, and the measured clock rate;
  - `Lookup trace save-load cost` after each save load: the lookups made during the load, time in the lookup and in recording, and recording as a percentage of the load;
  - `Lookup ms` and `Recording ms` on each `Lookup trace thread` line.
- Times are summed over threads, so they can exceed wall-clock time when threads overlap. They are calibrated against the Windows performance counter between install and each report, which assumes an invariant time-stamp counter.
- **Reading the result:** if the recording time during the save load is small, the trace's own work is not the cause of the slower loads. A large time inside the lookup would mean the save load spends a lot of time in form lookups, with or without the hook.

## 0.10.3: Light lookups checked against the loaded light count
- The trace summaries now also show light (`FE`) lookups whose 12-bit light index is past the last loaded light plugin: a total, plus the 10 busiest such indices. These come from the existing counters, so the hook itself is unchanged. This adds light-plugin evidence for bottleneck B7.

## 0.10.2: More answers per trace run
- **`Startup timing`** (every run, trace on or off): milliseconds from plugin load to `PostPostLoad`, to `GameDataReady`, and to the main menu. Startup does identical work each time (23.8 M lookups, RL-0017), so comparing on and off measures the hook's cost without depending on which save is loaded.
- **Out-of-range lookups explained:** for each full plugin index above the loaded count, the summary gives the first and latest form ID looked up there and which code asked. RL-0017 counted 1,005 such lookups but not their source.
- **Threads:** calls per thread (up to 128 threads), marking the install thread and the reporting thread.
- **Callers:**
  - each of the top 25 now shows the function it lies in, from the exe's exception directory, following chained entries back to the real start;
  - each also shows how the lookup is reached: a direct call, a call to another function that then reaches it, a call through a pointer, a virtual or table call, or a register call.
- **Hook unchanged.** The hook's recording adds work only on null results (two stores) and a per-thread counter. Still no locks, allocation, I/O or engine calls.

## 0.10.1: Lookup trace reporting, after the first in-game runs (RL-0017)
- **Runs 1–2 (RL-0017):** the trace installed on the real game and stayed intact through about 45 minutes of play: 131.7 million lookups, 11 summaries, a normal quit. The hook is unchanged in this release.
- **Thread fields renamed.** The thread that installs the hook (`PostPostLoad`) turned out not to be the thread that loads game data, so the summary field `Main thread` is now `Install thread`. `Reported on main thread` is replaced by `Reporting thread: <id>`.
- **Every caller outside `Fallout4.exe` is now listed** (`Lookup trace outside caller`), however rarely it calls. Previously only the 25 busiest callers were logged, and all of those were in the game's exe.
- **TESTING §4.4:** Run 4 must load the same save as Run 3, so the load times can be compared.

## 0.10.0: Lookup trace (milestone A3, opt-in)
- **`bTraceLookup=1`** (off by default) installs the first Atlas hook: a read-only trace on `TESForm::LookupByID` (Steam 1.10.163). Each lookup goes to the original function, and the result comes back unchanged. On the way, Atlas counts:
  - the index space: full per index, light `FE` per light index, runtime `FF`;
  - null results, including lookups above the loaded plugin count;
  - main thread vs other threads;
  - the caller's return address, as an RVA in `Fallout4.exe` or a module name for other DLLs.
- **Summaries** are logged at the main menu, after a save loads, and when the game saves. Each summary re-checks that the hook is still in place. `Save load time` is logged with the trace on or off, for the overhead comparison.
- **Gates, all required before any byte is written:**
  - an installer exists (MSVC build);
  - the exe is approved;
  - the address is `verified`;
  - the bytes match the signature, so it refuses if another mod hooked the function first;
  - a reviewed hook site exists (new `AtlasDiagnostics\hooksites\1.10.163.0.tsv`: the 5-byte `mov [rsp+8], rbx`, pinned by the signature);
  - the trampoline is reachable with a `rel32` jump.
- **The patch:** the entry is swapped in one aligned 8-byte compare-exchange, then read back. It is never undone while the game runs. The hook path does no locking, allocation or I/O.
- **Tests:**
  - the planner's exact bytes;
  - each gate refusing with zero writes;
  - the summaries;
  - a Windows test that really patches a stand-in function while 8 threads call it.
- **No other changes:** with `bTraceLookup=1`, `bVerifyLookup` steps aside. In-game procedure: `docs/atlas/TESTING.md` §4.4.

## 0.9.1: TESForm::LookupByID verified (1.10.163 Steam)
- **`TESForm::LookupByID` @ `0x00152C90` is `verified`** for the Steam 1.10.163 exe (`55F57947…`). The opt-in lookup test passed 3 of 3 in two separate game sessions (RL-0015, RL-0016). It is the first verified entry in the address database.
- **`formType` values confirmed:** `0x2D` is `NPC_` and `0x41` is `ACHR`. CommonLibF4 and F4SE agree, and the test observed them in-game. `TESForm::formType` (+0x1A) is now observed.
- **No hook is added.** `verified` lets the hook gate consider the entry, but it allows it only when the bytes at the address match the recorded signature. Tests check that the gate allows the bytes observed in-game and refuses a patched entry, another runtime and the still-`located` data-handler singleton. CI checks it refuses on a non-game exe.
- **Scope of the verification:** main thread, at `GameDataReady`, full-plugin and absent IDs. Not covered: gameplay, other threads, light (`FE`) and runtime-created (`FF`) IDs.

## 0.9.0: Opt-in lookup behaviour test
- **`bVerifyLookup=1`** (off by default; disposable install only). At `GameDataReady`, AtlasDiagnostics calls `TESForm::LookupByID` with `0x00000007`, `0x00000014` and one form ID that cannot exist (the first unused full index). For each object returned it reads `formID` (+0x14) and `formType` (+0x1A), and it logs pass/FAIL per call. This is the evidence needed to mark the address `verified`.
- **Gates, all required before any call:**
  - the address is `located` for this exact runtime;
  - the exe's SHA-256 is approved;
  - the recorded byte signature matches at the address;
  - the build has the guarded caller. That is the MSVC release DLL: each call runs inside a structured-exception guard, and an access violation is contained, logged, and stops the test.
- An `about to call` line is written before each call, so a crash shows exactly which call caused it.
- The CI host test switches the option on and checks that it is refused on a non-game exe, without ever calling.
- Design, risks and test plan: `docs/atlas/PROPOSAL_LOOKUP_VERIFICATION.md`; in-game steps: `docs/atlas/TESTING.md` §4.3.

## 0.8.9: Load-order prediction matches the engine
- **Fix:** an `.esp` with the ESM flag that is listed after non-masters is now predicted where the engine puts it: in the master block, with each group keeping its list order. The first in-game observation (RL-0014: 218 full + 733 light plugins) had 650 mismatches, all caused by 11 such `Dummy_Plugin_*.esp` files. Re-scored under the corrected rule, it has 0 of 951.
- The projection (`atlas-inspect loadorder` and AtlasDiagnostics) now lists plugins in projected load order.

## 0.8.8: Creation Club plugins in the load-order prediction
- The `plugins.txt` prediction now includes the Creation Club plugins listed in `Fallout4.ccc`, in the game folder. They load right after the base game and DLC masters, in file order, when the file exists in `Data`. This follows libloadorder's documented model. Without it, every Creation Club plugin would have appeared as a mismatch. A `Creation Club list` log line shows how many were read. The engine observation still decides whether the model is right.

## 0.8.7: Data-handler singleton located; engine reads tied to the exact executable
- **`TESDataHandler::Singleton` (1.10.163) is `located`** (RL-0013). In the running game the pointer is set at `GameDataReady` to the data handler, which is stored statically in the exe's `.data`. Its plugin arrays read 218 full and 733 light plugins, all consistent, starting with `Fallout4.esm`. The loaded-file observation and the `plugins.txt` comparison therefore run from the next game start.
- **Engine reads need the exact exe.** AtlasDiagnostics reads engine memory only if the running `Fallout4.exe`'s SHA-256 is listed in `addresses\<runtime>.executables.tsv`. Today that is the Steam 1.10.163 exe `55F57947DB9E…`. Another store's or a patched exe with the same version number is refused. The `Executable` log line shows `Approved for engine reads: yes|no`. The read-only probe still runs on any exe.

## 0.8.6: Address probe fix; TESForm::LookupByID located
- **Fix:** the probe marked `TESDataHandler::Singleton` INCONSISTENT because its value pointed into the game's own image instead of the heap. That rule was an unverified assumption. Where the object lives is now logged (`Points to`) but not judged; the loaded-file content checks decide. The probe also logs the image base.
- **The log names the exact executable:** an `Executable` line gives the path and SHA-256 of the running game's exe, read from disk once at load. A probe run is now tied to its FERS profile without any manual step.
- **Probe controls:** the rejected function addresses (`0x003C2F30`, `0x003C2F70`, `0x003C2F90`) are probed the same way and logged as `Address probe control (rejected address)`. If the probe flags addresses already shown to be wrong, its `consistent` verdicts carry more weight. Rejected entries remain unresolvable for every purpose.
- **Signature check in the probe:** `TESForm::LookupByID` now has a byte signature, built from the bytes observed in-game with the rel32 operands wildcarded. The probe checks it at the address. A mismatch (another build, or another mod's detour) turns the verdict INCONSISTENT. The plugin package now ships `AtlasDiagnostics\signatures`.
- **Proposal (not implemented):** `docs/atlas/PROPOSAL_LOOKUP_VERIFICATION.md` covers an opt-in, gated in-game call of `LookupByID` to reach `verified`.
- **`TESForm::LookupByID` (1.10.163) is `located`** (RL-0012). The first in-game probe found an unchained function starting exactly at `0x00152C90` in the running game's exception directory. Nothing calls it yet; hooking still needs `verified`.

## 0.8.5: In-game address probe (AtlasDiagnostics)
- **Why:** the Steam `Fallout4.exe` 1.10.163 carries a SteamStub `.bind` section, so its code is encrypted on disk. The full FERS analysis of it finished, but the export points to analysed ciphertext: only 35,232 call sites for 202,469 functions, and about 306,000 invalid-instruction errors. File-based address verification cannot be trusted for this executable (RL-0011).
- **AtlasDiagnostics address probe (read-only, `bProbeAddresses=1` by default).** The game decrypts itself before F4SE loads plugins, so the probe works from the in-memory image:
  - **functions:** the address must lie in an executable section, and the image's own exception directory (`.pdata`) must list an unchained function that begins exactly there. The first 32 bytes are logged as raw material for a signature.
  - **global pointers:** the address must lie in a writable section. At `GameDataReady` the pointer must be non-null and outside the image. For `TESDataHandler::Singleton`, the object it points to must pass the loaded-file checks, with `Fallout4.esm` first.
  - Each entry gets a verdict (consistent, inconsistent or inconclusive) with its reason and raw facts, logged for review.
- **Nothing changes automatically.** The probe uses a new `Probe` purpose (documented or better) that only collects evidence. The `Read` gate for the loaded-file observation is unchanged. Promotion to `located` stays a reviewed edit of the address database. No expected bytes are assumed anywhere.

## 0.8.4: Resumable export and a lighter analysis option
- **The export (step 2) resumes.**
  - Every 100 functions or 30 seconds it flushes its files and records a checkpoint (`export_checkpoint.txt`).
  - After a stop, a closed FERS or a PC restart, the next run continues after the last checkpoint. It only does this for the same saved analysis, program and options; otherwise it starts the export over.
  - An interrupted-then-resumed export is byte-identical to an uninterrupted one (`tools/verification/export_resume`, in CI on Ghidra 11.4.2 and 12.2).
- **Optional lighter analysis (*Lighter analysis* checkbox, off by default).** Switches off two optional Ghidra analyzers:
  - *Decompiler Parameter ID*: on by default in Ghidra. It decompiles every function during analysis and is the source of the analysis-time `DecompileCallback` warnings.
  - *Create Address Tables*: it appears in the first out-of-memory stack trace seen on Fallout4.exe.

  Functions, calls, cross-references, strings, RTTI vtables and the export are unaffected; parameter lists and signatures are less refined. Full and lighter analyses are tracked separately and never reused for each other. If a future Ghidra renames either analyzer, the run stops instead of silently doing something else.

## 0.8.3: Resumable analysis and progress heartbeat
- **Analysis runs in two Ghidra steps:**
  1. Import and auto-analysis, saved to the Ghidra project.
  2. The FERS export from the saved program, read-only.

  If the export fails or is stopped, the next run reuses the saved analysis (same SHA-256 and same Ghidra installation) and repeats only the export. Use the *Reuse saved Ghidra analysis* option to control this; untick it to analyse from scratch.
- **Heartbeat:** every 5 minutes, a "Ghidra still running" line shows elapsed time, time since Ghidra's last output, and the Java process's memory and CPU use. If Java uses almost no CPU for 15 minutes, a warning says it may be stuck.
- **Closing FERS while Ghidra runs** asks for confirmation and then stops Ghidra, instead of leaving an orphaned java.exe behind. Cancel now kills the process immediately.

## 0.8.2: Ghidra 12 support and memory for Fallout4.exe
- **Fix:** analysis of Fallout4.exe aborted after hours with `java.lang.OutOfMemoryError: Java heap space`. Ghidra's headless launcher defaults to 2 GB.
  - FERS now sets `GHIDRA_HEADLESS_MAXMEM` (read by Ghidra 12.x launchers).
  - New *Java memory (GB)* export option: 0 = auto, which is 60% of RAM between 4 and 32 GB.
  - An older launcher triggers a warning instead.
- **Fix:** on Ghidra 12, the export would have failed after analysis with "Ghidra was not started with PyGhidra. Python is not available".
  - The export and decompile scripts are now Java (`FERS_Export.java`, `FERS_DecompileOne.java`), which every Ghidra version runs with no Python setup.
  - On Ghidra 11.4.2 the output is byte-identical to the Python scripts' for `functions.jsonl` and the CSVs, and the same JSON for the other files. `tools/verification/export_parity` checks this in CI.
- When the export is incomplete, FERS reads `ghidra.log` and names an out-of-memory abort explicitly.
- CI runs the end-to-end Ghidra test on both 11.4.2 and 12.2.

## 0.8.1: Fix Ghidra launch from folders with parentheses
- Fix: analysis failed immediately with "\GhidraScripts was unexpected at this time" (Ghidra exit code 255) when FERS was
  extracted to a folder such as `FERS-win-x64 (1)`. Ghidra's `launch.bat` expands arguments unquoted inside an IF block,
  so `)` (and `! % ^ & | < >`) in any path broke it.
  - FERS now copies the Ghidra scripts to `%LOCALAPPDATA%\FERS\GhidraScripts-<id>` when their folder is affected.
  - Other paths fall back to their 8.3 short name; if none exists, FERS stops with a message naming the folder to rename.
- Regression test runs real cmd.exe with Ghidra 11.4.2's argument-parsing code on Windows CI.

## 0.8.0: Atlas A2 passive diagnostics plugin
- `AtlasDiagnostics.dll` (F4SE 0.6.23, Fallout 4 1.10.163). It is passive: no hooks, no game-memory writes, no save access.
  - Logs the runtime and every F4SE lifecycle message.
  - Reads the engine's loaded-file arrays only when the address database allows `Purpose::Read`, then compares them with the `plugins.txt` projection.
- Atlas.PluginManager observer: a read-only `MemoryReader` with layout sanity checks.
- `f4se-host`: a Windows CI smoke test that loads the real DLL through a fake F4SE.
- Downloads: a rolling `latest` pre-release with `FERS-win-x64.zip` and `AtlasDiagnostics-F4SE.zip`.

## 0.7.0: Phase 7 (hook-site research)
- Hook-site analyser and Atlas Research → Hook sites tab:
  - entry detours (5/14 bytes) with relocation flags and branch-into-patch detection;
  - call-site (Write5Call) and pointer-swap candidates;
  - entry-block register usage and side effects;
  - `hook-sites.md` in the findings export.
- Atlas.Core hook gate (`EvaluateHook`, `atlas-inspect hookgate`): verified address + recorded signature + matching bytes, or refused.
- Fix: outgoing calls to imports now show the import name (e.g. `KERNEL32.DLL::HeapAlloc`) instead of "(no function at target)";
  this also corrects callee names in the Calls tab and the findings export.
- Test target gains `loop_into_prologue` (naked asm, branch into its own first 5 bytes) as ground truth.

## 0.6.0: Phase 6 (Atlas findings export)
- Findings export from research notes: Atlas function records (Markdown + JSON, every rule-10 field), `located` address rows
  (Confirmed only), and signature rows. Hypotheses are records only; nothing is ever exported as `verified`.
- Byte signature generator: exact wildcarding of relocation-sensitive bytes, shortest unique prefix, uniqueness over all function code.
- Atlas: `atlas::core::BytePattern` / `SignatureDatabase` (install-time check), `ReadBytesAtRva`,
  `atlas-inspect signature`, and `atlas/data/signatures/`.
- CI cross-checks a FERS-generated signature with the Atlas C++ checker on the real test executable.

## 0.5.0: Phase 5 (Atlas research support)
- Atlas Research view:
  - verify Atlas address databases against a profile (located / weak / mismatch / not found / skipped), with exact runtime matching;
  - export suggested `located` rows;
  - a FormID / plugin-index pattern finder with per-instruction evidence.
- Memory blocks are kept at import (used to check documented globals).
- Test target gains FormID-encoding functions as ground truth; the fixture is regenerated (all earlier addresses unchanged).
- Project Atlas consolidated into this repository (`atlas/`, `docs/atlas/`, `tools/verification/`, `legacy/aSWMultiplexer/`).
  The legacy plugin's hooks are quarantined behind `ASW_ENABLE_LEGACY_HOOKS` (default off).

## 0.4.0: Phase 4 (cross-references and subsystem discovery)
- Cross References view: references to any address or function (calls, data reads/writes, function pointers, data tables,
  RTTI vtable slots), referenced-string search, imported APIs with call sites.
- Engine Systems view: evidence-based classification into Memory, Archive, Plugin, Papyrus, Rendering, World, Actor and Save,
  with per-function evidence, Strong/Moderate/Inferred levels and editable workspace rules.
- Function Explorer References tab (subsystem evidence, vtable slots, data references).
- Export format 4: data references, pointer sources, vtables, import names. Older databases upgrade in place.

## 0.3.0: Phase 3 (assembly explorer and call graph)
- Assembly Explorer: per-function control-flow graph, annotated listing, profile-wide instruction search (text, regex, byte patterns).
- Call Graph: caller/callee neighbourhood with depth/node limits, and a shortest call-path finder; PNG and DOT export.
- In-house layered graph layout (cycle removal, dummy nodes, crossing reduction, drift-free placement), computed off the UI thread.
- Export format 3 adds basic blocks; format 2 databases keep working without CFGs.
- Profile selector moved to the sidebar and shared by all views; cross-view navigation between explorers.

## 0.2.0: Phase 2 (function database and decompiler viewer)
- New Function Explorer with decompiler, assembly, calls, inspector and notes tabs; full-text pseudocode search;
  cross-navigation with history; on-demand single-function re-decompile.
- New per-build SQLite function database; annotations survive re-import.
- Analysis now runs against a hash-verified read-only copy inside the workspace (the original is never handed to Ghidra).
- Build identification from PE version resource plus a user-registered known-builds catalogue; SteamStub warning.
- Export script v2: RVA-ready addresses, parameters, provenance, call sites (indirect and tail calls), memory blocks;
  `metadata.json` completion marker; optional per-function files; Jython and PyGhidra compatible.
- Solution split into FERS.Core (testable library) and FERS.App (WPF); unit + end-to-end tests; Windows CI.

## 0.1.0: Phase 1
- WPF shell, executable selection with SHA-256, Ghidra headless launch, CSV/JSON/pseudocode/assembly export.
