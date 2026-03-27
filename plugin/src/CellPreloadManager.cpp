// CellPreloadManager.cpp — Implementation of the async cell preload queue.
#include "CellPreloadManager.h"

// ──────────────────────────────────────────────────────────────────────────────
// Engine function signatures that need address-library confirmation.
//
// TODO: Validate each REL::ID against your target SE/AE version.
//       Use IDA + the SKSE address library plugin to cross-reference.
// ──────────────────────────────────────────────────────────────────────────────

namespace {

// BGSCellPreloader singleton pointer.
// SE 1.5.97:  Offset 0x1EE9D30 in SkyrimSE.exe (needs ASLR-independent ID).
// TODO: Replace raw offset with REL::ID once confirmed in address library.
//
// Signature: BGSCellPreloader* BGSCellPreloader::GetSingleton()
// In IDA: search xrefs to "BGSCellPreloader" strings; the singleton is usually
// a global pointer fetched via a trivial getter with no arguments.
using CellPreloader_GetSingleton_t = RE::BGSCellPreloader* (*)();
// REL::Relocation<CellPreloader_GetSingleton_t> CellPreloader_GetSingleton{
//     REL::ID(514139)};  // ← TODO: confirm ID

// ── TESObjectCELL::LoadCell ────────────────────────────────────────────────
// This function sets up a cell for rendering: attaches references, runs
// placement scripts, and increments loadCount.  It is NOT the streaming
// function — it is synchronous and must run on the main thread.
//
// Signature (approximate from RE):
//   void TESObjectCELL::LoadCell(std::uint32_t a_mode)
// a_mode flags: bit 0 = full load, bit 1 = references only, etc.
//
// TODO: Locate in IDA by searching call sites from PlayerCharacter teleport
//       functions, specifically the interior-cell branch.
using TESObjectCELL_LoadCell_t = void (RE::TESObjectCELL::*)(std::uint32_t);
// REL::Relocation<TESObjectCELL_LoadCell_t> TESObjectCELL_LoadCell{
//     REL::ID(XXXXXX)};  // ← TODO: confirm ID

// ── TESObjectCELL::UnloadCell ──────────────────────────────────────────────
// Decrements loadCount and tears down references if count reaches zero.
// Symmetric to LoadCell; must run on main thread.
//
// TODO: Find immediately adjacent to TESObjectCELL::LoadCell in IDA.
using TESObjectCELL_UnloadCell_t = void (RE::TESObjectCELL::*)();
// REL::Relocation<TESObjectCELL_UnloadCell_t> TESObjectCELL_UnloadCell{
//     REL::ID(XXXXXX)};  // ← TODO: confirm ID

// ── TESObjectCELL::IsAttached ──────────────────────────────────────────────
// Checks if the cell is currently in the engine's "attached" (active) cell
// list.  An attached cell has its references live in the scene.
//
// This may already be exposed as RE::TESObjectCELL::GetRuntimeData().cellState
// or a similar field.  Check CommonLibSSE RE/B/BSExtraData.h and
// RE/T/TESObjectCELL.h for the correct field name.
inline bool IsCellAttached(RE::TESObjectCELL* cell) {
    if (!cell) return false;
    // TODO: Check RE::TESObjectCELL in CommonLibSSE for the correct state
    //       field.  It is likely:
    //       cell->IsAttached()  — or —
    //       cell->GetRuntimeData().cellState == RE::CellState::kAttached
    //
    // Temporary stub that always returns false (safe: causes fallback to
    // normal loading screen until the correct field is confirmed).
    return false;
}

// ── Cell reference-count helpers ───────────────────────────────────────────
// Skyrim tracks cell attachment depth via an integer refcount.
// Incrementing keeps the cell alive; decrementing allows GC collection.
//
// TODO: Confirm field name in RE::TESObjectCELL (likely `loadCount` uint32_t).
inline void IncrementCellRefCount(RE::TESObjectCELL* cell) {
    if (!cell) return;
    // Stub. Replace with:  ++cell->loadCount;  or the appropriate accessor.
    // IMPORTANT: must be called on the main thread and with the cell's mutex
    // held (if the engine uses one — confirm via RE).
    logger::trace("IncrementCellRefCount: {} (stub)", cell->GetFormEditorID());
}

inline void DecrementCellRefCount(RE::TESObjectCELL* cell) {
    if (!cell) return;
    // Stub. Replace with:  --cell->loadCount;
    logger::trace("DecrementCellRefCount: {} (stub)", cell->GetFormEditorID());
}

}  // anonymous namespace

// ──────────────────────────────────────────────────────────────────────────────

