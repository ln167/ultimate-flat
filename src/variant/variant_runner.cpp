// Variant Runner -- executes variants through the real game loop.
// See: docs/variant-framework-spec.md

#include "variant/variant_runner.h"
#include "variant/variant_capture.h"
#include "variant/domains/solver_metrics.h"
#include "eval/scenario.h"
#include "mfd/solver.h"
#include "log.h"
#include "build_info.h"
#include "profiler.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>

// ── Config override application ──

void apply_config_overrides(SimConfig& cfg, const ConfigOverride* overrides, int count) {
    for (int i = 0; i < count; i++) {
        const auto& o = overrides[i];
        if (std::strcmp(o.key, "num_substeps") == 0 && o.value.type == ConfigValue::INT)
            cfg.num_substeps = o.value.as_int;
        else if (std::strcmp(o.key, "num_iterations") == 0 && o.value.type == ConfigValue::INT)
            cfg.num_iterations = o.value.as_int;
        else if (std::strcmp(o.key, "num_solver_threads") == 0 && o.value.type == ConfigValue::INT)
            cfg.num_solver_threads = o.value.as_int;
        else if (std::strcmp(o.key, "use_simd") == 0 && o.value.type == ConfigValue::BOOL)
            cfg.use_simd = o.value.as_bool;
        else if (std::strcmp(o.key, "cell_size") == 0 && o.value.type == ConfigValue::FLOAT)
            cfg.cell_size = o.value.as_float;
        else if (std::strcmp(o.key, "grid_dim") == 0 && o.value.type == ConfigValue::INT)
            cfg.grid_dim = o.value.as_int;
        else
            LOG_WARN("unknown config override: {}", o.key);
    }
}

// ── Timestamp helper ──

static void get_timestamp(char* buf, size_t len) {
    auto now = std::chrono::system_clock::now();
    auto t = std::chrono::system_clock::to_time_t(now);
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    std::strftime(buf, len, "%Y-%m-%dT%H:%M:%S", &tm_buf);
}

// ── Single variant run ──

