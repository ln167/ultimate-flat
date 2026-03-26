#pragma once
#include <string>
#include <vector>

// ============================================================================
// Benchmark Tracker — records config + metrics for a single benchmark run,
// writes JSON for automated regression tracking via tools/bench_compare.py.
// ============================================================================

struct BenchmarkRun {
    // Name this experiment (e.g., "baseline_serial", "parallel_6color", "simd_sse4")
    // and describe what changed (code/math/approach) for the lab notebook.
    void begin(const char* experiment_name, const char* description = "");

    // Record configuration parameters (appear in "config" section of JSON)
    void set_config(const char* key, double value);
    void set_config(const char* key, const char* value);

    // Record a named metric (appear in "metrics" section of JSON)
    void record(const char* metric, double value);

    // Write JSON to test_results/lab_notebook/{experiment_name}_{timestamp}_{hash}.json
    // Creates the directory if it doesn't exist.
    void save();

private:
    std::string experiment_name_;
    std::string description_;
    struct ConfigEntry {
        std::string key;
        std::string value;
        bool is_string = false;
    };

    struct MetricEntry {
        std::string name;
        double value = 0.0;
    };

    double elapsed_ms_ = 0.0;
    long long begin_ns_ = 0;
    std::vector<ConfigEntry> config_;
    std::vector<MetricEntry> metrics_;
};
