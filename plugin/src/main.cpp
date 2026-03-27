// main.cpp — SkyCell SKSE64 plugin entry point.
//
// Responsibilities:
//   1) Declare plugin metadata (SKSEPluginLoad macro, CommonLibSSE-NG style).
//   2) Set up structured logging (spdlog → SKSE/Plugins/SkyCell.log).
//   3) Handle SKSE messaging events (data loaded, save/load lifecycle).
//   4) Install all engine hooks (via Hooks::Install).
//   5) Register Papyrus native functions.
// ─────────────────────────────────────────────────────────────────────────────
#include "PCH.h"
#include "CellPreloadManager.h"
#include "Hooks.h"
#include "PapyrusFunctions.h"

// ── Plugin metadata ───────────────────────────────────────────────────────────
// CommonLibSSE-NG reads the SKSE_PLUGIN_LOAD / SKSEPluginInfo structs.
// The version values here are cross-referenced against the SKSE address
// library at runtime to confirm compatibility.

SKSEPluginInfo(
    .Version      = REL::Version{1, 0, 0, 0},
    .Name         = "SkyCell",
    .Author       = "SkyCell Development",
    // Minimum SKSE version needed (2.2.3 = SE build 1.5.97 + AE support):
    .MinimumSKSEVersion = REL::Version{2, 2, 3, 0}
);

// ──────────────────────────────────────────────────────────────────────────────

namespace {

// ── Logging setup ──────────────────────────────────────────────────────────────

void InitLogging() {
    // Log file lands in  %USERPROFILE%\Documents\My Games\Skyrim Special Edition\SKSE\
    // or the MO2 profile equivalent.
    auto path = SKSE::log::log_directory();
    if (!path) {
        // If SKSE can't provide a log directory we can't really do anything
        // useful here; just attach the debugger sink.
        auto msvcSink = std::make_shared<spdlog::sinks::msvc_sink_mt>();
        auto logger   = std::make_shared<spdlog::logger>("SkyCell", msvcSink);
        spdlog::set_default_logger(logger);
        return;
    }

    *path /= "SkyCell.log";

    auto fileSink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
        path->string(), true /*truncate*/);
    auto msvcSink = std::make_shared<spdlog::sinks::msvc_sink_mt>();

    auto pluginLogger = std::make_shared<spdlog::logger>(
        "SkyCell",
        spdlog::sinks_init_list{fileSink, msvcSink});

    pluginLogger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] [%s:%#] %v");
    pluginLogger->set_level(spdlog::level::trace);  // adjust for release
    pluginLogger->flush_on(spdlog::level::warn);    // flush on warnings+

    spdlog::set_default_logger(pluginLogger);
    logger::info("SkyCell v{} — log initialized.", SKYCELL_VERSION);
}

// ── SKSE message handler ───────────────────────────────────────────────────────

void OnSKSEMessage(SKSE::MessagingInterface::Message* msg) {
    if (!msg) return;

    switch (msg->type) {

    case SKSE::MessagingInterface::kDataLoaded:
        // All ESMs/ESPs loaded; safe to touch RE objects and install hooks.
        logger::info("[main] kDataLoaded received — installing hooks.");
        SkyCell::Hooks::Install();
        SkyCell::CellPreloadManager::GetSingleton().Initialize();
        logger::info("[main] SkyCell fully initialized.");
        break;

    case SKSE::MessagingInterface::kPreLoadGame:
        // About to load a save: stop preloading to prevent stale state.
        SkyCell::CellPreloadManager::GetSingleton().OnPreLoadGame();
        break;

    case SKSE::MessagingInterface::kPostLoadGame:
        // Save loaded and player is in the world: resume preloading.
        SkyCell::CellPreloadManager::GetSingleton().OnPostLoadGame();
        break;

    case SKSE::MessagingInterface::kNewGame:
        // Same treatment as post-load (clean slate after character creation).
        SkyCell::CellPreloadManager::GetSingleton().OnPostLoadGame();
        break;

    case SKSE::MessagingInterface::kSaveGame:
        // Pause during save write to avoid threading issues with save state.
        SkyCell::CellPreloadManager::GetSingleton().OnPreLoadGame();
        break;

    case SKSE::MessagingInterface::kPostSaveGame:
        SkyCell::CellPreloadManager::GetSingleton().OnPostLoadGame();
        break;

    default:
        break;
    }
}

// ── Papyrus registration callback ─────────────────────────────────────────────

bool OnPapyrusLoad(RE::BSScript::IVirtualMachine* vm) {
    logger::info("[main] Registering Papyrus native functions.");
    return SkyCell::Papyrus::RegisterFunctions(vm);
}

}  // anonymous namespace

// ── SKSEPluginLoad ────────────────────────────────────────────────────────────
// Entry point called by SKSE64 after the process has loaded.
// Must return true; returning false aborts plugin load.

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    // ── Step 1: Initialize logging first so all subsequent calls can log.
    InitLogging();
    logger::info("[main] SKSEPluginLoad starting for SkyCell v{}.", SKYCELL_VERSION);

    // ── Step 2: Initialize SKSE interfaces (must be first SKSE call).
    SKSE::Init(skse);

    // ── Step 3: Verify runtime version compatibility.
    const auto runtime = skse->RuntimeVersion();
    logger::info("[main] Runtime version: {}.{}.{}.{}",
                 runtime.major(), runtime.minor(), runtime.patch(), runtime.build());

    // We support SE (1.5.x) and AE (1.6.x).  Refuse anything older.
    if (runtime < REL::Version{1, 5, 39, 0}) {
        logger::critical("[main] SkyCell requires Skyrim SE 1.5.39 or later. "
                         "Plugin disabled.");
        return false;
    }

    // ── Step 4: Register for SKSE lifecycle messages.
    auto* messaging = SKSE::GetMessagingInterface();
    if (!messaging) {
        logger::critical("[main] SKSE MessagingInterface unavailable. Plugin disabled.");
        return false;
    }
    if (!messaging->RegisterListener(OnSKSEMessage)) {
        logger::critical("[main] Failed to register SKSE message listener. Plugin disabled.");
        return false;
    }

    // ── Step 5: Register Papyrus native functions.
    auto* papyrus = SKSE::GetPapyrusInterface();
    if (!papyrus) {
        logger::error("[main] SKSE PapyrusInterface unavailable. "
                      "Papyrus MCM integration disabled; C++ hooks still active.");
    } else {
        if (!papyrus->Register(OnPapyrusLoad)) {
            logger::error("[main] Failed to register Papyrus functions.");
        }
    }

    // Hooks are installed in OnSKSEMessage(kDataLoaded), not here, because
    // RE objects accessed by the hooks must be fully initialized first.

    logger::info("[main] SKSEPluginLoad complete. Waiting for kDataLoaded.");
    return true;
}
