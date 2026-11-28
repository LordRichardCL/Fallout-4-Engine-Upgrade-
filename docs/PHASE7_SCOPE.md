# Phase 7 scope and validation notes

## Included
- **Hook-site analyser** (`FERS.Core.Atlas.HookSiteAnalyzer`, Atlas Research → Hook sites, ⚓ in the Function Explorer):
  - **Entry detours**, 5-byte `JMP rel32` to a trampoline within ±2 GB and 14-byte absolute `JMP`. Each lists the relocated (stolen) instructions with flags:
    - RIP-relative operand (detected exactly, the same way signatures are masked);
    - relative branch or call;
    - indirect branch;
    - control leaving the function.

    Verdicts:
    - *Unsafe* if a taken/jump/switch edge, a direct branch target, or a branch from another function lands inside the patched bytes, or if the function has fewer contiguous bytes than the patch. A fall-through alone is not a hazard.
    - *Possible* if relocated instructions need re-encoding.
    - Otherwise *Recommended*.
  - **Call sites:** `CALL rel32` gives Write5Call (recommended; affects only that caller); tail `JMP rel32` gives Write5Branch (possible); short rel8 branches are unsafe; other encodings mean patching the pointer they read.
  - **Pointer swaps:** vtable slots and data pointers to the function, with the containing block and whether its page is read-only.
  - **Registers:** a heuristic over the entry block up to the first call: argument registers read before written, callee-saved pushes, stack allocation, frame pointer.
  - **Side effects:** globals written, direct and indirect calls, imports, synchronisation imports, no-return.
  - **Report formats:** text, and Markdown (`hook-sites.md` in the findings export).
- **Atlas hook gate:** `atlas::core::EvaluateHook` and `atlas-inspect hookgate`.

## Verified before release
- Ground truth for every verdict path (see RL-0008). `loop_into_prologue` is hand-written assembly, so the branch into the prologue cannot be optimised away.
- Register canonicalisation (`ECX`/`CL` → `RCX`, `R8D` → `R8`, `SIL` → `RSI`, ...) and entry-block argument detection on real compiler output.
- The end-to-end test with real Ghidra on the stripped binary: both detours are unsafe for `loop_into_prologue`, and its call site is recommended.
- **Hook gate:** unit tests for every refusal reason; the seed database is refused entirely; CI runs `hookgate` on the real executable (allowed for a demo verified row; refused for the seed entry).
- **Regression fixed:** import names in outgoing calls (`Outgoing_calls_name_imports`).

## Limits
- Static analysis cannot see branches computed at runtime (jump tables Ghidra did not recover, exception unwinding into a prologue), or other mods' hooks already installed in memory. The signature check at install time covers the latter.
- The register analysis is a heuristic and stops at the first call.
- The WPF tab compiles and is built by CI on Windows, but has not been run interactively by the author.
