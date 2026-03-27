// PapyrusFunctions.cpp — Native Papyrus bindings for SkyCell.
//
// Script-side usage (in SkyCell_ProximityMonitor.psc):
//   import SkyCell_Native
//   SkyCell_Native.RequestPreload(myDoorRef)
//   bool ready = SkyCell_Native.IsCellReady(myDoorRef)
//   float radius = SkyCell_Native.GetPreloadRadius()
//   SkyCell_Native.SetPreloadRadius(1500.0)
// ─────────────────────────────────────────────────────────────────────────────
#include "PapyrusFunctions.h"
#include "CellPreloadManager.h"

namespace SkyCell::Papyrus {

// The Papyrus script class name these natives are bound to.
// The .psc file must declare:   ScriptName SkyCell_Native
static constexpr auto* kScriptName = "SkyCell_Native";

// ─────────────────────────────────────────────────────────────────────────────
// SkyCell_Native.RequestPreload(ObjectReference akDoorRef) → None
//
// Called from Papyrus when the proximity monitor detects the player is
// within the preload radius of a door.  Resolves the target cell from the
// door's linked reference and enqueues a preload in CellPreloadManager.
// ─────────────────────────────────────────────────────────────────────────────
static void RequestPreload(
    RE::BSScript::IVirtualMachine* vm, RE::VMStackID stackID,
    RE::StaticFunctionTag*,
    RE::TESObjectREFR* doorRef)
{
    // Validate: doorRef must be a valid, non-null reference to a door.
    if (!doorRef) {
        vm->TraceStack("SkyCell_Native.RequestPreload: akDoorRef is None.",
                       stackID, RE::BSScript::Severity::kWarning);
        return;
    }

    auto* base = doorRef->GetBaseObject();
    if (!base || !base->Is(RE::FormType::Door)) {
        vm->TraceStack("SkyCell_Native.RequestPreload: akDoorRef is not a door.",
                       stackID, RE::BSScript::Severity::kWarning);
        return;
    }

    auto* door = base->As<RE::TESObjectDOOR>();
    if (!door || !door->IsTeleportDoor()) {
        // Not a teleport door — nothing to preload.
        return;
    }

    // Resolve the linked destination reference.
    auto* destDoor = doorRef->GetLinkedRef(nullptr);
    if (!destDoor) {
        logger::debug("[PapyrusFunctions] RequestPreload: door '{}' has no linked ref.",
                      doorRef->GetFormEditorID());
        return;
    }

    RE::TESObjectCELL* targetCell = destDoor->GetParentCell();
    if (!targetCell) {
        logger::debug("[PapyrusFunctions] RequestPreload: dest door has no parent cell.");
        return;
    }

    logger::info("[PapyrusFunctions] Papyrus RequestPreload for cell '{}'.",
                 targetCell->GetFormEditorID());

    CellPreloadManager::GetSingleton().RequestPreload(
        targetCell, doorRef->GetHandle());
}

// ─────────────────────────────────────────────────────────────────────────────
// SkyCell_Native.IsCellReady(ObjectReference akDoorRef) → Bool
//
// Returns true if the cell behind akDoorRef is preloaded and ready.
// Papyrus can use this to show/hide a subtle UI indicator.
// ─────────────────────────────────────────────────────────────────────────────
static bool IsCellReady(
    RE::BSScript::IVirtualMachine* vm, RE::VMStackID stackID,
    RE::StaticFunctionTag*,
    RE::TESObjectREFR* doorRef)
{
    if (!doorRef) return false;

    auto* destDoor   = doorRef->GetLinkedRef(nullptr);
    auto* targetCell = destDoor ? destDoor->GetParentCell() : nullptr;
    if (!targetCell) return false;

    return CellPreloadManager::GetSingleton().IsCellReady(targetCell);
}

// ─────────────────────────────────────────────────────────────────────────────
// SkyCell_Native.GetPreloadRadius() → Float
// SkyCell_Native.SetPreloadRadius(Float afRadius) → None
//
// MCM integration: let the Papyrus MCM script read/write the radius at
// runtime without requiring a reload.
// ─────────────────────────────────────────────────────────────────────────────
static float GetPreloadRadius(
    RE::BSScript::IVirtualMachine*, RE::VMStackID,
    RE::StaticFunctionTag*)
{
    return CellPreloadManager::GetSingleton().preloadRadius;
}

static void SetPreloadRadius(
    RE::BSScript::IVirtualMachine* vm, RE::VMStackID stackID,
    RE::StaticFunctionTag*,
    float afRadius)
{
    if (afRadius < 512.0f || afRadius > 8192.0f) {
        vm->TraceStack("SkyCell_Native.SetPreloadRadius: radius out of range [512, 8192].",
                       stackID, RE::BSScript::Severity::kWarning);
        return;
    }
    CellPreloadManager::GetSingleton().preloadRadius = afRadius;
    logger::info("[PapyrusFunctions] Preload radius set to {:.0f} units.", afRadius);
}

// ─────────────────────────────────────────────────────────────────────────────
// SkyCell_Native.GetMaxReadyCells() → Int
// SkyCell_Native.SetMaxReadyCells(Int aiMax) → None
// ─────────────────────────────────────────────────────────────────────────────
static std::int32_t GetMaxReadyCells(
    RE::BSScript::IVirtualMachine*, RE::VMStackID,
    RE::StaticFunctionTag*)
{
    return static_cast<std::int32_t>(
        CellPreloadManager::GetSingleton().maxReadyCells);
}

static void SetMaxReadyCells(
    RE::BSScript::IVirtualMachine* vm, RE::VMStackID stackID,
    RE::StaticFunctionTag*,
    std::int32_t aiMax)
{
    if (aiMax < 1 || aiMax > 10) {
        vm->TraceStack("SkyCell_Native.SetMaxReadyCells: value out of range [1, 10].",
                       stackID, RE::BSScript::Severity::kWarning);
        return;
    }
    CellPreloadManager::GetSingleton().maxReadyCells =
        static_cast<std::size_t>(aiMax);
    logger::info("[PapyrusFunctions] Max ready cells set to {}.", aiMax);
}

// ─────────────────────────────────────────────────────────────────────────────
// SkyCell_Native.GetPreloadState(ObjectReference akDoorRef) → Int
//
// Returns the numeric PreloadState for the door's target cell.
// Papyrus MCM can show a status label with this.
//   0 = Idle, 1 = Queued, 2 = Loading, 3 = Ready, 4 = Failed, 5 = Evicted
// ─────────────────────────────────────────────────────────────────────────────
static std::int32_t GetPreloadState(
    RE::BSScript::IVirtualMachine*, RE::VMStackID,
    RE::StaticFunctionTag*,
    RE::TESObjectREFR* doorRef)
{
    if (!doorRef) return 0;
    auto* destDoor   = doorRef->GetLinkedRef(nullptr);
    auto* targetCell = destDoor ? destDoor->GetParentCell() : nullptr;
    if (!targetCell) return 0;

    return static_cast<std::int32_t>(
        CellPreloadManager::GetSingleton().GetState(targetCell));
}

// ─────────────────────────────────────────────────────────────────────────────
// Registration
// ─────────────────────────────────────────────────────────────────────────────

bool RegisterFunctions(RE::BSScript::IVirtualMachine* vm) {
    if (!vm) {
        logger::error("[PapyrusFunctions] Null VM — cannot register functions.");
        return false;
    }

#define REGISTER(func)                                              \
    vm->RegisterFunction(#func, kScriptName, func)

    REGISTER(RequestPreload);
    REGISTER(IsCellReady);
    REGISTER(GetPreloadRadius);
    REGISTER(SetPreloadRadius);
    REGISTER(GetMaxReadyCells);
    REGISTER(SetMaxReadyCells);
    REGISTER(GetPreloadState);

#undef REGISTER

    logger::info("[PapyrusFunctions] Registered {} native functions under '{}'.",
                 7, kScriptName);
    return true;
}

}  // namespace SkyCell::Papyrus
