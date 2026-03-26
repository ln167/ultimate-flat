#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

// ============================================================================
// Game-agnostic test report framework
// ============================================================================
// Games record frame timing + named counters. Engine handles JSON output,
// running statistics, and P99 approximation.

struct FrameSample {
    float frame_ms = 0.0f;
    float update_ms = 0.0f;
    float render_ms = 0.0f;
    int custom_int[4] = {}; // game-defined (e.g., jobs_inflight, chunks_building)
};

// Running statistics — never loses data even when ring buffer wraps
struct RunningStats {
    int total_frames = 0;
    float min_frame_ms = 1000.0f;
    float max_frame_ms = 0.0f;
    double sum_frame_ms = 0.0;
    int hitches = 0;
    int severe_hitches = 0;

    float hitch_threshold_ms = 20.0f;
    float severe_threshold_ms = 50.0f;

    // Histogram: 0.5ms bins from 0-100ms (200 bins) for P99 approximation
    static constexpr int HISTOGRAM_BINS = 200;
    static constexpr float HISTOGRAM_BIN_WIDTH = 0.5f;
    int histogram[HISTOGRAM_BINS] = {};

    void record(float frame_ms);
    float avg() const;
    float p99() const;
    void reset();
};

// Named counter for game-specific metrics (dig time, raycast time, etc.)
struct NamedCounter {
    std::string name;
    int count = 0;
    double total = 0.0;

    double avg() const { return count > 0 ? total / count : 0.0; }
};

// The report itself
struct TestReport {
    RunningStats frame_stats;
    std::vector<NamedCounter> counters;
    std::deque<FrameSample> frame_log; // ring buffer
    static constexpr size_t MAX_SAMPLES = 10000;

    // Record a frame sample
    void record_frame(const FrameSample& s);

    // Add a value to a named counter (creates counter if first use)
    void add_counter(const char* name, double value);

    // Get a counter by name (returns nullptr if not found)
    const NamedCounter* get_counter(const char* name) const;

    // Serialize to JSON file
    // script_name: optional test script name for the report
    void write_json(const char* path, const char* script_name = nullptr) const;

    // Reset all data
    void reset();
};
