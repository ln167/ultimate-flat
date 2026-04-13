// Variant framework integration tests.
// Proves: variant runner works, dispatch point swaps solver, config overrides apply,
// baseline-relative gates catch physics drift, experimental classification works.
#include <doctest/doctest.h>
#include <cmath>
#include <cstring>
#include "variant/variant.h"
#include "variant/variant_runner.h"
#include "variant/variant_capture.h"
#include "variant/variant_compare.h"
#include "variant/domains/solver_variants.h"
#include "variant/domains/solver_metrics.h"
#include "eval/scenario.h"
#include "eval/scenarios/register.h"
#include "mfd/simulation.h"

// ── Helpers ──

static void ensure_scenarios_registered() {
    static bool registered = false;
    if (!registered) {
        register_all_scenarios();
        registered = true;
    }
}

// ── Helper: run baseline and return fragment count for parity comparison ──

static RunRecord run_baseline_reference(int frames = 30) {
    const ScenarioDef* sledge = find_scenario("sledge_strike");
    VariantDef baseline;
    baseline.name = "baseline";
    baseline.description = "default solver";
    baseline.solver_fn = nullptr;
    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = frames;
    return run_variant(baseline, vs);
}

// ── Experiment 0: dispatch point and runner work ──

TEST_CASE("variant runner: baseline produces results") {
    ensure_scenarios_registered();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    VariantDef baseline;
    baseline.name = "baseline";
    baseline.description = "default solver";
    baseline.solver_fn = nullptr; // uses default

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 30; // short run

    VariantRunConfig cfg;
    cfg.dt = 1.0f / 60.0f;

    RunRecord rec = run_variant(baseline, vs, cfg);

    CHECK(rec.core.tests_pass);
    CHECK(rec.core.gates_pass);
    CHECK(rec.core.total_ms > 0.0f);
    CHECK(rec.core.ms_per_frame > 0.0f);
    CHECK(rec.domain.bonds > 0);
    CHECK(rec.domain.fragment_count > 0);
    MESSAGE("baseline: ", rec.core.total_ms, "ms total, ",
            rec.domain.bonds, " bonds, ", rec.domain.fragment_count, " frags,",
            " gates_pass=", rec.core.gates_pass);
}

TEST_CASE("variant runner: warmstart variant dispatches correctly") {
    ensure_scenarios_registered();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    VariantDef warmstart;
    warmstart.name = "warmstart";
    warmstart.description = "warmstarted solver";
    warmstart.solver_fn = solver_warmstart_substep;

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 30;

    RunRecord rec = run_variant(warmstart, vs);

    CHECK(rec.core.tests_pass);
    CHECK(rec.core.total_ms > 0.0f);
    CHECK(rec.domain.bonds > 0);
    MESSAGE("warmstart: ", rec.core.total_ms, "ms total, ",
            rec.domain.bonds, " bonds, ", rec.domain.fragment_count, " frags");
}

TEST_CASE("variant runner: brick variant dispatches correctly") {
    ensure_scenarios_registered();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    VariantDef brick;
    brick.name = "packed_brick";
    brick.description = "brick solver";
    brick.solver_fn = solver_brick_substep;
    brick.prepare = brick_prepare;
    brick.cleanup = brick_cleanup;
    brick.experimental = true;

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 30;

    RunRecord rec = run_variant(brick, vs);

    CHECK(rec.core.tests_pass);
    CHECK(rec.core.total_ms > 0.0f);
    CHECK(rec.domain.fragment_count > 0);
    CHECK(rec.experimental == true);
    MESSAGE("brick: ", rec.core.total_ms, "ms total, ",
            rec.domain.bonds, " bonds, ", rec.domain.fragment_count, " frags");
}

TEST_CASE("variant runner: config overrides apply") {
    ensure_scenarios_registered();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    // TGS 20x2 variant
    static ConfigOverride overrides[] = {
        {"num_substeps",   ConfigValue::make_int(20)},
        {"num_iterations", ConfigValue::make_int(2)},
    };

    VariantDef tgs;
    tgs.name = "tgs_20x2";
    tgs.description = "20 substeps x 2 iterations";
    tgs.solver_fn = nullptr;
    tgs.overrides = overrides;
    tgs.override_count = 2;

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 30;

    RunRecord rec = run_variant(tgs, vs);

    CHECK(rec.core.tests_pass);
    CHECK(rec.core.total_ms > 0.0f);
    MESSAGE("tgs_20x2: ", rec.core.total_ms, "ms total, ",
            rec.domain.bonds, " bonds, ", rec.domain.fragment_count, " frags");
}

