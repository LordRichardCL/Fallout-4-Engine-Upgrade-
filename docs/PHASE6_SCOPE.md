# Phase 6 scope and validation notes

## Included
- **Findings export** (Atlas Research → Findings export), from functions whose research status is *Confirmed*:
  - `atlas-findings.md`: one Atlas function record per function with every rule-10 field:
    - identifier, runtime, address and RVA;
    - Ghidra signature and its provenance, calling convention, parameters with storage, return type;
    - referenced structures (vtable slots, globals with read/write, strings);
    - callers and callees, unresolved indirect calls;
    - verification method, research and address status, confidence, byte signature, tags and notes.
  - `atlas-findings.json`: the same, machine-readable (`format: fers-atlas-findings`, version 1).
  - `addresses-located.tsv`: rows with status `located`, sourced to the profile name and SHA-256.
  - `signatures.tsv`: rows for `atlas/data/signatures/<runtime>.tsv`.
  - *Hypothesis* notes can be included as records only. No output ever says `verified`.
- **Byte signatures:**
  - **Exact masking:** for each address-like literal in an instruction, its rel32, abs64 and abs32 encodings are searched in the instruction bytes, and only matching bytes become `??`.
  - **Length:** the shortest unique prefix in whole instructions, at least 16 bytes and 6 fixed bytes, up to 96 bytes.
  - **Uniqueness:** checked across all analysed function code.
  - A "signature for this function" tool is on the same tab.
- **Atlas C++:** `BytePattern`, `SignatureDatabase::Check` (match / mismatch / no signature / too few bytes / RVA mismatch), `ReadBytesAtRva`, `atlas-inspect signature`.

## Verified before release
- **Masking:** exact for `CALL rel32` (opcode kept, 4 bytes wildcarded) and RIP-relative `LEA` (REX/opcode/ModRM kept, disp32 wildcarded); untouched for plain instructions.
- **Signatures:**
  - unique and matching only at the entry;
  - a short function gets its whole body;
  - the shared prologue `55 48 89 E5` is reported as not unique.
- **Export:** every rule-10 field filled from real data; hypotheses excluded from address rows; rows parse as Atlas rows; signature rows match the function bytes; Markdown and JSON shapes; missing-runtime and nothing-annotated cases.
- **End to end:** Ghidra → FERS signature → `atlas-inspect signature` on the real test executable gives `match`; a one-byte change gives `mismatch`. This runs in CI.

## Not verified
- Signatures on Fallout4.exe-sized code: uniqueness search time on a full index, and how often Bethesda's code needs more than 96 bytes to be unique.
- The WPF tab compiles and is built by CI on Windows, but has not been run interactively by the author.
