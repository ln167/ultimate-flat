#pragma once

// ============================================================================
// ENGINE_ASSERT / ENGINE_VERIFY
// ============================================================================
//
// ENGINE_ASSERT(expr)       — Debug only. ((void)0) in Release.
// ENGINE_ASSERT(expr, msg)  — Debug only, with message string.
// ENGINE_VERIFY(expr)       — Always evaluates expr, only checks in Debug.
//
// HOT_PATH behavior: ((void)0) — silent no-op, NOT a compile error.
// This differs from LOG_* where HOT_PATH triggers static_assert(false).
//
// Test mode: define ENGINE_ASSERT_TEST_MODE before including this header
// to make assertions throw engine_assert_error instead of trapping.
// ============================================================================

#include <stdexcept>
#include <string>

// Platform debug break
#if defined(_MSC_VER)
#define ENGINE_DEBUG_BREAK() __debugbreak()
#elif defined(__GNUC__) || defined(__clang__)
#define ENGINE_DEBUG_BREAK() __builtin_trap()
#else
#include <cstdlib>
#define ENGINE_DEBUG_BREAK() std::abort()
#endif

// Exception type for test mode
struct engine_assert_error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ============================================================================
// Implementation
// ============================================================================

#ifdef ENGINE_ASSERT_TEST_MODE

// Test mode: throw instead of trapping
#define ENGINE_ASSERT_IMPL_FAIL(expr_str)                                                          \
    throw engine_assert_error(std::string("ASSERT FAILED: ") + (expr_str) + " @ " + __FILE__ +    \
                              ":" + std::to_string(__LINE__))

#else

// Normal mode: log + trap
// Note: LOG_CRITICAL may not be available if log.h isn't included.
// Use a minimal fallback that works without spdlog.
#if __has_include("log.h") && !defined(HOT_PATH)
#include "log.h"
#define ENGINE_ASSERT_IMPL_FAIL(expr_str)                                                          \
    do {                                                                                           \
        LOG_CRITICAL("ASSERT FAILED: {} @ {}:{}", expr_str, __FILE__, __LINE__);                   \
        ENGINE_DEBUG_BREAK();                                                                      \
    } while (0)
#else
#include <cstdio>
#define ENGINE_ASSERT_IMPL_FAIL(expr_str)                                                          \
    do {                                                                                           \
        std::fprintf(stderr, "ASSERT FAILED: %s @ %s:%d\n", expr_str, __FILE__, __LINE__);         \
        ENGINE_DEBUG_BREAK();                                                                      \
    } while (0)
#endif

#endif // ENGINE_ASSERT_TEST_MODE

// ============================================================================
// Public macros
// ============================================================================

#if defined(HOT_PATH) || defined(NDEBUG)

// Release or hot path: strip assertions entirely
#define ENGINE_ASSERT(expr) ((void) 0)
#define ENGINE_VERIFY(expr) ((void) (expr))

#else

// Debug: assertions active
#define ENGINE_ASSERT(expr)                                                                        \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            ENGINE_ASSERT_IMPL_FAIL(#expr);                                                        \
        }                                                                                          \
    } while (0)

#define ENGINE_VERIFY(expr)                                                                        \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            ENGINE_ASSERT_IMPL_FAIL(#expr);                                                        \
        }                                                                                          \
    } while (0)

#endif // NDEBUG / HOT_PATH
