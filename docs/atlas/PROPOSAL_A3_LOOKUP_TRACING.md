# A3: read-only tracing hook on `TESForm::LookupByID`

**Status: approved by the user on 2026-12-13 and implemented in 0.10.0. In-game runs (TESTING §4.4) pending.**

- **Implementation:**
  - `DiagnosticsPlugin::InstallLookupTrace` and `ReportLookupTrace` hold the gates and the summaries.
  - `core::PlanEntryHook` with `data/hooksites/1.10.163.0.tsv` computes the bytes to write.
  - `LookupTraceRecorder` holds the counters.
  - `win_trace_host.cpp` does the near allocation, the atomic swap and the detour.
- **Decisions (§7):** approved as written; use a copy of a save; keep the other F4SE plugins enabled and record them.
- **Amendment (0.10.6, RL-0019 follow-up):** on the null path only, up to 4 distinct callers per full index are kept with counts (claim-once compare-exchange, like the caller table). Reporting, outside the hook, logs the in-memory code of each game-exe caller of out-of-range lookups and scans the exe's executable sections for direct call/jmp references to its function (read-only).
- **Amendment (0.10.4, RL-0018):** the detour reads the time-stamp counter three times per call (before and after the original, after recording) and adds the two differences to the calling thread's own slot with a plain load and store. Still no locks, allocation, I/O or engine calls, and no state shared between threads. Reporting adds `Lookup trace cost` and `Lookup trace save-load cost`.
- **Amendment (0.10.2):** the hot path also keeps the first and latest null lookup per full index (only on the null path: two relaxed stores and one compare-exchange) and a 128-slot per-thread table (same claim-once scheme as the callers). It still takes no locks and does no allocation, I/O or engine calls. Reporting adds startup timing, each caller's containing function from `.pdata`, and a decoded call form (read-only).
- **Correction (RL-0017):** the thread captured at `PostPostLoad` is **not** the data-loading thread, so "main thread" below is a wrong label. Since 0.10.1 the log calls it `Install thread` and records which thread each summary runs on.

This would be the first change Atlas makes to game code at runtime. Until now AtlasDiagnostics has only read memory, plus three guarded calls (RL-0015/RL-0016). Everything below is off unless `bTraceLookup=1`. With it off, no byte of the game is written.

## 1. Evidence

| Fact | Kind | Source |
|---|---|---|
| `TESForm::LookupByID` is at RVA `0x00152C90` on Steam 1.10.163 (exe SHA-256 `55F57947…9C36`) | **verified** | RL-0012, RL-0015, RL-0016 |
| It takes one 32-bit form ID in `ECX` and returns the form object or null | **confirmed** (two runs, 3/3 each) | RL-0016 |
| The exception directory lists the function as `0x00152C90`–`0x00152D39`, unchained | confirmed | RL-0012 |
| Entry bytes: `48 89 5C 24 08` `48 89 74 24 18` `57` `48 83 EC 20` `8B F9` `48 8D 0D <rel32>` `E8 <rel32>` `48 8B 1D …` | confirmed (identical in 4 runs) | RL-0012…RL-0016 probe lines |
| Instruction 1 is `mov [rsp+8], rbx`: exactly 5 bytes, with no RIP-relative operand and no branch | confirmed (decoding of the observed bytes: `REX.W 89 /r`, ModRM `5C`, SIB `24`, disp8 `08`) | x86-64 encoding |
| The first RIP-relative instruction is at `+0x11` (`lea rcx, [rip+…]`), well past the 5 patched bytes | confirmed | same bytes |
| `0x00152C90` is 16-byte aligned, so bytes `+0..+7` are one aligned 8-byte word | confirmed | arithmetic |
| The bytes are already decrypted at `PostPostLoad` (SteamStub, RL-0011) | confirmed (probe signature `match` at `PostPostLoad` in every run) | RL-0012…RL-0016 |
| Whether other threads call the function, and how often it is called | **unknown** | that is one thing this hook measures |
| The function's callers | **unknown**: FERS cannot read the encrypted exe (RL-0011) | that is the other main thing this hook measures |

## 2. What the hook answers

| Question | Roadmap / bottleneck | What is recorded |
|---|---|---|
| Who calls the lookup? | R4, FN-0001 "known callers" | each caller's return address, as an RVA (plus the module name if it is not `Fallout4.exe`) |
| Do other DLLs (F4SE plugins) look up forms by hard-coded IDs? | E5 | calls whose caller is in another module, per module |
| Which index spaces reach the lookup, and how often? | B1, B3, B7 | counts per full index (`00`–`FD`), light (`FE`) per light index, and runtime-created (`FF`) |
| How often does a lookup miss? | B6, B11 | null results per index space; lookups with an index above the loaded count |
| Is it called off the main thread? | the "not covered" scope of RL-0016 | counts for calls on the main thread vs other threads |

