# Phase 3 scope and validation notes

## Included
- **Export format 3**: basic blocks with intra-function successor edges (Ghidra `BasicBlockModel`). Format 2 still imports.
- **Assembly Explorer**:
  - control-flow graph with edge kinds, back edges, entry and return markers, zoom/pan, PNG and DOT export;
  - annotated listing (block headers, predecessors/successors, call-target names, unresolved indirect calls), double-click navigation;
  - profile-wide instruction search: text, regex, and byte patterns with `??` wildcards across consecutive instructions.
- **Call Graph**: caller/callee neighbourhood (depth and node limits, truncation flags, indirect-call counts) and a shortest
  call-path finder between two functions, with PNG and DOT export.
- **Layout engine** (in FERS.Core, no external dependency): Sugiyama-style layered layout with cycle removal, dummy nodes,
  barycenter crossing reduction and drift-free coordinate assignment (isotonic regression via pool-adjacent-violators).
  It runs off the UI thread.
- Shared sidebar profile selection and cross-view navigation (Function Explorer ⇄ Assembly Explorer ⇄ Call Graph).

## Verified before release
- Export script v3 ran in Ghidra 11.4.2 under Jython and PyGhidra (Python 3.13) with byte-identical output.
- The CFG of `archive_checksum` in the test target matches the code: entry test, loop setup, a self-looping body, two exits.
- The end-to-end test against real Ghidra covers blocks, call paths and instruction search on a stripped binary.
- Layouts of real CFGs and call graphs were rendered and inspected visually.
- Layout performance: a 500-block CFG lays out in ~0.2 s, a 600-node graph in ~1.4 s (worst case, random edges).
- A compiler-shaped 100-block CFG is about 2,800 px wide. The first implementation drifted to about 18,000 px; a regression test guards this.

## Not verified
- As in Phase 2, the WPF interface compiles and is built by CI on Windows but has not been run interactively by the author.
- No Fallout4.exe analysis has been run by the author. Graph sizes on real engine functions are unknown until you try them.

## Known limitations
- Call graphs and paths use resolved direct calls only. Virtual calls are counted per node, not drawn.
- The graph view caps CFGs at 500 blocks and call graphs at 600 nodes. Use DOT export plus Graphviz for anything larger.
- Byte patterns match within runs of address-contiguous instructions of one function, not across function boundaries or data.
