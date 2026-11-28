# Phase 5 scope and validation notes

## Included
- **Atlas address verification:** reads the Atlas TSV format (same columns as `atlas::core::AddressDatabase`) and checks every entry against the selected profile.
  - **Exact runtime match:** `1.10.163` equals `1.10.163.0`; anything else is skipped. Rejected entries are never checked.
  - **Functions:** an entry at the RVA, plus cues (distinct callers, references to the entry, pointers from data/vtables/code) and Ghidra's signature shape for comparison with the documented one.
  - **Globals/data/vtables:** must not be code, must lie in a memory block, and need references from functions.
  - **Outcomes:** located / weak / mismatch / not found / skipped.
  - **Suggested rows:** only documented entries that are *located* get a row with status `located`; the source records the profile name and SHA-256. Nothing is applied to the Atlas database automatically, and nothing is ever suggested as `verified`.
- **FormID / plugin-index pattern finder:** 11 weighted instruction categories derived from the documented FormID model and the documented `TESFile`/`TESDataHandler` offsets. Each category counts once per function, results are ranked, and every hit is listed.
- **Atlas Research view;** Assembly Explorer navigation to a specific instruction.

## Verified before release
- The address verifier against a real Ghidra export of `tests/TestTarget`:
  - located function with callers;
  - virtual method located only by its vtable pointer;
  - mid-function mismatch;
  - not found;
  - global with read and write references located in `.bss`;
  - global pointing into code is a mismatch;
  - out-of-block address;
  - runtime mismatch and rejected entries are skipped;
  - verified entries get no suggestion;
  - the repository seed file parses.
- The pattern finder on two ground-truth functions (`make_form_id`, `plugin_index_of`) compiled from C. Exact scores 9 and 4 with the expected categories; the other 8 functions in the fixture are not reported; near-miss instructions do not match.
- The end-to-end test with real Ghidra on the stripped binary: a documented address is located, and `make_form_id` ranks first by address alone.

## Not verified
- Fallout4.exe itself has not been scanned by the author: expect many false positives from generic categories (shifts by 24 also pack colours). Raise *Min score* and start from the highest-weight categories.
- The WPF view compiles and is built by CI on Windows but has not been run interactively by the author.
