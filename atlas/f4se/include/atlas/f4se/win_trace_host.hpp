#pragma once
// Windows-only: the real TraceHost behind the A3 lookup trace (docs/atlas/PROPOSAL_A3_LOOKUP_TRACING.md).
// Owns the detour for TESForm::LookupByID, its recorder and the trampoline pointer. Used by AtlasDiagnostics.dll
// and by test_hook_win (which patches a synthetic function, never the game).

#include "atlas/f4se/diagnostics_plugin.hpp"

namespace atlas::f4se::win
{
    /// The single lookup-trace host of this module.
    [[nodiscard]] TraceHost& LookupTraceHost();
}
