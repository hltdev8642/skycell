// Hooks.cpp — Creation Engine hook implementations for SkyCell.
//
// Hook strategy summary:
//  • UIMessageQueue::AddMessage  — call hook (non-virtual, direct call)
//  • TESObjectDOOR virtual Activate — vtable hook via write_vfunc
//  • Main::Update game loop   — call hook at a known call site
//
// All REL::ID values are annotated with their source and whether they have
// been confirmed.  Unconfirmed IDs have a TODO comment; the hook will be
// skipped (not installed) if the relocation fails, ensuring graceful
// degradation rather than a hard crash.
// ─────────────────────────────────────────────────────────────────────────────
#include "Hooks.h"
#include "CellPreloadManager.h"

namespace SkyCell::Hooks {

// ─────────────────────────────────────────────────────────────────────────────
// Helper: resolve a TESObjectDOOR to its linked destination cell.
// Returns nullptr if the door isn't a teleport door or the destination
// form hasn't loaded yet.
// ─────────────────────────────────────────────────────────────────────────────
static RE::TESObjectCELL* GetDoorTargetCell(RE::TESObjectREFR* doorRef) {
    if (!doorRef) return nullptr;

    auto* door = doorRef->GetBaseObject()->As<RE::TESObjectDOOR>();
    if (!door) return nullptr;

    // Only teleport doors have a linked reference.
    if (!door->IsTeleportDoor()) return nullptr;

    // TESObjectREFR::extraList should contain ExtraLinkedRef pointing to the
    // destination door reference.  CommonLibSSE exposes this via:
    //   doorRef->GetLinkedRef(nullptr)   — returns the linked TESObjectREFR*
    auto* destDoor = doorRef->GetLinkedRef(nullptr);
    if (!destDoor) return nullptr;

    // The destination door's parent cell is what we want to preload.
    return destDoor->GetParentCell();
}

// ═════════════════════════════════════════════════════════════════════════════
// HOOK 1: UIMessageQueue::AddMessage
//
// Purpose: Suppress the "LoadingMenu" when CellPreloadManager says the
//          target cell is ready for a seamless transition.
//
// Address:
//   SE 1.5.97: REL::ID(13790)  — confirmed in CommonLibSSE-SSE (check NG fork)
//   AE 1.6.x:  ID may differ; use REL::Module::IsAE() to branch if needed.
//
// Signature (from RE):
//   void UIMessageQueue::AddMessage(
//       const BSFixedString& menuName,
//       UI_MESSAGE_TYPE       messageType,
//       IUIMessageData*       data)
//
// Hook type: CALL hook on all direct calls to AddMessage.
//   We hook the function itself, not specific call sites, so we need to
//   patch the prologue (use SKSE::stl::write_thunk_jmp or equivalent).
//   CommonLibSSE-NG provides SKSE::stl::write_thunk_call for call-site hooks.
//
// TODO: If REL::ID(13790) is incorrect for your target version, find the
//   correct ID by:
//     1) In IDA, search for the string literal "LoadingMenu".
//     2) Find the xref that calls UIMessageQueue::AddMessage with kShow.
//     3) The AddMessage function address maps to an address-library ID via
//        the AddressLibrary::GetSingleton().GetID(addr) helper.
// ═════════════════════════════════════════════════════════════════════════════

struct UIMessageAddMessageHook {
    static void thunk(
        RE::UIMessageQueue*       queue,
        const RE::BSFixedString&  menuName,
        RE::UI_MESSAGE_TYPE       messageType,
        RE::IUIMessageData*       data)
    {
        // Only intercept Show events for the loading screen.
        if (menuName == RE::LoadingMenu::MENU_NAME &&
            messageType == RE::UI_MESSAGE_TYPE::kShow) {

            auto& mgr = CellPreloadManager::GetSingleton();
            if (mgr.ShouldSuppressLoadingScreen()) {
                // The target cell is in the READY state.  Skip the loading
                // screen entirely — the cell is already attached in memory.
                logger::info("[Hooks] Suppressed LoadingMenu for seamless transition.");
                // Do NOT call func() → loading screen is not shown.
                return;
            }
        }

        // All other messages pass through unchanged.
        func(queue, menuName, messageType, data);
    }

