// PCH.h — Pre-compiled header for SkyCell
// All heavy, rarely-changing headers go here to accelerate incremental builds.
#pragma once

// ── C++ Standard Library ───────────────────────────────────────────────────────
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ── CommonLibSSE-NG — Skyrim RE types ─────────────────────────────────────────
// RE/Skyrim.h is a monolithic include for all reverse-engineered engine classes.
// Split includes below allow the PCH to stay granular if build times matter.
#include <RE/Skyrim.h>

// ── SKSE64 interfaces ─────────────────────────────────────────────────────────
#include <SKSE/SKSE.h>

// ── REL — Address Library / Relocation ────────────────────────────────────────
#include <REL/Relocation.h>

// ── spdlog — Structured logging ───────────────────────────────────────────────
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/msvc_sink.h>   // OutputDebugString sink (useful in debugger)

// ── Convenience alias ─────────────────────────────────────────────────────────
namespace logger = SKSE::log;

// Project-wide assert that always evaluates the expression even in Release.
// Use for invariants whose violation could corrupt save state.
#define SKYCELL_ASSERT(expr)                                                    \
    do {                                                                        \
        if (!(expr)) {                                                          \
            logger::critical("[SkyCell] Assertion failed: {} ({}:{})",          \
                #expr, __FILE__, __LINE__);                                     \
            __debugbreak();                                                     \
        }                                                                       \
    } while (false)
