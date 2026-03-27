// CellPreloadManager.h — Async cell preload queue and state machine
// Manages preloading of interior (and remote exterior) cells before the player
// reaches a transition point so that the loading screen can be suppressed.
#pragma once
#include "PCH.h"

namespace SkyCell {

// ── Constants ──────────────────────────────────────────────────────────────────

/// Maximum number of interior cells held in the preloaded-ready state at once.
/// Each interior cell may consume 50-200 MB of geometry + textures; tune this
/// based on user system RAM. Exposed to MCM via SkyCell_Config INI.
inline constexpr std::size_t kMaxReadyCells = 3;

/// Radius in game units within which a nearby door triggers a preload request.
/// 2048 units ≈ ~37 metres. At normal walk speed (~150 u/s) this gives ~13 s
/// of advance notice. Exposed to MCM.
inline constexpr float kDefaultPreloadRadius = 2048.0f;

/// After this many milliseconds a READY cell that the player hasn't entered
/// is evicted to free memory. Default 120 s.
inline constexpr std::chrono::seconds kReadyEvictTimeout{120};

/// If a cell has been LOADING for longer than this, we mark it FAILED to
/// unblock the normal loading screen fallback.
inline constexpr std::chrono::seconds kLoadingTimeout{30};

// ── PreloadState ───────────────────────────────────────────────────────────────

enum class PreloadState : std::uint8_t {
    Idle,      // Not tracked by the manager.
    Queued,    // Enqueued; worker hasn't started yet.
    Loading,   // Main-thread cell-load work dispatched / in progress.
    Ready,     // Cell is fully attached; loading screen can be suppressed.
    Failed,    // Load failed or timed out; fallback to normal loading screen.
    Evicted,   // Was Ready but evicted from memory by LRU; re-request needed.
};

// ── PreloadEntry ───────────────────────────────────────────────────────────────

struct PreloadEntry {
    RE::TESObjectCELL*                   cell{nullptr};
    std::atomic<PreloadState>            state{PreloadState::Idle};
    std::chrono::steady_clock::time_point queuedAt{};
    std::chrono::steady_clock::time_point readyAt{};
    /// Handle of the source door reference that triggered this preload.
    /// Used during the actual transition to confirm we teleport to the
    /// correct destination door.
    RE::ObjectRefHandle                  sourceDoor{};
};

// ── CellPreloadManager ─────────────────────────────────────────────────────────

/// Singleton that owns the preload queue and drives cell-load scheduling.
///
/// Thread model:
///   - A single worker thread owns the queue pop + state transitions.
///   - All actual TESObjectCELL manipulation is dispatched back to the
///     main thread via SKSE::GetTaskInterface() because the Creation Engine
///     is not thread-safe for game-logic operations.
///   - The worker thread may safely do file-I/O warm-up and scheduling
///     without touching engine objects.
class CellPreloadManager {
public:
    // ── Singleton access ────────────────────────────────────────────────────
    [[nodiscard]] static CellPreloadManager& GetSingleton() noexcept;

    // Prevent copies (singleton).
    CellPreloadManager(const CellPreloadManager&) = delete;
    CellPreloadManager& operator=(const CellPreloadManager&) = delete;

    // ── Lifecycle ───────────────────────────────────────────────────────────

    /// Called once from main.cpp when the SKSE data-loaded message fires.
    /// Starts the worker thread and registers the per-frame update callback.
    void Initialize();

    /// Called on SKSE pre-load-game message. Flushes all queued/ready entries
    /// and pauses the worker to prevent stale state from bleeding into the
    /// new save.
    void OnPreLoadGame();

    /// Called on SKSE post-load-game message. Resumes the worker.
    void OnPostLoadGame();

    /// Called when the plugin is about to unload (DllMain DLL_PROCESS_DETACH).
    /// Signals the worker thread to stop and joins it.
    void Shutdown();

    // ── Public API ──────────────────────────────────────────────────────────

    /// Request that `cell` be preloaded if it isn't already tracked.
    /// `sourceDoor`: the door reference the player is approaching (for logging
    /// and transition validation). Safe to call from any thread.
    void RequestPreload(RE::TESObjectCELL* cell,
                        RE::ObjectRefHandle sourceDoor = {});

    /// Returns true if `cell` is in the READY state: the loading screen can
    /// be safely suppressed for a transition into this cell.
    [[nodiscard]] bool IsCellReady(RE::TESObjectCELL* cell) const;

    /// Returns the current state of a tracked cell, or PreloadState::Idle if
    /// the cell is not tracked. Safe to call from any thread.
    [[nodiscard]] PreloadState GetState(RE::TESObjectCELL* cell) const;

    /// Called by the loading-screen hook (Hooks.cpp) immediately before the
    /// engine would normally push "LoadingMenu".
    /// Returns true → caller should suppress the loading screen.
    /// Returns false → allow normal behaviour.
    [[nodiscard]] bool ShouldSuppressLoadingScreen() const noexcept;

    /// Called by the door-activation hook when a transition actually begins.
    /// Marks the Ready cell as consumed and clears the suppression flag after
    /// the teleport completes.
    void OnTransitionBegin(RE::TESObjectCELL* targetCell);
    void OnTransitionEnd();

    /// Per-frame update called from the main-loop hook. Drives LRU eviction
    /// and timeout checks. Must be called on the main thread.
    void OnFrameUpdate();

    // ── Configuration (written from MCM / INI) ──────────────────────────────
    float       preloadRadius{kDefaultPreloadRadius};
    std::size_t maxReadyCells{kMaxReadyCells};

private:
    CellPreloadManager() = default;
    ~CellPreloadManager() = default;

    // ── Internal helpers ────────────────────────────────────────────────────

    /// Worker-thread entry point. Pops entries from m_workQueue and dispatches
    /// main-thread load tasks via SKSE task interface.
    void WorkerThreadFunc();

    /// Dispatch a cell-load task to the main thread for `entry`.
    /// The task increments the cell's load reference count and calls the
    /// engine's cell-prepare pathway.
    void DispatchCellLoad(PreloadEntry& entry);

    /// Perform the actual cell load — runs on the MAIN THREAD via task dispatch.
    /// Returns true on success.
    bool DoLoadCell(RE::TESObjectCELL* cell);

    /// Unload a previously preloaded cell that is no longer needed.
    /// Decrements ref count. Must run on MAIN THREAD.
    void DoUnloadCell(RE::TESObjectCELL* cell);

    /// Evict the oldest READY cell when the ready-list is full.
    /// Runs on main thread (inside OnFrameUpdate).
    void EvictLRU();

    // ── Data ────────────────────────────────────────────────────────────────

    mutable std::shared_mutex m_mutex;  ///< Guards m_entries and m_readyOrder.

    /// All tracked cells, keyed by cell pointer.
    std::unordered_map<RE::TESObjectCELL*, PreloadEntry> m_entries;

    /// Order of READY cells for LRU eviction (front = oldest).
    std::deque<RE::TESObjectCELL*> m_readyOrder;

    /// FIFO queue that the worker thread consumes.
    std::deque<RE::TESObjectCELL*> m_workQueue;
    std::mutex                     m_workQueueMutex;
    std::condition_variable        m_workQueueCV;

    std::thread      m_workerThread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};   ///< True during save/load operations.

    /// Set to true by OnTransitionBegin when target cell is READY.
    /// The loading-screen hook checks this flag.
    std::atomic<bool> m_suppressNextLoadingScreen{false};

    /// The cell we're currently seamlessly transitioning into (or nullptr).
    std::atomic<RE::TESObjectCELL*> m_activeTransitionCell{nullptr};
};

}  // namespace SkyCell
