// Hooks.h — Declarations for all Creation Engine hook structures.
// Each hook is a struct with a static `thunk` (our replacement) and a
// `func` member storing the original function pointer.  The Install()
// free function installs all hooks and must be called exactly once.
#pragma once
#include "PCH.h"

namespace SkyCell::Hooks {

/// Install all engine hooks.  Called from main.cpp after kDataLoaded.
/// Returns false if any hook could not be installed (plugin should disable
/// gracefully rather than crash if this happens).
bool Install();

// ── Individual hook groups (for selective disabling / testing) ────────────────

/// 1) UIMessageQueue — intercepts "LoadingMenu" open to suppress the
///    loading screen when a preloaded cell transition is in progress.
bool InstallLoadingMenuHook();

/// 2) TESObjectDOOR::Activate — captures the door that the player is
///    about to use so we know the target cell and can gate the transition.
bool InstallDoorActivationHook();

/// 3) Main::Update (game loop) — per-frame proximity scan and manager
///    housekeeping.  The scan itself is lightweight (player position check
///    against a precomputed door list); real work happens in CellPreloadManager.
bool InstallGameLoopHook();

}  // namespace SkyCell::Hooks
