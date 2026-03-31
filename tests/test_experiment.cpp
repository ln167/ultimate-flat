// Integration test: runs a mini-experiment comparing baseline vs warmstart.
// This proves the full pipeline: runner -> metrics -> comparison table.
#include <doctest/doctest.h>
#include "variant/variant.h"
#include "variant/variant_runner.h"
#include "variant/variant_compare.h"
#include "variant/domains/solver_variants.h"
#include "eval/scenario.h"
#include "eval/scenarios/register.h"

static void ensure_scenarios_registered() {
    static bool registered = false;
    if (!registered) {
        register_all_scenarios();
        registered = true;
    }
}

TEST_CASE("experiment: compare baseline vs warmstart vs tgs") {
    ensure_scenarios_registered();

    const ScenarioDef* sledge = find_scenario("sledge_strike");
    REQUIRE(sledge != nullptr);

    // Define variants
    static ConfigOverride tgs_overrides[] = {
        {"num_substeps",   ConfigValue::make_int(20)},
        {"num_iterations", ConfigValue::make_int(2)},
    };

    VariantDef variants[] = {
        {"baseline", "default solver", nullptr, nullptr, nullptr, nullptr, 0},
        {"warmstart", "warmstarted solver", solver_warmstart_substep, nullptr, nullptr, nullptr, 0},
        {"tgs_20x2", "20x2 TGS schedule", nullptr, nullptr, nullptr, tgs_overrides, 2},
    };

    // Define scenario
    VariantScenario scenarios[] = {
        {"sledge_strike", sledge, 42, 20}, // short run for test speed
    };

    // Define experiment
    ExperimentDef exp;
    exp.name = "solver_mini_comparison";
    exp.description = "Quick comparison of 3 solver variants";
    exp.scenarios = scenarios;
    exp.scenario_count = 1;
    exp.variants = variants;
    exp.variant_count = 3;
    exp.repetitions = 1; // 1 rep for test speed

    // Run
    auto records = run_experiment(exp);

    CHECK(records.size() == 3);
    for (const auto& r : records) {
        CHECK(r.core.tests_pass);
        CHECK(r.core.total_ms > 0.0f);
    }

    // Print comparison table
    MESSAGE("--- Comparison Table ---");
    print_comparison_table(records);
}