These are inputs to A4, the identity-model design: which callers would need translation, and whether light and `FF` IDs flow through this function at all.

## 3. Proposed change

### 3.1 Switch and gates

`bTraceLookup=0` (off by default) in `AtlasDiagnostics.ini`. At `PostPostLoad` the installer checks every gate below in order. The first one that fails is logged as `Lookup trace refused | Reason: …`, and nothing is written.

1. `bTraceLookup=1`.
2. MSVC (release) build. Other builds have no installer.
3. The exe's SHA-256 is listed in `1.10.163.0.executables.tsv`.
4. `EvaluateHook` allows `TESForm::LookupByID` on the bytes read **now**. It requires `verified` status for this exact runtime and a full signature match. That signature catches another build, still-encrypted code, and **another mod's existing hook**.
5. **Hook-site record** (new, version-specific data file `atlas/data/hooksites/1.10.163.0.tsv`: `runtime, id, rva, stolen_length, stolen_bytes, note`). For `LookupByID` it holds `5` and `48 89 5C 24 08`, with the note "mov [rsp+8],rbx; position-independent". The installer checks three things:
   - the stolen bytes equal the bytes in memory;
   - the signature covers them with no wildcards;
   - the RVA is 8-byte aligned.

   Nothing about instruction lengths is decided at runtime.
6. A trampoline page can be allocated within ±2 GB of the entry, so a `rel32` jump can reach it.

### 3.2 The patch

1. **Trampoline**, in a newly allocated page near the image. It holds the 5 stolen bytes (`mov [rsp+8], rbx`), then a jump to `entry+5`. The page is never freed.
2. **Detour** (C++, in the DLL):
   ```
   void* Detour(uint32 id, uint64 rdx, uint64 r8, uint64 r9)
   {
       void* result = Trampoline(id, rdx, r8, r9);   // forward all four register arguments unchanged
       Record(id, result != nullptr, _ReturnAddress(), on main thread?);
       return result;                                  // returned unchanged
   }
   ```
   - The arguments and the result pass through untouched. The detour never dereferences `result`.
   - `rdx`/`r8`/`r9` are forwarded in case the function reads more than the one documented argument (see §4).
3. **Entry patch.** The 8 bytes at the entry are replaced in one aligned atomic operation (`InterlockedCompareExchange64`):
   - **new value:** `E9 <rel32 to detour stub>` followed by the original bytes `+5..+7`;
   - **expected value:** exactly the original 8 bytes. If anything changed in between, it refuses.
   - The page protection is restored afterwards, then `FlushInstructionCache` is called.

   An atomic aligned write means another thread fetching the entry sees either the old instruction or the jump, never half of each.
4. **Read-back:** the 8 bytes are read again and must equal the new value. The log records `Lookup trace installed | Entry: 0x00152C90 | Trampoline: 0x… | Patched bytes: E9 …`.
5. **No unpatching at runtime.** Restoring the bytes while a thread could be inside the trampoline is unsafe. To remove the hook, set `bTraceLookup=0` and restart.

### 3.3 Recording (hot path)

`Record` must be cheap and safe on any thread:
- **No locks, no allocation, no I/O, no engine calls.** It does relaxed atomic increments only.
- **Counters:**
  - 254 full-index counters, 4,096 light-index counters, one `FF` counter;
  - a null-result counter for each of those;
  - a counter for "index above loaded count" (the expected misses);
  - main-thread and other-thread counters. The main thread ID is captured at `PostPostLoad`, and `GetCurrentThreadId` reads the TEB.
- **Callers:** a fixed 4,096-slot open-addressing table keyed by return address (insert by compare-and-swap, then a count per slot). If the table fills, an overflow counter rises; nothing blocks or grows.
- There is no structured-exception guard in the detour. Swallowing a fault inside engine code would hide corruption, so a fault crashes the game exactly as it would without the hook.

### 3.4 Reporting (main thread, outside the hot path)

A `Lookup trace summary` block is written at `GameLoaded`, `PostLoadGame` and `PreSaveGame` (a quicksave, F5, produces one on demand). It contains:
- the totals per index space, with nulls;
- the 10 busiest full indices with their plugin names (from the loaded-file observation);
- light and `FF` totals;
- main vs other threads;
- the 25 busiest callers: RVA, count, and the module name from `GetModuleHandleEx(FROM_ADDRESS)` when it is not `Fallout4.exe`;
- the caller-table overflow count;
- **integrity:** the 5 entry bytes are re-read and must still be our jump. If another mod overwrote them, the log says so and states that later counts are incomplete.
- **Load time:** `PreLoadGame` → `PostLoadGame` is measured with `QueryPerformanceCounter` and logged whether the hook is on or off, for the overhead comparison.

## 4. Risks