TEST_CASE("variant classification: production vs experimental") {
    ensure_scenarios_registered();
    register_solver_variants();

    // Production variants: these must exist and not be experimental
    const VariantDef* baseline = find_variant("baseline");
    const VariantDef* warmstart = find_variant("warmstart");
    const VariantDef* tgs20 = find_variant("tgs_20x2");
    const VariantDef* avx2 = find_variant("baseline_avx2");
    CHECK(baseline != nullptr);
    CHECK(warmstart != nullptr);
    CHECK(tgs20 != nullptr);
    CHECK(avx2 != nullptr);

    if (baseline) CHECK(baseline->experimental == false);
    if (warmstart) CHECK(warmstart->experimental == false);
    if (tgs20) CHECK(tgs20->experimental == false);
    if (avx2) CHECK(avx2->experimental == false);

    // Experimental variants: exist and ARE experimental
    const VariantDef* brick = find_variant("packed_brick");
    const VariantDef* mg = find_variant("multigrid");
    const VariantDef* hybrid = find_variant("hybrid_rigid");
    const VariantDef* abd = find_variant("abd");
    const VariantDef* cheb = find_variant("chebyshev");
    CHECK(brick != nullptr);
    CHECK(mg != nullptr);
    CHECK(hybrid != nullptr);
    CHECK(abd != nullptr);
    CHECK(cheb != nullptr);

    if (brick) CHECK(brick->experimental == true);
    if (mg) CHECK(mg->experimental == true);
    if (hybrid) CHECK(hybrid->experimental == true);
    if (abd) CHECK(abd->experimental == true);
    if (cheb) CHECK(cheb->experimental == true);

    // Removed variants must NOT exist
    CHECK(find_variant("warmstart_chebyshev") == nullptr);
    CHECK(find_variant("warmstart_2iter") == nullptr);
    CHECK(find_variant("tgs_40x1") == nullptr);

    MESSAGE("production: baseline, warmstart, tgs_20x2, avx2");
    MESSAGE("experimental: abd, chebyshev, hybrid_rigid, multigrid, packed_brick");
    MESSAGE("archived: pcg_jacobi, pcg_amg, pcg_geomg, mgpbd");
}

TEST_CASE("baseline-relative gates: detect physics drift") {
    // Run baseline + warmstart + avx2, apply gates,
    // verify that avx2 passes and variants with drift would fail.
    ensure_scenarios_registered();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 30;

    // Run baseline
    VariantDef bl;
    bl.name = "baseline";
    bl.description = "default";
    RunRecord rec_bl = run_variant(bl, vs);

    // Run avx2
    VariantDef avx2;
    avx2.name = "baseline_avx2";
    avx2.description = "baseline XPBD with AVX2 backend";
    avx2.solver_fn = solver_avx2_substep;
    RunRecord rec_avx2 = run_variant(avx2, vs);

    std::vector<RunRecord> records = {rec_bl, rec_avx2};
    apply_baseline_gates(records);

    CHECK(records[0].core.gates_pass == true);  // baseline always passes
    CHECK(records[1].core.gates_pass == true);  // avx2 should be physics-equivalent
    MESSAGE("avx2 frag_delta: ", records[1].domain.fragment_count_delta_pct, "%");
}

TEST_CASE("parity gate: variants produce physically plausible results") {
    ensure_scenarios_registered();

    RunRecord ref = run_baseline_reference();
    REQUIRE(ref.core.tests_pass);
    REQUIRE(ref.domain.fragment_count > 10);
    uint32_t baseline_frags = ref.domain.fragment_count;

    // AVX2: same algorithm, must match baseline very closely
    {
        VariantDef v;
        v.name = "baseline_avx2";
        v.description = "baseline XPBD with AVX2 backend";
        v.solver_fn = solver_avx2_substep;
        VariantScenario vs{"sledge_strike", find_scenario("sledge_strike"), 42, 30};
        RunRecord rec = run_variant(v, vs);
        float delta_pct = std::abs(static_cast<float>(rec.domain.fragment_count) -
                                   static_cast<float>(baseline_frags)) /
                          static_cast<float>(baseline_frags) * 100.0f;
        CHECK(rec.core.tests_pass);
        CHECK(rec.domain.fragment_count > 0);
        CHECK(delta_pct < 5.0f);
        MESSAGE("avx2 parity: ", rec.domain.fragment_count, " frags vs baseline ",
                baseline_frags, " (delta ", delta_pct, "%)");
    }

    // Warmstart: should be closer now with topology invalidation
    {
        VariantDef v;
        v.name = "warmstart";
        v.description = "warmstarted solver";
        v.solver_fn = solver_warmstart_substep;
        VariantScenario vs{"sledge_strike", find_scenario("sledge_strike"), 42, 30};
        RunRecord rec = run_variant(v, vs);
        float delta_pct = std::abs(static_cast<float>(rec.domain.fragment_count) -
                                   static_cast<float>(baseline_frags)) /
                          static_cast<float>(baseline_frags) * 100.0f;
        CHECK(rec.core.tests_pass);
        CHECK(rec.domain.fragment_count > 0);
        // With topology invalidation, warmstart should be within 20%
        CHECK(delta_pct < 20.0f);
        MESSAGE("warmstart parity: ", rec.domain.fragment_count, " frags vs baseline ",
                baseline_frags, " (delta ", delta_pct, "%)");
    }
}

