#pragma once
// ============================================================================
// QUARANTINE: legacy runtime hooks are disabled by default.
//
// The hooks in Plugin.cpp (InstallRedirectionHooks) and runtime_hooks.cpp patch game code at
// addresses that are NOT verified for Fallout 4 1.10.163, using a 5-byte CALL trampoline that
// returns into the middle of the target function. See docs/atlas/REPOSITORY_ASSESSMENT.md
// (findings H1-H5) and atlas/data/addresses/1.10.163.0.tsv (entries marked 'rejected').
//
// With ASW_ENABLE_LEGACY_HOOKS == 0 (the default) no game memory is written: the plugin loads,
// reads its configuration and logs, but installs nothing.
//
// Do NOT enable this in any build given to users. It exists only so the original behaviour can be
// reproduced deliberately, on a disposable test installation, for research.
// Enable only by passing /DASW_ENABLE_LEGACY_HOOKS=1 on the compiler command line.
// ============================================================================
#ifndef ASW_ENABLE_LEGACY_HOOKS
#define ASW_ENABLE_LEGACY_HOOKS 0
#endif

#if ASW_ENABLE_LEGACY_HOOKS
#pragma message("WARNING: aSWMultiplexer legacy hooks ENABLED - unverified addresses will be patched at game start. Research builds only.")
#endif