| Risk | Likelihood | Mitigation |
|---|---|---|
| Patching while another thread executes the entry | low (the form map is empty at `PostPostLoad`) | single aligned 8-byte atomic exchange with an expected-value check; instruction cache flush |
| Another mod already hooks this function (the original aSWMultiplexer plugin hooked the *wrong* address, `0x003C2F90`) | depends on the mod list | gate 4 refuses on any byte change. Atlas never chains onto another hook. List the `Data\F4SE\Plugins` DLLs in the RL entry |
| Another mod hooks it after Atlas | depends on the mod list | integrity check in every summary; counts flagged incomplete |
| The function takes more than one argument | low (prologue saves only `rbx`/`rsi`/`rdi` and moves `ecx`; RL-0016 one-argument calls behaved correctly) | forward `rdx`/`r8`/`r9` unchanged. Stack arguments (a 5th+) would not be forwarded; the prologue gives no sign of any |
| Unwinding through the trampoline | very low | the trampoline runs one `mov` and a jump and cannot fault in practice. The detour has normal compiler unwind data, and from `entry+5` the original's unwind data applies unchanged |
| Overhead: the lookup may run thousands of times a second | unknown, and this is measured | relaxed atomics only; per-index counters spread across cache lines. Load time is compared with the hook on and off (Run 3) |
| Save files | none expected: the hook changes no game data, and results pass through unchanged | saves are backed up anyway (§6); no save is written by Atlas |

## 5. Testing strategy

1. **Unit tests** (Linux/MinGW, `test_core` / `test_f4se`):
   - hook-site TSV parsing and errors;
   - the patch planner, a pure function from bytes, site and addresses to the patch word and the trampoline bytes. It must refuse on: misalignment, stolen-byte mismatch, wildcards over the stolen range, a trampoline out of `rel32` range, and a non-verified entry;
   - the recorder and summary formatting: index-space bucketing (`00`–`FD`, `FE`+light index, `FF`), the above-loaded-count bucket, the caller table and its overflow, main vs other threads;
   - `bTraceLookup=0` and every refusal must leave the bytes untouched.
2. **Windows CI, real patching on a synthetic function:**
   - A Windows-only test writes a small function into an executable page that starts with the same `48 89 5C 24 08` and returns a value derived from `ECX`. It installs the hook through the real installer, then checks that results are unchanged and that the counts equal the calls made.
   - **Race test:** 8 threads call the function continuously while the hook is installed. No crash, no wrong result, and calls made after the install all counted.
   - **Pre-patched entry** (`E9 …` already there): refused, and nothing is written.
3. **CI `f4se-host`:** with `bTraceLookup=1` it must log `Lookup trace refused` (the exe is not approved) and must not log `installed`.
4. **In-game** (TESTING §4, one change at a time, `bVerifyLookup=0`):
   - **Before starting:** back up `Documents\My Games\Fallout4\Saves`. Use a **copy** of a save made for the test, never an original save (TESTING §4 rule 5). Load one save per session.
   - **Run 1:** start, reach the main menu, quit. **Expected:** `installed`, then a `GameLoaded` summary with load-time counts, integrity intact.
   - **Run 2:** load the test save, play about 5 minutes (walk, open the Pip-Boy, enter and leave a building), press F5, then quit. **Expected:** summaries at `PostLoadGame` and `PreSaveGame`, integrity intact, no crash.
   - **Run 3:** Run 2 again with `bTraceLookup=0`. This gives the load time without the hook.
   - **Run 4:** Run 2 again with the hook on, to check that the counts and callers are of the same shape.
5. **Acceptance (A3 criterion for this hook):**
   - Runs 1, 2 and 4 install and finish normally, and integrity stays intact.
   - Every lookup above the loaded count returns null.
   - The load-time difference against Run 3 is recorded. More than +10 % is a finding to explain before any further hook.

   Any failure is recorded as is, in a new RL entry, without changing the test to pass.

## 6. Rollback

- Set `bTraceLookup=0` and restart: nothing is patched.
- Removing `AtlasDiagnostics.dll` removes everything.
- The hook exists only in memory, never on disk. The exe and saves are not modified.

## 7. Decisions needed from the user

1. **Approve** this design (gates, 5-byte entry patch, counters only, install at `PostPostLoad`).
2. **Save for Runs 2–4:** either (a) a copy of an existing save, with the `Saves` folder backed up first (recommended, since the Steam copy will not start); or (b) a new game. A new game runs the Vault 111 intro, so it gives different, less useful traffic.
3. **Mod list during the runs:** keep it as is (more realistic caller data, and other DLLs show up), or disable F4SE plugins other than AtlasDiagnostics (cleaner attribution). Recommended: as is, with the DLL list recorded.

Out of scope here: hooking the load-time FormID translation routine (B6). It is not even `documented` yet and needs its own research and proposal.
