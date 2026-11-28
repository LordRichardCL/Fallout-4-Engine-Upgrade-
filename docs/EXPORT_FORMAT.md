# FERS export format, version 4

- Version 4 (Phase 4) adds `data_refs` and `pointer_sources` to every function, `vtables.jsonl`, and `stats.data_refs` / `stats.vtables`.
- Version 3 (Phase 3) added `blocks`.
- Versions 2 and 3 still import, without the newer data.

Written by `GhidraScripts/FERS_Export.py` into `Reports/<profile>/`.

## metadata.json (written last)
Its presence means the export completed. Any stale copy is deleted when an export starts.

| Field | Meaning |
|---|---|
| `format`, `format_version` | `"fers-export"`, `4` |
| `program_name`, `executable_path`, `executable_sha256` | from Ghidra (`executable_sha256` is checked against the profile on import) |
| `image_base` | integer; `RVA = entry - image_base` |
| `language`, `compiler_spec`, `pointer_size`, `ghidra_version` | analysis environment |
| `exported_utc`, `export_seconds`, `options` | run details |
| `stats` | `functions`, `calls`, `indirect_calls`, `blocks`, `data_refs`, `vtables`, `decompile_complete/failed/timeout/skipped` |
| `memory_blocks[]` | `name, start, end, size, read, write, execute, initialized` |

## functions.jsonl
One JSON object per line, one line per non-external function. All addresses are integers (virtual addresses).

| Field | Meaning |
|---|---|
| `entry`, `min`, `max`, `size` | entry point, body range, number of addresses in the body |
| `name`, `full_name` | Ghidra name, and name including namespace |
| `name_source`, `signature_source` | Ghidra `SourceType`: `DEFAULT`, `ANALYSIS`, `IMPORTED`, `USER_DEFINED` |
| `signature`, `calling_convention`, `return_type` | prototype data |
| `parameters[]` | `ordinal, name, type, storage` |
| `section` | memory block containing the entry |
| `is_thunk`, `thunk_target` | thunk flag and the thunked (non-external) function's entry |
| `no_return`, `varargs`, `stack_frame_size`, `refs_to` | flags, frame size, reference count to the entry |
| `calls[]` | `site`, `target` (or `null`), `target_name`, `kind` |
| `asm` | lines of `address_hex \t bytes_hex \t instruction` |
| `blocks[]` | `start`, `end` (last address, inclusive), `succ` = `[[target, kind], …]` within the function; kind is `taken`, `fallthrough`, `jump`, `switch` or `other` (from Ghidra's `BasicBlockModel`) |
| `data_refs[]` | `site`, `target`, `kind` (`string`, `read`, `write`, `data`, `funcptr`) and `value` for strings (≤ 300 chars). Import-table slots and duplicate refs per instruction are skipped |
| `pointer_sources[]` | data addresses (not in any function, not `.pdata`/`.xdata`) that point at this function: vtables, callback and registration tables (≤ 500) |
| `decompile_status` | `complete`, `failed`, `timeout`, `skipped` |
| `decompile_error`, `pseudocode` | decompiler message and C output |

## vtables.jsonl
One object per symbol named `vftable` (MSVC RTTI) or `vtable` (Itanium) in Ghidra: `address`, `class` (the symbol's namespace, e.g. `BSResource::Archive2`),
and `slots` (function entries, read until a non-function pointer, the next label, or 2048 slots).

Call `kind` values:
- `direct`: call with a resolved target.
- `computed`: call through a computed operand that Ghidra resolved.
- `external`: call into an imported (external) function; `target` is Ghidra's EXTERNAL-space address (never matched to real functions) and `target_name` is e.g. `KERNEL32.DLL::HeapAlloc`.
- `indirect`: call with no resolvable target (`target: null`), e.g. virtual dispatch or a function pointer.
- `tailcall`: unconditional jump to another function's entry.
- `indirect_tailcall`: computed jump with no reference (e.g. `JMP RAX`).

`FunctionDatabase.csv` and `FunctionCalls.csv` are compact views of the same data, kept for Phase 1 compatibility.
