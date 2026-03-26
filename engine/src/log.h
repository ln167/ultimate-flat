#pragma once

// ============================================================================
// Logging Macros (wraps spdlog)
// ============================================================================
//
// RULES (enforced by architecture):
// - Only log via these LOG_* macros, NEVER call spdlog directly
// - No logging in hot loops (per-entity/per-voxel/per-chunk inner loops)
// - Allowed only at: startup/shutdown, loading, config reload, state transitions, errors
// - LOG_TRACE/LOG_DEBUG compile out completely in Release
//
// HOT PATH ENFORCEMENT:
// In hot-path files, add at the top:
//   #define HOT_PATH 1
//   #include "log.h"
// This will cause a compile error if any LOG_* is used in that file.
// ============================================================================

#include <spdlog/spdlog.h>

// ============================================================================
// Hot Path Enforcement
// ============================================================================

#ifdef HOT_PATH

#define LOG_TRACE(...) static_assert(false, "LOG_TRACE not allowed in HOT_PATH files")
#define LOG_DEBUG(...) static_assert(false, "LOG_DEBUG not allowed in HOT_PATH files")
#define LOG_INFO(...) static_assert(false, "LOG_INFO not allowed in HOT_PATH files")
#define LOG_WARN(...) static_assert(false, "LOG_WARN not allowed in HOT_PATH files")
#define LOG_ERROR(...) static_assert(false, "LOG_ERROR not allowed in HOT_PATH files")
#define LOG_CRITICAL(...) static_assert(false, "LOG_CRITICAL not allowed in HOT_PATH files")

#else // Normal (non-hot-path) files

// ============================================================================
// Release vs Debug Gating
// ============================================================================

#ifdef NDEBUG
// Release: TRACE and DEBUG are no-ops
#define LOG_TRACE(...) ((void) 0)
#define LOG_DEBUG(...) ((void) 0)
#else
// Debug: TRACE and DEBUG are active
#define LOG_TRACE(...) spdlog::trace(__VA_ARGS__)
#define LOG_DEBUG(...) spdlog::debug(__VA_ARGS__)
#endif

// These are always active (but should only be used at boundaries, not hot paths)
#define LOG_INFO(...) spdlog::info(__VA_ARGS__)
#define LOG_WARN(...) spdlog::warn(__VA_ARGS__)
#define LOG_ERROR(...) spdlog::error(__VA_ARGS__)
#define LOG_CRITICAL(...) spdlog::critical(__VA_ARGS__)

#endif // HOT_PATH

// ============================================================================
// Rate-Limited Logging Helpers
// ============================================================================

#define LOG_ONCE(level, ...)                                                                       \
    do {                                                                                           \
        static bool _logged_once = false;                                                          \
        if (!_logged_once) {                                                                       \
            _logged_once = true;                                                                   \
            spdlog::level(__VA_ARGS__);                                                            \
        }                                                                                          \
    } while (0)

#define LOG_WARN_ONCE(...) LOG_ONCE(warn, __VA_ARGS__)
#define LOG_ERROR_ONCE(...) LOG_ONCE(error, __VA_ARGS__)

#define LOG_EVERY_N_FRAMES(n, level, frame_num, ...)                                               \
    do {                                                                                           \
        static uint64_t _last_frame = 0;                                                           \
        if ((frame_num) - _last_frame >= (n)) {                                                    \
            _last_frame = (frame_num);                                                             \
            spdlog::level(__VA_ARGS__);                                                            \
        }                                                                                          \
    } while (0)

// ============================================================================
// Initialization (call once at startup)
// ============================================================================

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

inline void log_init(const char* log_file = nullptr) {
    auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    std::vector<spdlog::sink_ptr> sinks = {console_sink};

    if (log_file) {
        auto file_sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(log_file, true);
        sinks.push_back(file_sink);
    }

    auto logger = std::make_shared<spdlog::logger>("engine", sinks.begin(), sinks.end());
    spdlog::set_default_logger(logger);

#ifdef NDEBUG
    spdlog::set_level(spdlog::level::info);
#else
    spdlog::set_level(spdlog::level::trace);
#endif

    spdlog::set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
}