namespace SkyCell {

// ── Singleton ─────────────────────────────────────────────────────────────────

CellPreloadManager& CellPreloadManager::GetSingleton() noexcept {
    static CellPreloadManager instance;
    return instance;
}

// ── Lifecycle ─────────────────────────────────────────────────────────────────

void CellPreloadManager::Initialize() {
    logger::info("[CellPreloadManager] Initializing (radius={:.0f}u, maxReady={})",
                 preloadRadius, maxReadyCells);
    m_running = true;
    m_paused  = false;
    m_workerThread = std::thread(&CellPreloadManager::WorkerThreadFunc, this);
    logger::info("[CellPreloadManager] Worker thread started.");
}

void CellPreloadManager::OnPreLoadGame() {
    logger::info("[CellPreloadManager] Pre-load-game: pausing worker and flushing queue.");
    m_paused = true;

    // Flush the work queue.
    {
        std::scoped_lock lk(m_workQueueMutex);
        m_workQueue.clear();
    }

    // Mark all tracked entries as Evicted so the main-thread OnFrameUpdate
    // can unload them after the load completes (OnPostLoadGame).
    {
        std::unique_lock lk(m_mutex);
        for (auto& [cell, entry] : m_entries) {
            auto expected = PreloadState::Ready;
            entry.state.compare_exchange_strong(expected, PreloadState::Evicted);
        }
    }

    m_suppressNextLoadingScreen = false;
    m_activeTransitionCell.store(nullptr);
}

void CellPreloadManager::OnPostLoadGame() {
    logger::info("[CellPreloadManager] Post-load-game: clearing state and resuming.");

    // Unload any lingering ready cells on the main thread, then clear entries.
    {
        std::unique_lock lk(m_mutex);
        for (auto& [cell, entry] : m_entries) {
            if (entry.state == PreloadState::Ready ||
                entry.state == PreloadState::Evicted) {
                DoUnloadCell(cell);
            }
        }
        m_entries.clear();
        m_readyOrder.clear();
    }

    m_paused = false;
    m_workQueueCV.notify_one();
    logger::info("[CellPreloadManager] Worker resumed.");
}

void CellPreloadManager::Shutdown() {
    logger::info("[CellPreloadManager] Shutting down.");
    m_running = false;
    m_paused  = false;
    m_workQueueCV.notify_all();

    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }

    // Final cleanup on the calling thread (which should be main thread via
    // DllMain — verify this is safe before shipping; otherwise post a task).
    std::unique_lock lk(m_mutex);
    for (auto& [cell, entry] : m_entries) {
        if (entry.state == PreloadState::Ready) {
            DoUnloadCell(cell);
        }
    }
    m_entries.clear();
    m_readyOrder.clear();
    logger::info("[CellPreloadManager] Shutdown complete.");
}

// ── Public API ─────────────────────────────────────────────────────────────────

void CellPreloadManager::RequestPreload(RE::TESObjectCELL* cell,
                                         RE::ObjectRefHandle sourceDoor) {
    if (!cell) {
        logger::warn("[CellPreloadManager] RequestPreload called with null cell.");
        return;
    }
    if (m_paused || !m_running) return;

    // If the cell is already attached/loaded by the engine (e.g., it's the
    // current cell), there's nothing for us to do.
    if (IsCellAttached(cell)) {
        logger::trace("[CellPreloadManager] {} already attached, skipping.",
                      cell->GetFormEditorID());
        return;
    }

    {
        std::shared_lock slk(m_mutex);
        auto it = m_entries.find(cell);
        if (it != m_entries.end()) {
            auto s = it->second.state.load();
            if (s == PreloadState::Queued  ||
                s == PreloadState::Loading ||
                s == PreloadState::Ready) {
                // Already handled.
                return;
            }
        }
    }

    // Insert/update entry.
    {
        std::unique_lock lk(m_mutex);
        auto& entry     = m_entries[cell];
        entry.cell       = cell;
        entry.state      = PreloadState::Queued;
        entry.queuedAt   = std::chrono::steady_clock::now();
        entry.sourceDoor = sourceDoor;
    }

    // Push to work queue.
    {
        std::scoped_lock lk(m_workQueueMutex);
        // Deduplicate: only push if not already in queue.
        auto qit = std::find(m_workQueue.begin(), m_workQueue.end(), cell);
        if (qit == m_workQueue.end()) {
            m_workQueue.push_back(cell);
        }
    }
    m_workQueueCV.notify_one();

    logger::info("[CellPreloadManager] Queued preload for cell '{}'.",
                 cell->GetFormEditorID());
}

bool CellPreloadManager::IsCellReady(RE::TESObjectCELL* cell) const {
    if (!cell) return false;
    std::shared_lock slk(m_mutex);
    auto it = m_entries.find(cell);
    if (it == m_entries.end()) return false;
    return it->second.state == PreloadState::Ready;
}

