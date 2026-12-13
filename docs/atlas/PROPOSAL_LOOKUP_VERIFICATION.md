# In-game behaviour check of `TESForm::LookupByID` (to reach `verified`)

**Status: approved by the user on 2026-12-13 and implemented in 0.9.0** (`DiagnosticsPlugin::VerifyLookup`;
`GuardedLookupCaller` in `dll_main.cpp`). It is off unless `bVerifyLookup=1`. It is the first and only place where
Atlas *calls* engine code; everywhere else, AtlasDiagnostics only reads memory.

## 1. Evidence so far

| Fact | Kind | Source |
|---|---|---|
| F4SE 0.6.23 declares `TESForm* LookupFormByID(UInt32)` at RVA `0x00152C90` for 1.10.163 | documented | F4SE `GameForms.cpp:4` |
| In the running Steam 1.10.163 game, the exception directory lists an unchained function `0x00152C90`–`0x00152D39` in `.text` | **confirmed** | RL-0012 probe |
| Its first instructions take one 32-bit argument (`mov edi, ecx`), then a `lea rcx`, a call and a global pointer load | confirmed (bytes); the meaning is a hypothesis | RL-0012 |
| The entry bytes are recorded as a signature, with the rel32 operands wildcarded | confirmed | `atlas/data/signatures/1.10.163.0.tsv` |
| `TESForm` layout: `formID` is a `uint32` at `+0x14`, `formType` a `uint8` at `+0x1A` | documented, **not yet observed** | `STRUCTURE_DATABASE.md` (CommonLibF4 `TESForms.h:766-768`) |

Status: **located**. TESTING §3 needs a runtime observation of arguments and results before `verified`.

## 2. Proposed change

A new, **opt-in** step in AtlasDiagnostics. It is controlled by `bVerifyLookup=0` (off by default) in `AtlasDiagnostics.ini`, so a normal install never calls anything.

1. **When:** once, at `GameDataReady(true)`. F4SE dispatches this on the game's main thread after all plugins are loaded and the form map is built. The game is not inside a lookup at that moment.
2. **Gates (all must pass, or the step logs the refusal and stops):**
   - `Resolve("TESForm::LookupByID", Purpose::Call)` returns an address, so the entry is located or better for this exact runtime;
   - the `Executable` SHA-256 equals the profile's;
   - the recorded signature matches at the address, immediately before the call. This catches other builds and detours by other mods.
3. **Calls:** at most three, each with a fixed argument:
   - `0x00000007`: expected to be the player's base actor, form type `NPC_`;
   - `0x00000014`: expected to be the player reference;
   - one form ID expected **not** to exist, which must return null. The value is chosen offline: it must be absent from `Fallout4.esm` and outside every load-order slot in use. The plugin checks it against the loaded-file count before calling.

   The expected identities of `0x7` and `0x14` are **strong hypotheses** from Bethesda's conventions. The check reads the returned object; it does not assume.
4. **Checking each result:** reads only, through the existing fault-free `MemoryReader`:
   - the pointer is null or readable;
   - `formID` at `+0x14` equals the argument;
   - `formType` at `+0x1A` is logged.

   Nothing is written, and the pointer is never used for anything else.
5. **Logging:**
   - `About to call` is written and flushed **before** each call, so a crash pinpoints which call caused it;
   - after each call, a result line with the pointer, the `formID` read back and the `formType`.
6. **Fault containment:** the call is made inside a structured-exception guard in the Windows shell (an MSVC `__try`/`__except` around the single call). An access violation is logged as `call faulted` and the step stops; the game keeps running if it can. The guard is a safety net, not a substitute for the gates.

## 3. Risks

| Risk | Mitigation |
|---|---|
| Wrong function or a different build: the call jumps into unrelated code | Gates 2–3 (SHA-256 and signature). Off by default; disposable install only |
| Deadlock on the form-map lock | It is called once, outside any lookup, on the main thread. The lock is a read lock (hypothesis), and the `About to call` line identifies a hang |
| Documented `TESForm` offsets wrong | Only reads, through `ReadProcessMemory`. A wrong offset gives a `formID` mismatch, which is a research result, not a crash |
| Side effects inside the engine | A lookup is not expected to modify state. Any unexpected effect is confined to a disposable install, and no save is written during the test |

## 4. Testing strategy

1. **Unit tests**, with a fake lookup function and fake form objects: gate refusals (no `located` entry, wrong SHA-256, signature mismatch); the result checks (match, `formID` mismatch, null, unreadable pointer); and that `bVerifyLookup=0` makes no call at all.
2. **CI:** `f4se-host` loads the DLL with `bVerifyLookup=1`. It must refuse, because the host is not Fallout4.exe and the SHA-256 and signature gates fail, and it must make no call.
3. **In-game, on the disposable install** (TESTING §4.3). The calls happen once, at `GameDataReady`, before the main menu, so neither run needs a save.
   - **Run A:** start, reach the main menu, quit.
   - **Run B:** the same again, to check the result repeats.
   - **Expected:** `0x7` and `0x14` return objects whose `formID` reads back equal, and the absent ID returns null, in both runs.
4. **Promotion:** if both runs pass, `TESForm::LookupByID` → `verified`, recorded in a new RL entry. That also completes the `TESForm` `formID`/`formType` offsets as observed. Any other outcome is recorded as is, and the status stays `located`.

## 5. Decision

- **Approved as described (2026-12-13).** The user is setting up a disposable copy of the game.
- **Implementation detail:** the absent form ID is `(number of loaded full plugins) << 24 | 0x000001`, the first full index that no loaded plugin uses. It is taken from the complete loaded-file observation of the same run. Without a complete observation, that call is skipped and the skip is logged.
- **Builds:** only the MSVC build (the released DLL) has the guarded caller. Other builds log `Lookup test refused | Reason: this build has no guarded caller`.
