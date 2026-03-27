// Hooks.cpp — runtime hooks implemented with CommonLibSSE event sinks.
#include "Hooks.h"
#include "CellPreloadManager.h"

namespace {

inline RE::TESObjectCELL* GetDoorTargetCell(RE::TESObjectREFR* doorRef) {
    if (!doorRef) return nullptr;

    auto* base = doorRef->GetBaseObject();
    if (!base || !base->Is(RE::FormType::Door)) return nullptr;

    auto* linked = doorRef->GetLinkedRef(nullptr);
    if (!linked) return nullptr;

    return linked->GetParentCell();
}

class ActivateSink final : public RE::BSTEventSink<RE::TESActivateEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(
        const RE::TESActivateEvent* evn,
        RE::BSTEventSource<RE::TESActivateEvent>*) override
    {
        if (!evn) return RE::BSEventNotifyControl::kContinue;

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* action = evn->actionRef.get();
        auto* obj    = evn->objectActivated.get();
        if (!player || !action || !obj) return RE::BSEventNotifyControl::kContinue;
        if (action != player) return RE::BSEventNotifyControl::kContinue;

        auto* targetCell = GetDoorTargetCell(obj);
        if (!targetCell) return RE::BSEventNotifyControl::kContinue;

        auto& mgr = SkyCell::CellPreloadManager::GetSingleton();
        mgr.RequestPreload(targetCell, obj->GetHandle());
        mgr.OnTransitionBegin(targetCell);
        return RE::BSEventNotifyControl::kContinue;
    }
};

class MenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(
        const RE::MenuOpenCloseEvent* evn,
        RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
    {
        if (!evn) return RE::BSEventNotifyControl::kContinue;
        if (evn->menuName != RE::LoadingMenu::MENU_NAME) {
            return RE::BSEventNotifyControl::kContinue;
        }

        auto& mgr = SkyCell::CellPreloadManager::GetSingleton();
        if (!evn->opening) {
            mgr.OnTransitionEnd();
            return RE::BSEventNotifyControl::kContinue;
        }

        if (!mgr.ShouldSuppressLoadingScreen()) {
            return RE::BSEventNotifyControl::kContinue;
        }

        if (auto* queue = RE::UIMessageQueue::GetSingleton()) {
            queue->AddMessage(RE::LoadingMenu::MENU_NAME, RE::UI_MESSAGE_TYPE::kHide, nullptr);
            logger::info("[Hooks] Requested LoadingMenu hide for seamless transition.");
        }

        return RE::BSEventNotifyControl::kContinue;
    }
};

ActivateSink g_activateSink;
MenuSink g_menuSink;
std::atomic_bool g_updateThreadRunning{false};
std::thread g_updateThread;

void ScanNearbyDoors() {
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) return;

    auto* currentCell = player->GetParentCell();
    if (!currentCell) return;

    auto& mgr = SkyCell::CellPreloadManager::GetSingleton();
    const float radius = mgr.preloadRadius;
    const auto playerPos = player->GetPosition();

    std::size_t seenDoors = 0;
    constexpr std::size_t kMaxDoorsPerTick = 16;

    currentCell->ForEachReference([&](RE::TESObjectREFR& ref) {
        if (seenDoors >= kMaxDoorsPerTick) {
            return RE::BSContainer::ForEachResult::kStop;
        }

        auto* base = ref.GetBaseObject();
        if (!base || !base->Is(RE::FormType::Door)) {
            return RE::BSContainer::ForEachResult::kContinue;
        }

        ++seenDoors;
        if (playerPos.GetDistance(ref.GetPosition()) > radius) {
            return RE::BSContainer::ForEachResult::kContinue;
        }

        auto* targetCell = GetDoorTargetCell(&ref);
        if (targetCell) {
            mgr.RequestPreload(targetCell, ref.GetHandle());
        }

        return RE::BSContainer::ForEachResult::kContinue;
    });
}

void UpdateThreadLoop() {
    while (g_updateThreadRunning.load(std::memory_order_acquire)) {
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([]() {
                SkyCell::CellPreloadManager::GetSingleton().OnFrameUpdate();
                ScanNearbyDoors();
            });
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

}  // namespace

namespace SkyCell::Hooks {

bool InstallLoadingMenuHook() {
    auto* ui = RE::UI::GetSingleton();
    if (!ui) {
        logger::error("[Hooks] UI singleton unavailable; menu hook not installed.");
        return false;
    }

    ui->AddEventSink<RE::MenuOpenCloseEvent>(&g_menuSink);
    logger::info("[Hooks] MenuOpenClose sink installed.");
    return true;
}

bool InstallDoorActivationHook() {
    auto* src = RE::ScriptEventSourceHolder::GetSingleton();
    if (!src) {
        logger::error("[Hooks] ScriptEventSourceHolder unavailable; activate hook not installed.");
        return false;
    }

    src->AddEventSink<RE::TESActivateEvent>(&g_activateSink);
    logger::info("[Hooks] TESActivateEvent sink installed.");
    return true;
}

bool InstallGameLoopHook() {
    bool expected = false;
    if (!g_updateThreadRunning.compare_exchange_strong(expected, true)) {
        return true;
    }

    g_updateThread = std::thread(UpdateThreadLoop);
    g_updateThread.detach();
    logger::info("[Hooks] Periodic update thread started.");
    return true;
}

bool Install() {
    bool ok = true;
    ok &= InstallLoadingMenuHook();
    ok &= InstallDoorActivationHook();
    ok &= InstallGameLoopHook();

    if (ok) {
        logger::info("[Hooks] Runtime hooks installed.");
    } else {
        logger::warn("[Hooks] Runtime hooks partially installed; some features degraded.");
    }

    return ok;
}

}  // namespace SkyCell::Hooks