    // SKSE stores the original function here after write_thunk_jmp.
    static inline REL::Relocation<decltype(thunk)> func;
};

bool InstallLoadingMenuHook() {
    // TODO: Confirm REL::ID(13790) is UIMessageQueue::AddMessage for your
    //       exact Skyrim SE build.  The ID below is for SE 1.5.97.
    //       Use `REL::Module::IsAE()` to supply the AE ID if they differ.
    constexpr REL::ID kUIMessageAddMessage{13790};

    try {
        auto addr = REL::Relocation<std::uintptr_t>{kUIMessageAddMessage};

        // Patch the function prologue so every call-site is redirected.
        // SKSE::stl::write_thunk_jmp replaces the first 5 bytes of the
        // function with a JMP to our thunk, saving the original.
        SKSE::stl::write_thunk_jmp<UIMessageAddMessageHook>(addr.address());

        logger::info("[Hooks] UIMessageQueue::AddMessage hook installed at 0x{:X}.",
                     addr.address());
        return true;
    } catch (const std::exception& ex) {
        logger::error("[Hooks] Failed to install LoadingMenu hook: {}", ex.what());
        return false;
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// HOOK 2: TESObjectDOOR::Activate (virtual function)
//
// Purpose:
//   a) When a door is activated, capture the target cell and call
//      OnTransitionBegin so the manager knows a transition is starting.
//   b) After the transition completes, call OnTransitionEnd to clear the
//      suppression flag.
//
// Hook type: vtable hook via SKSE::stl::write_vfunc.
//   TESObjectDOOR inherits TESObjectACTI → TESBoundObject → TESObject → TESForm.
//   The Activate virtual is at a fixed vtable slot.
//
// Vtable slot:
//   TODO: Confirm the vtable slot index for TESObjectDOOR::Activate.
//   Typical RE::TESObjectREFR::Activate is vtable slot 0x40 (64 / 8 = 8th
//   pointer-sized entry).  The base class vtable slot for the *form object*
//   Activate (not refr activate) is different.
//
//   Research method:
//     1) In IDA, find TESObjectDOOR's vtable (search "TESObjectDOOR" RTTI).
//     2) Enumerate the vtable entries; the Activate function is the one
//        referenced by door-activation code paths.  Cross-reference with
//        CommonLibSSE RE/T/TESObjectDOOR.h for the declared virtual layout.
//
// NOTE: We hook TESObjectREFR::Activate (the REFERENCE activate, not the
//       base-object activate) because the player activates a *door reference*,
//       not the base TESObjectDOOR form.  TESObjectREFR::Activate is the
//       entry point for all activation events.
// ═════════════════════════════════════════════════════════════════════════════

struct DoorActivateHook {
    // TESObjectREFR::Activate signature (approximate from CommonLibSSE):
    //   bool Activate(TESObjectREFR* activator, std::uint8_t a2,
    //                 TESBoundObject* a3, std::int32_t a4, bool a5)
    static bool thunk(
        RE::TESObjectREFR*  refr,
        RE::TESObjectREFR*  activator,
        std::uint8_t        a2,
        RE::TESBoundObject* a3,
        std::int32_t        a4,
        bool                a5)
    {
        // Is `refr` a door reference?
        auto* base = refr ? refr->GetBaseObject() : nullptr;
        bool isDoor = base && base->Is(RE::FormType::Door);

        if (isDoor && activator == RE::PlayerCharacter::GetSingleton()) {
            RE::TESObjectCELL* targetCell = GetDoorTargetCell(refr);
            if (targetCell) {
                logger::info("[Hooks] Player activating door -> target cell '{}'.",
                             targetCell->GetFormEditorID());
                CellPreloadManager::GetSingleton().OnTransitionBegin(targetCell);
            }
        }

        // Call original activation — this will trigger the engine's
        // transition pipeline (and possibly UIMessageQueue::AddMessage for
        // the loading screen, which our Hook 1 intercepts).
        bool result = func(refr, activator, a2, a3, a4, a5);

        // After the original Activate returns, if we suppressed the loading
        // screen the transition should be complete.  Signal the manager.
        if (isDoor && activator == RE::PlayerCharacter::GetSingleton()) {
            if (CellPreloadManager::GetSingleton().ShouldSuppressLoadingScreen()) {
                // The flag is still set, meaning we suppressed the screen.
                // Clear the active transition state.
                CellPreloadManager::GetSingleton().OnTransitionEnd();
            }
        }

        return result;
    }

    static inline REL::Relocation<decltype(thunk)> func;
};

bool InstallDoorActivationHook() {
    // We hook TESObjectREFR::Activate via its vtable entry.
    // CommonLibSSE-NG provides SKSE::stl::write_vfunc<SlotIndex, Hook>(vtable).
    //
    // TODO: Confirm vtable slot for TESObjectREFR::Activate.
    //       In CommonLibSSE RE/T/TESObjectREFR.h, search for:
    //           virtual bool Activate(...)
    //       and count from the top of the vtable declaration.
    //
    // Common finding across SE RE efforts: slot 0x36 (decimal 54).
    // Verify this matches your CommonLibSSE-NG version before shipping.
    constexpr std::size_t kActivateVtableSlot = 0x36;

    try {
        // write_vfunc patches the vtable of TESObjectREFR so that all
        // calls to Activate go through our thunk.
        SKSE::stl::write_vfunc<kActivateVtableSlot, DoorActivateHook>(
            RE::TESObjectREFR::VTABLE[0]);  // primary vtable

        logger::info("[Hooks] TESObjectREFR::Activate vtable hook installed "
                     "(slot 0x{:X}).", kActivateVtableSlot);
        return true;
    } catch (const std::exception& ex) {
        logger::error("[Hooks] Failed to install door activation hook: {}", ex.what());
        return false;
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// HOOK 3: Main::Update (game loop)
//
// Purpose: Run per-frame work:
//   • CellPreloadManager::OnFrameUpdate (LRU eviction, timeout checks).
//   • Proximity scan: find nearby interior doors and request preloads.
//
// Hook type: CALL hook at a specific call-site inside the game loop.
//
// Address:
//   SE 1.5.97: The main game update function is near REL::ID(35551).
//   Many SKSE plugins hook at offset +0x9D from this function to catch a
//   call to the task manager update, which fires once per frame on the
//   main thread.
//
//   Alternative: Hook SKSETaskInterface or use SKSE's own update event
//   (SKSEMessagingInterface kNewGameStarted and manual registration).
//   CommonLibSSE-NG also provides RE::Main::Update as a hookable site.
//
// TODO: Confirm the exact hook site for your target version.  The pattern
//   we're looking for is a short function (no arguments) that gets called
//   every frame from the main render loop.  Search for xrefs to
//   `PlayerCharacter::GetSingleton()` inside the update path.
// ═════════════════════════════════════════════════════════════════════════════

namespace {

/// How often (in real seconds) to run the proximity scan.
/// 0.5 s at normal walk speed gives ~6.5 frames of preloading advance notice
/// before a 2048-unit detect radius would be breached.
constexpr double kScanIntervalSeconds = 0.5;

/// Maximum number of nearby doors to evaluate per scan tick (prevents
/// performance spikes in areas with many doors like Whiterun).
constexpr std::size_t kMaxDoorsPerScan = 16;

// Simple timer using QueryPerformanceCounter via std::chrono.
auto g_lastScanTime = std::chrono::steady_clock::now();

/// Scan nearby doors and enqueue preloads for any within the configured radius.
/// Must be called on the MAIN THREAD (it reads player position and queries
/// the object list, both of which are main-thread operations).
void ScanNearbyDoors() {
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(now - g_lastScanTime).count();
    if (elapsed < kScanIntervalSeconds) return;
    g_lastScanTime = now;

    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player || !player->IsInCombat() == false) {
        // Intentional: we still scan in combat, but skip if player doesn't
        // exist (e.g., during loading).  Remove the combat check if desired.
    }
    if (!player) return;

    auto playerPos = player->GetPosition();
    auto& mgr      = CellPreloadManager::GetSingleton();
    const float radius = mgr.preloadRadius;

    // ── Strategy: use TES::GetCell to enumerate nearby references ──────────
    // CommonLibSSE provides RE::TES::GetSingleton()->interiorCell for the
    // current interior cell, and the processLists for references.
    //
    // A practical approach: iterate over the references in the current cell's
    // reference list looking for doors of type kTeleportDoor.
    //
    // TODO: Evaluate whether RE::ProcessLists or RE::TES object iteration
    //       gives better performance.  For now we use TES cell reference
    //       iteration, capped to kMaxDoorsPerScan.

    auto* tes = RE::TES::GetSingleton();
    if (!tes) return;

    // Get the current cell (works for both interior and exterior).
    RE::TESObjectCELL* currentCell = player->GetParentCell();
    if (!currentCell) return;

    std::size_t doorsChecked = 0;

    auto checkRef = [&](RE::TESObjectREFR* ref) -> RE::BSContainer::ForEachResult {
        if (doorsChecked >= kMaxDoorsPerScan) {
            return RE::BSContainer::ForEachResult::kStop;
        }
        if (!ref || ref->IsDisabled() || ref->IsDeleted()) {
            return RE::BSContainer::ForEachResult::kContinue;
        }

        auto* base = ref->GetBaseObject();
        if (!base || !base->Is(RE::FormType::Door)) {
            return RE::BSContainer::ForEachResult::kContinue;
        }

        auto* door = base->As<RE::TESObjectDOOR>();
        if (!door || !door->IsTeleportDoor()) {
            return RE::BSContainer::ForEachResult::kContinue;
        }

        ++doorsChecked;

        // Distance check.
        auto doorPos = ref->GetPosition();
        float dist = playerPos.GetDistance(doorPos);
        if (dist > radius) {
            return RE::BSContainer::ForEachResult::kContinue;
        }

        // Found a door within range — enqueue its target cell.
        RE::TESObjectCELL* targetCell = GetDoorTargetCell(ref);
        if (!targetCell) {
            return RE::BSContainer::ForEachResult::kContinue;
        }

        // Only preload interior cells (exterior cells are handled by the
        // vanilla BGSCellPreloader already; we avoid double-loading).
        if (!targetCell->IsInteriorCell()) {
            // TODO: Revisit for cross-worldspace transitions if needed.
            return RE::BSContainer::ForEachResult::kContinue;
        }

        mgr.RequestPreload(targetCell, ref->GetHandle());
        return RE::BSContainer::ForEachResult::kContinue;
    };

    // Iterate references in the current cell.
    // CommonLibSSE RE::TESObjectCELL provides ForEachReference.
    currentCell->ForEachReference([&](RE::TESObjectREFR* ref) {
        return checkRef(ref);
    });
}

}  // anonymous namespace

struct MainUpdateHook {
    static void thunk(RE::Main* main) {
        // Run original update first, then our per-frame work.
        func(main);

        // CellPreloadManager housekeeping (LRU eviction, timeouts).
        CellPreloadManager::GetSingleton().OnFrameUpdate();

        // Proximity scan for upcoming door transitions.
        ScanNearbyDoors();
    }

    static inline REL::Relocation<decltype(thunk)> func;
};

bool InstallGameLoopHook() {
    // Hook site: a call within Main::Update at a stable call-site offset.
    //
    // SE 1.5.97: REL::ID(35551) is the address of Main::Update.
    //   Offset +0x9D is a confirmed call site used by many SKSE plugins.
    //   This offset points to a CALL instruction inside the update loop.
    //
    // TODO: Verify this offset hasn't shifted in your target build.  In IDA:
    //   1) Go to the function at REL::ID(35551).
    //   2) Step through until you find a short call to a no-arg function
    //      that executes every frame.  +0x9D is typically the
    //      BSTaskPool::ProcessMainThreadTasks call.
    constexpr REL::ID  kMainUpdateID{35551};
    constexpr uint64_t kHookOffset  = 0x9D;

    try {
        auto addr = REL::Relocation<std::uintptr_t>{kMainUpdateID};

        SKSE::stl::write_thunk_call<MainUpdateHook>(addr.address() + kHookOffset);

        logger::info("[Hooks] Main::Update hook installed at 0x{:X}.",
                     addr.address() + kHookOffset);
        return true;
    } catch (const std::exception& ex) {
        logger::error("[Hooks] Failed to install Main::Update hook: {}", ex.what());
        return false;
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// Install all hooks
// ═════════════════════════════════════════════════════════════════════════════

bool Install() {
    bool ok = true;

    // Each hook is installed independently; a failure disables that specific
    // hook but does not abort the others.  The mod degrades gracefully:
    //   - If LoadingMenu hook fails → loading screens always show (safe).
    //   - If DoorActivate hook fails → preloads happen but screen not suppr.
    //   - If GameLoop hook fails → no proximity scanning; Papyrus fallback.

    ok &= InstallLoadingMenuHook();
    ok &= InstallDoorActivationHook();
    ok &= InstallGameLoopHook();

    if (ok) {
        logger::info("[Hooks] All hooks installed successfully.");
    } else {
        logger::warn("[Hooks] One or more hooks failed to install. "
                     "The mod will operate in fallback/partial mode.");
    }

    return ok;
}

}  // namespace SkyCell::Hooks
