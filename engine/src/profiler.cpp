#include "profiler.h"
#include <cstdio>
#include <cstring>

ProfileAnchor g_profile_anchors[MAX_PROFILE_ANCHORS] = {};

#if ENABLE_PROFILING

// Track current parent index (per-thread)
thread_local int g_profile_parent_index = -1;

// Profiler overhead (measured once, subtracted from all measurements)
static uint64_t g_profiler_overhead = 0;

// Measure profiler overhead (takes minimum of 100 measurements)
static uint64_t measure_profiler_overhead() {
    uint64_t min_overhead = UINT64_MAX;

    for (int i = 0; i < 100; i++) {
        uint32_t start_cpu, end_cpu;

        _mm_lfence();
        uint64_t start = __rdtscp(&start_cpu);
        _mm_lfence();

        // No work - measure overhead only

        _mm_lfence();
        uint64_t end = __rdtscp(&end_cpu);
        _mm_lfence();

        // Only count if thread didn't migrate
        if (start_cpu == end_cpu) {
            uint64_t overhead = end - start;
            if (overhead < min_overhead) {
                min_overhead = overhead;
            }
        }
    }

    return min_overhead;
}

ProfileBlock::ProfileBlock(const char* label_, int anchor_index_)
    : label(label_), anchor_index(anchor_index_), parent_index(g_profile_parent_index),
      old_elapsed_inclusive(0) {
    // Serialize RDTSCP to prevent out-of-order execution
    _mm_lfence();                      // Wait for all prior instructions to complete
    start_time = __rdtscp(&start_cpu); // Also capture CPU ID for migration detection
    _mm_lfence();                      // Prevent subsequent instructions from executing early

    // Initialize anchor on first use
    ProfileAnchor* anchor = &g_profile_anchors[anchor_index];
    if (anchor->label == nullptr) {
        anchor->label = label;
    }

    // Save old inclusive time (for recursion handling)
    old_elapsed_inclusive = anchor->elapsed_inclusive;

    // Set this block as parent for children
    g_profile_parent_index = anchor_index;
}

ProfileBlock::~ProfileBlock() {
    // Serialize RDTSCP to prevent out-of-order execution
    uint32_t end_cpu;
    _mm_lfence();                           // Wait for all prior instructions to complete
    uint64_t end_time = __rdtscp(&end_cpu); // Also capture CPU ID
    _mm_lfence();                           // Prevent reordering

    // Check for thread migration - discard measurement if thread moved cores
    if (start_cpu != end_cpu) {
        // Thread migrated to different CPU core - measurement is unreliable
        // Restore parent and skip recording this measurement
        g_profile_parent_index = parent_index;
        return;
    }

    uint64_t elapsed = end_time - start_time;

    // Subtract profiler overhead for more accurate measurements
    if (elapsed > g_profiler_overhead) {
        elapsed -= g_profiler_overhead;
    } else {
        elapsed = 0; // Function was too fast, overhead dominates
    }

    ProfileAnchor* anchor = &g_profile_anchors[anchor_index];

    // Update this anchor
    anchor->elapsed_exclusive += elapsed;
    anchor->elapsed_inclusive = old_elapsed_inclusive + elapsed;
    anchor->hit_count++;

    // Restore parent
    g_profile_parent_index = parent_index;

    // Subtract from parent's exclusive time
    if (parent_index >= 0) {
        g_profile_anchors[parent_index].elapsed_exclusive -= elapsed;
    }
}

#endif

void profiler_init() {
#if ENABLE_PROFILING
    // Measure profiler overhead once at startup
    g_profiler_overhead = measure_profiler_overhead();
#endif
}

void profiler_reset() {
    memset(g_profile_anchors, 0, sizeof(g_profile_anchors));
}

void profiler_print() {
    // Find total frame time
    uint64_t total_cycles = 0;
    for (int i = 0; i < MAX_PROFILE_ANCHORS; i++) {
        if (g_profile_anchors[i].hit_count == 0)
            continue;
        if (g_profile_anchors[i].elapsed_inclusive > total_cycles) {
            total_cycles = g_profile_anchors[i].elapsed_inclusive;
        }
    }

    if (total_cycles == 0) {
        printf("No profiling data collected.\n");
        return;
    }

    printf("\n=== Profile Results ===\n");
    printf("%-40s %12s %10s %12s %8s\n", "Label", "Cycles", "Hits", "Cycles/Hit", "% Frame");
    printf("%-40s %12s %10s %12s %8s\n", "-----", "------", "----", "----------", "-------");

    for (int i = 0; i < MAX_PROFILE_ANCHORS; i++) {
        ProfileAnchor* anchor = &g_profile_anchors[i];
        if (anchor->hit_count == 0)
            continue;

        uint64_t avg = anchor->elapsed_exclusive / anchor->hit_count;
        double pct = 100.0 * anchor->elapsed_exclusive / total_cycles;

        printf("%-40s %12llu %10llu %12llu %7.2f%%\n", anchor->label, anchor->elapsed_exclusive,
               anchor->hit_count, avg, pct);
    }

    printf("\nTotal: %llu cycles\n", total_cycles);
}