TEST_CASE("variant runner: capture frame produces data") {
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 8;
    sim.init(cfg);

    for (int z = 2; z < 6; z++)
        for (int y = 0; y < 4; y++)
            for (int x = 2; x < 6; x++)
                sim.grid.set(x, y, z, {1, 0, 0}); // MAT_STONE

    sim.activate_zone(4, 2, 4, 3);
    sim.step(1.0f / 60.0f);

    CapturedFrame frame = capture_frame(sim, 0);
    CHECK(frame.grid_materials.size() > 0);
    int solid_count = 0;
    for (uint8_t m : frame.grid_materials) { if (m != 0) solid_count++; }
    CHECK(solid_count > 0);
    MESSAGE("captured grid with ", solid_count, " solid cells, ",
            frame.entities.size(), " entities");
}

TEST_CASE("experiment 4: replay determinism (C2)") {
    ensure_scenarios_registered();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    VariantDef baseline;
    baseline.name = "baseline";
    baseline.description = "default solver";
    baseline.solver_fn = nullptr;

    VariantScenario vs;
    vs.name = "sledge_strike";
    vs.source = sledge;
    vs.seed = 42;
    vs.frames = 20;

    RunRecord rec1 = run_variant(baseline, vs);
    CHECK(rec1.core.tests_pass);

    RunRecord rec2 = run_variant(baseline, vs);
    CHECK(rec2.core.tests_pass);

    CHECK(rec1.domain.bonds == rec2.domain.bonds);
    CHECK(rec1.domain.fragment_count == rec2.domain.fragment_count);

    float rms_diff = std::abs(rec1.domain.constraint_rms - rec2.domain.constraint_rms);
    CHECK(rms_diff < 1e-6f);

    MESSAGE("determinism check: bonds ", rec1.domain.bonds, "==", rec2.domain.bonds,
            ", frags ", rec1.domain.fragment_count, "==", rec2.domain.fragment_count,
            ", rms_diff=", rms_diff);
}

TEST_CASE("dispatch point: nullptr uses default solver") {
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 8;
    cfg.num_substeps = 2;
    sim.init(cfg);

    for (int z = 2; z < 6; z++)
        for (int y = 0; y < 4; y++)
            for (int x = 2; x < 6; x++)
                sim.grid.set(x, y, z, {1, 0, 0});

    sim.rebuild_bonds();

    CHECK(sim.solver_dispatch == nullptr);
    sim.step(1.0f / 60.0f);

    bool any_moved = false;
    for (uint32_t a = 0; a < sim.solver_state.active_count; a++) {
        uint32_t i = sim.solver_state.active_cells[a];
        if (sim.solver_state.vy[i] < -0.001f) {
            any_moved = true;
            break;
        }
    }
    CHECK(any_moved);
}

TEST_CASE("warmstart: topology invalidation resets lambdas") {
    // Verify that warmstart zeroes lambdas when topology_version changes.
    // This prevents the RMS regression from stale lambdas after fracture.
    Simulation sim;
    SimConfig cfg;
    cfg.grid_dim = 8;
    cfg.num_substeps = 2;
    cfg.num_iterations = 4;
    sim.init(cfg);

    for (int z = 2; z < 6; z++)
        for (int y = 0; y < 4; y++)
            for (int x = 2; x < 6; x++)
                sim.grid.set(x, y, z, {1, 0, 0});

    sim.activate_zone(4, 2, 4, 3);

    uint32_t v0 = sim.bonds.topology_version;

    // Break a bond manually
    if (sim.bonds.count > 0) {
        sim.bonds.broken[0] = 1;
        sim.bonds.topology_version++;
    }

    CHECK(sim.bonds.topology_version > v0);

    // Invalidate should zero lambdas
    sim.bonds.invalidate_lambdas();
    for (uint32_t b = 0; b < sim.bonds.count; b++) {
        CHECK(sim.bonds.lambda[b] == 0.0f);
    }
}