RunRecord run_variant(const VariantDef& variant,
                      const VariantScenario& scenario,
                      const VariantRunConfig& run_cfg) {
    // Build run record
    RunRecord record;
    record.variant = variant.name;
    record.scenario = scenario.name;
    record.seed = scenario.seed;

    char ts_buf[64];
    get_timestamp(ts_buf, sizeof(ts_buf));
    record.timestamp = ts_buf;

#ifdef ENGINE_BUILD_GIT_HASH
    record.git_hash = ENGINE_BUILD_GIT_HASH;
#endif
#ifdef NDEBUG
    record.build_type = "Release";
#else
    record.build_type = "Debug";
#endif

    // Copy classification and config overrides to record
    record.experimental = variant.experimental;
    for (int i = 0; i < variant.override_count; i++) {
        record.config_overrides.push_back(variant.overrides[i]);
    }

    // Get the source scenario
    const ScenarioDef* src = scenario.source;
    if (!src) {
        LOG_ERROR("variant run: scenario '{}' has no source ScenarioDef", scenario.name);
        record.core.tests_pass = false;
        return record;
    }

    int total_frames = (scenario.frames > 0) ? scenario.frames : src->frames;

    // Init simulation — scenario setup may re-init with its own config
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 32;
    cfg.cell_size = 0.05f;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.num_solver_threads = 0;
    sim.init(cfg);

    // Set up scenario (may call sim->init() with its own config)
    ScenarioContext ctx;
    ctx.sim = &sim;
    ctx.total_frames = total_frames;
    ctx.seed = scenario.seed;
    if (src->setup) src->setup(ctx);

    // Apply config overrides AFTER setup — overrides must win over scenario defaults.
    // Most overrides (num_substeps, num_iterations, use_simd) are read from sim.config
    // during step(), so we just overwrite them on the live config.
    apply_config_overrides(sim.config, variant.overrides, variant.override_count);

    // Set dispatch point [Rule 2: Same Game Loop]
    sim.solver_dispatch = variant.solver_fn; // nullptr = use default

    // Optional prepare callback
    if (variant.prepare) variant.prepare(sim.solver_state, sim.bonds);

    // Reset profiler so this run's cycle counts are isolated (not cumulative)
    profiler_reset();

    // Prepare capture sequence (if capturing)
    CaptureSequence captures;
    if (run_cfg.capture_frames) {
        captures.variant_name = variant.name;
        captures.scenario_name = scenario.name;
        captures.seed = scenario.seed;
        captures.cell_size = sim.config.cell_size;
        captures.grid_dim = sim.config.grid_dim;
        captures.frames.reserve(total_frames);
    }

    // Run frames
    auto t_start = std::chrono::high_resolution_clock::now();

    for (int frame = 0; frame < total_frames; frame++) {
        ctx.current_frame = frame;

        // Apply scenario tick (input events)
        if (src->tick) src->tick(ctx, frame);

        // Check for abort
        if (ctx.status != RunnerStatus::COMPLETED) break;

        // Step simulation through real game loop
        sim.step(run_cfg.dt);

        // Capture frame state for replay grid
        if (run_cfg.capture_frames) {
            captures.frames.push_back(capture_frame(sim, frame));
        }

        // NaN check (offline runner -- no performance reason to limit)
        for (uint32_t i = 0; i < sim.solver_state.active_count; i++) {
            uint32_t idx = sim.solver_state.active_cells[i];
            if (std::isnan(sim.solver_state.px[idx])) {
                ctx.abort(RunnerStatus::ABORTED_NAN, "NaN in solver positions");
                break;
            }
        }
    }

    auto t_end = std::chrono::high_resolution_clock::now();
    float total_ms = std::chrono::duration<float, std::milli>(t_end - t_start).count();

    // Cleanup
    if (variant.cleanup) variant.cleanup(sim.solver_state, sim.bonds);
    sim.solver_dispatch = nullptr; // clear dispatch [lifecycle rule]

    // Evaluate scenario (populates metrics that gates check against)
    if (src->evaluate && ctx.status == RunnerStatus::COMPLETED) {
        src->evaluate(ctx);
    }

    // Fill metrics
    record.core.total_ms = total_ms;
    record.core.ms_per_frame = total_ms / static_cast<float>(total_frames);
    record.core.tests_pass = (ctx.status == RunnerStatus::COMPLETED);

    // Run auto_gate if available (must happen AFTER evaluate populates metrics)
    if (src->auto_gate) {
        GateResult gate = src->auto_gate(ctx.metrics);
        record.core.gates_pass = gate.pass;
    }

    // Domain metrics
    record.domain.bonds = sim.bonds.count;
    record.domain.fragment_count = static_cast<uint32_t>(sim.entities.size());
    record.domain.constraint_rms = compute_bond_constraint_rms(sim.bonds);

    // Profiler metrics (read RDTSC cycle counts from named anchors)
    for (int i = 0; i < MAX_PROFILE_ANCHORS; i++) {
        if (g_profile_anchors[i].hit_count == 0) continue;
        const char* label = g_profile_anchors[i].label;
        if (!label) continue;
        if (std::strcmp(label, "predict") == 0)
            record.profiler.predict_cycles = g_profile_anchors[i].elapsed_exclusive;
        else if (std::strcmp(label, "bond_solve") == 0)
            record.profiler.bond_solve_cycles = g_profile_anchors[i].elapsed_exclusive;
        else if (std::strcmp(label, "velocity_update") == 0)
            record.profiler.velocity_update_cycles = g_profile_anchors[i].elapsed_exclusive;
    }

    // Substep timing (total / (frames * substeps)) — use live sim config, not stale default
    float total_substeps = static_cast<float>(total_frames * sim.config.num_substeps);
    if (total_substeps > 0.0f) {
        record.domain.substep_us = (total_ms * 1000.0f) / total_substeps;
    }

    // Save capture to disk if enabled
    if (run_cfg.capture_frames && !captures.frames.empty()) {
        std::string cap_dir = run_cfg.capture_dir.empty() ? "captures" : run_cfg.capture_dir;
        std::string cap_path = cap_dir + "/" + variant.name + "_" + scenario.name + ".cap";
        if (save_capture(captures, cap_path.c_str())) {
            record.capture_path = cap_path;
        }
    }

    LOG_INFO("variant '{}' on '{}': {:.1f}ms total, {:.2f}ms/frame, {} bonds, {} frags",
             variant.name, scenario.name,
             record.core.total_ms, record.core.ms_per_frame,
             record.domain.bonds, record.domain.fragment_count);

    return record;
}

// ── Full experiment ──

std::vector<RunRecord> run_experiment(const ExperimentDef& experiment,
                                      const VariantRunConfig& run_cfg) {
    std::vector<RunRecord> records;

    LOG_INFO("experiment '{}': {} variants x {} scenarios x {} reps",
             experiment.name, experiment.variant_count,
             experiment.scenario_count, experiment.repetitions);

    for (int v = 0; v < experiment.variant_count; v++) {
        const auto& variant = experiment.variants[v];
        for (int s = 0; s < experiment.scenario_count; s++) {
            const auto& scenario = experiment.scenarios[s];
            for (int r = 0; r < experiment.repetitions; r++) {
                RunRecord rec = run_variant(variant, scenario, run_cfg);
                rec.experiment = experiment.name;
                records.push_back(std::move(rec));
            }
        }
    }

    return records;
}
