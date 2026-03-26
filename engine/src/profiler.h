#pragma once
#include <cstdint>
#include <intrin.h> // For __rdtsc, _mm_lfence on MSVC
// #include <x86intrin.h>  // For __rdtsc, _mm_lfence on GCC/Clang

// ENABLE_PROFILING is defined by CMake via target_compile_definitions
// Do not define it here - CMake controls it with option(ENABLE_PROFILING)

#define MAX_PROFILE_ANCHORS 256

struct ProfileAnchor {
    const char* label;
    uint64_t elapsed_exclusive; // Time in this block only (not children)
    uint64_t elapsed_inclusive; // Time including all children
    uint64_t hit_count;         // Number of times entered/exited
};

extern ProfileAnchor g_profile_anchors[MAX_PROFILE_ANCHORS];

#if ENABLE_PROFILING

struct ProfileBlock {
    ProfileBlock(const char* label, int anchor_index);
    ~ProfileBlock();

    const char* label;
    int anchor_index;
    int parent_index;
    uint64_t old_elapsed_inclusive;
    uint64_t start_time;
    uint32_t start_cpu; // CPU ID for thread migration detection
};

// Macros for easy usage
#define PROFILE_FUNCTION()                                                                         \
    static int anchor_##__LINE__ = __COUNTER__;                                                    \
    ProfileBlock block_##__LINE__(__FUNCTION__, anchor_##__LINE__)

#define PROFILE_SCOPE(name)                                                                        \
    static int anchor_##__LINE__ = __COUNTER__;                                                    \
    ProfileBlock block_##__LINE__(name, anchor_##__LINE__)

#else

// When profiling disabled, macros expand to nothing
#define PROFILE_FUNCTION()
#define PROFILE_SCOPE(name)

#endif

// Profiler management
void profiler_init(); // Call once at startup to calibrate overhead
void profiler_reset();
void profiler_print();