PreloadState CellPreloadManager::GetState(RE::TESObjectCELL* cell) const {
    if (!cell) return PreloadState::Idle;
    std::shared_lock slk(m_mutex);
    auto it = m_entries.find(cell);
    return (it != m_entries.end()) ? it->second.state.load() : PreloadState::Idle;
}

bool CellPreloadManager::ShouldSuppressLoadingScreen() const noexcept {
    return m_suppressNextLoadingScreen.load(std::memory_order_acquire);
}

void CellPreloadManager::OnTransitionBegin(RE::TESObjectCELL* targetCell) {
    if (!IsCellReady(targetCell)) {
        // Cell not ready — do not suppress loading screen.
        m_suppressNextLoadingScreen = false;
        logger::info("[CellPreloadManager] Transition to '{}': cell not ready, "
                     "fallback to normal loading screen.",
                     targetCell ? targetCell->GetFormEditorID() : "<null>");
        return;
    }

    logger::info("[CellPreloadManager] Transition to '{}': cell READY — "
                 "suppressing loading screen.",
                 targetCell->GetFormEditorID());
    m_activeTransitionCell.store(targetCell);
    m_suppressNextLoadingScreen.store(true, std::memory_order_release);
}

void CellPreloadManager::OnTransitionEnd() {
    // Clear suppression flag after the transition frame is complete.
    RE::TESObjectCELL* cell = m_activeTransitionCell.exchange(nullptr);
    m_suppressNextLoadingScreen.store(false, std::memory_order_release);

    if (cell) {
        // Remove the cell from our tracking — the engine now owns it fully.
        std::unique_lock lk(m_mutex);
        m_entries.erase(cell);
        auto it = std::find(m_readyOrder.begin(), m_readyOrder.end(), cell);
        if (it != m_readyOrder.end()) m_readyOrder.erase(it);
        logger::info("[CellPreloadManager] Transition complete; '{}' released "
                     "from preload tracking.", cell->GetFormEditorID());
    }
}

// ── Per-frame update ───────────────────────────────────────────────────────────

void CellPreloadManager::OnFrameUpdate() {
    // Called on the MAIN THREAD once per game update tick.
    if (m_paused) return;

    const auto now = std::chrono::steady_clock::now();

    std::unique_lock lk(m_mutex);

    for (auto& [cell, entry] : m_entries) {
        const auto state = entry.state.load();

        // ── Timeout: LOADING too long → FAILED ──────────────────────────
        if (state == PreloadState::Loading) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                now - entry.queuedAt);
            if (elapsed > kLoadingTimeout) {
                logger::warn("[CellPreloadManager] Load timeout for '{}' after {}s.",
                             cell->GetFormEditorID(), elapsed.count());
                entry.state = PreloadState::Failed;
            }
        }

        // ── Timeout: READY too long → EVICTED ───────────────────────────
        if (state == PreloadState::Ready) {
            auto idle = std::chrono::duration_cast<std::chrono::seconds>(
                now - entry.readyAt);
            if (idle > kReadyEvictTimeout) {
                logger::info("[CellPreloadManager] Evicting stale preload '{}' "
                             "(idle {}s).", cell->GetFormEditorID(), idle.count());
                entry.state = PreloadState::Evicted;
            }
        }

        // ── Unload EVICTED cells ─────────────────────────────────────────
        if (state == PreloadState::Evicted) {
            DoUnloadCell(cell);
        }
    }

    // Remove Evicted and Failed entries.
    std::erase_if(m_entries, [](const auto& kv) {
        auto s = kv.second.state.load();
        return s == PreloadState::Evicted || s == PreloadState::Failed;
    });
    std::erase_if(m_readyOrder, [&](RE::TESObjectCELL* c) {
        return m_entries.find(c) == m_entries.end();
    });

    // ── LRU eviction if over capacity ────────────────────────────────────
    while (m_readyOrder.size() > maxReadyCells) {
        EvictLRU();
    }
}

// ── Worker thread ──────────────────────────────────────────────────────────────

void CellPreloadManager::WorkerThreadFunc() {
    logger::info("[CellPreloadManager] Worker thread running (tid={}).",
                 std::this_thread::get_id());

    while (m_running) {
        RE::TESObjectCELL* cellToLoad = nullptr;

        // Block until work is available or we're shutting down.
        {
            std::unique_lock lk(m_workQueueMutex);
            m_workQueueCV.wait(lk, [&] {
                return !m_running || (!m_paused && !m_workQueue.empty());
            });

            if (!m_running) break;
            if (m_paused || m_workQueue.empty()) continue;

            cellToLoad = m_workQueue.front();
            m_workQueue.pop_front();
        }

        if (!cellToLoad) continue;

        // Confirm the entry still wants loading (could have been Evicted
        // between RequestPreload and this pop).
        {
            std::shared_lock slk(m_mutex);
            auto it = m_entries.find(cellToLoad);
            if (it == m_entries.end() ||
                it->second.state != PreloadState::Queued) {
                continue;
            }
        }

        // Transition to LOADING.
        {
            std::unique_lock lk(m_mutex);
            auto it = m_entries.find(cellToLoad);
            if (it != m_entries.end()) {
                it->second.state = PreloadState::Loading;
            } else {
                continue;
            }
        }

        logger::info("[CellPreloadManager] Dispatching main-thread load for '{}'.",
                     cellToLoad->GetFormEditorID());

        // Dispatch the actual cell load to the main thread via SKSE task queue.
        // We capture `cellToLoad` by value (it's a raw pointer — it's safe as
        // long as the form is not unloaded, which is our responsibility).
        auto* taskInterface = SKSE::GetTaskInterface();
        if (!taskInterface) {
            logger::error("[CellPreloadManager] SKSE TaskInterface unavailable!");
            std::unique_lock lk(m_mutex);
            if (auto it = m_entries.find(cellToLoad); it != m_entries.end()) {
                it->second.state = PreloadState::Failed;
            }
            continue;
        }

        taskInterface->AddTask([this, cellToLoad]() {
            // ── Runs on the MAIN THREAD ──────────────────────────────────
            bool success = DoLoadCell(cellToLoad);

            std::unique_lock lk(m_mutex);
            auto it = m_entries.find(cellToLoad);
            if (it == m_entries.end()) return;  // Evicted while loading.

            if (success) {
                it->second.state   = PreloadState::Ready;
                it->second.readyAt = std::chrono::steady_clock::now();
                m_readyOrder.push_back(cellToLoad);
                logger::info("[CellPreloadManager] Cell '{}' is READY.",
                             cellToLoad->GetFormEditorID());
            } else {
                it->second.state = PreloadState::Failed;
                logger::warn("[CellPreloadManager] Cell '{}' load FAILED.",
                             cellToLoad->GetFormEditorID());
            }
        });
    }

    logger::info("[CellPreloadManager] Worker thread exiting.");
}

// ── Internal cell operations (MAIN THREAD) ─────────────────────────────────────

bool CellPreloadManager::DoLoadCell(RE::TESObjectCELL* cell) {
    if (!cell) return false;

    logger::info("[CellPreloadManager] DoLoadCell '{}' (main thread).",
                 cell->GetFormEditorID());

    // Guard: do not double-load.
    if (IsCellAttached(cell)) {
        logger::info("[CellPreloadManager] '{}' already attached, treating as ready.",
                     cell->GetFormEditorID());
        return true;
    }

    // ── Step 1: Increment reference count to keep the form alive ─────────
    IncrementCellRefCount(cell);

    // ── Step 2: Call the engine's cell-load function ──────────────────────
    //
    // TODO: Replace this stub with the real TESObjectCELL::LoadCell call
    //       once the address-library ID is confirmed (see CellPreloadManager.h
    //       §Engine function signatures).
    //
    // Expected call:
    //   (cell->*TESObjectCELL_LoadCell.get())(0x1);
    //
    // Alternatively, if CommonLibSSE exposes a higher-level function:
    //   RE::BGSCellPreloader::GetSingleton()->PreloadCell(cell, ...);
    //
    // Until confirmed, log and return false so the fallback loading screen
    // is used — this is preferable to calling a wrong offset and crashing.

    logger::warn("[CellPreloadManager] DoLoadCell stub: TESObjectCELL::LoadCell "
                 "offset not yet confirmed. Falling back to normal loading screen.");
    DecrementCellRefCount(cell);  // Undo increment since we're not loading.
    return false;

    // ── Step 3 (post-confirmation): Verify the cell is now attached ───────
    //   if (!IsCellAttached(cell)) {
    //       DecrementCellRefCount(cell);
    //       return false;
    //   }
    //   return true;
}

void CellPreloadManager::DoUnloadCell(RE::TESObjectCELL* cell) {
    if (!cell) return;
    logger::info("[CellPreloadManager] DoUnloadCell '{}'.", cell->GetFormEditorID());

    // TODO: Replace stub with:
    //   (cell->*TESObjectCELL_UnloadCell.get())();
    //   DecrementCellRefCount(cell);
    //
    // Stub: just decrement ref count (no-op in current stub implementation).
    DecrementCellRefCount(cell);
}

void CellPreloadManager::EvictLRU() {
    // m_mutex must be held by caller (unique_lock).
    if (m_readyOrder.empty()) return;

    RE::TESObjectCELL* oldest = m_readyOrder.front();
    m_readyOrder.pop_front();

    if (auto it = m_entries.find(oldest); it != m_entries.end()) {
        it->second.state = PreloadState::Evicted;
        DoUnloadCell(oldest);
        m_entries.erase(it);
    }
    logger::info("[CellPreloadManager] LRU eviction complete.");
}

}  // namespace SkyCell
