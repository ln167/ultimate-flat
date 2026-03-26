#include "eval/scenarios/tool_material.h"
#include "eval/scenario.h"
#include "eval/scenario_blocks.h"
#include "mfd/tool.h"
#include "mfd/materials.h"
#include "log.h"

// ════════════════════════════════════════════════════════════════
// Scenario: Pickaxe vs Sledgehammer
// ════════════════════════════════════════════════════════════════
//
// Same block, same material. Each tool gets its own simulation
// (matching test_tools.cpp approach). Sledge should produce
// significantly more fragments due to wider contact area.

static const char* pick_vs_sledge_tags[] = {
    "pickaxe", "sledgehammer", "stone", "fragmentation"
};

// Helper: create a single grounded block and return the simulation.
// Matches test_tools.cpp make_block().
static Simulation make_test_block(MaterialId mat, int block_dim = 8) {
    int grid_dim = block_dim + 4;
    SimConfig cfg;
    cfg.cell_size = 0.05f;
    cfg.grid_dim = grid_dim;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.num_solver_threads = 0; // test like you ship

    Simulation sim;
    sim.init(cfg);
    int ox = 2, oz = 2;
    for (int x = ox; x < ox + block_dim; x++)
        for (int y = 0; y < block_dim; y++)
            for (int z = oz; z < oz + block_dim; z++)
                sim.grid.set(x, y, z, {static_cast<uint8_t>(mat), 0, CELL_ACTIVE});
    sim.rebuild_bonds();
    return sim;
}

// Helper: strike top center and run N frames, return fragment count.
static int run_tool_test(const ToolDef& tool, MaterialId mat, int frames) {
    auto sim = make_test_block(mat, 8);
    Vec3 center = sim.grid.cell_center(6, 7, 6); // top surface center of 8^3 block at (2,0,2)
    Vec3 down = {0, -1, 0};

    apply_tool(sim, tool, center, down);

    for (int f = 0; f < frames; f++) {
        sim.step(1.0f / 60.0f);
        sim.events.clear();
    }

    return static_cast<int>(sim.entities.size());
}

static void pick_vs_sledge_setup(ScenarioContext& ctx) {
    // ctx.sim runs the pickaxe test (visible in visual mode).
    // Sledge runs headlessly in evaluate() via run_tool_test().
    //
    // We re-init ctx.sim to match make_test_block() exactly:
    // grid_dim=12 (block_dim+4), block at (2,0,2), size 8x8x8.
    SimConfig cfg;
    cfg.cell_size = 0.05f;
    cfg.grid_dim = 12;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.num_solver_threads = 0;
    ctx.sim->init(cfg);

    int ox = 2, oz = 2;
    for (int x = ox; x < ox + 8; x++)
        for (int y = 0; y < 8; y++)
            for (int z = oz; z < oz + 8; z++)
                ctx.sim->grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});
    ctx.sim->rebuild_bonds();
}

static void pick_vs_sledge_tick(ScenarioContext& ctx, int frame) {
    if (frame == 0) {
        // Strike top surface center with pickaxe
        Vec3 center = ctx.sim->grid.cell_center(6, 7, 6);
        apply_tool(*ctx.sim, tools::PICKAXE, center, {0, -1, 0});
    }
}

static void pick_vs_sledge_evaluate(ScenarioContext& ctx) {
    // Pickaxe result from ctx.sim (was visible during RUN phase)
    int frags_pick = static_cast<int>(ctx.sim->entities.size());

    // Sledgehammer result from separate headless sim
    int frags_sledge = run_tool_test(tools::SLEDGEHAMMER, MAT_STONE, 20);

    ctx.metrics.record("frags_pick", static_cast<float>(frags_pick));
    ctx.metrics.record("frags_sledge", static_cast<float>(frags_sledge));

    float ratio = (frags_pick > 0) ? static_cast<float>(frags_sledge) / frags_pick : 0.0f;
    ctx.metrics.record("frag_ratio", ratio);

    LOG_INFO("pick_vs_sledge: pick={} sledge={} ratio={:.2f}x",
             frags_pick, frags_sledge, ratio);
}

static GateResult pick_vs_sledge_gate(const ScenarioMetrics& m) {
    GateResult result;
    result.pass = true;

    float frags_pick = m.get("frags_pick");
    float frags_sledge = m.get("frags_sledge");
    float ratio = m.get("frag_ratio");

    // Both tools must produce some fragments
    if (frags_pick < 1.0f) {
        result.pass = false;
        result.failed_checks.push_back("pickaxe produced 0 fragments");
    }
    if (frags_sledge < 1.0f) {
        result.pass = false;
        result.failed_checks.push_back("sledgehammer produced 0 fragments");
    }

    // Sledge must produce > 2x pickaxe fragments
    if (ratio < 2.0f) {
        result.pass = false;
        result.failed_checks.push_back(
            "frag ratio " + std::to_string(ratio) + "x < 2.0x threshold");
    }

    if (result.pass) {
        result.summary = "frag ratio " + std::to_string(ratio) + "x (gate: >2.0x)";
    } else {
        result.summary = "FAILED: pick=" + std::to_string(static_cast<int>(frags_pick)) +
                         " sledge=" + std::to_string(static_cast<int>(frags_sledge)) +
                         " ratio=" + std::to_string(ratio) + "x";
    }
    return result;
}

// ════════════════════════════════════════════════════════════════
// Registration
// ════════════════════════════════════════════════════════════════

void register_tool_material_scenarios() {
    ScenarioDef pick_vs_sledge;
    pick_vs_sledge.id = "pick_vs_sledge";
    pick_vs_sledge.name = "Pickaxe vs Sledgehammer";
    pick_vs_sledge.category = ScenarioCategory::TOOL_MATERIAL;
    pick_vs_sledge.description = "Same stone block, two tools. Sledgehammer should produce "
                                  "wider damage zone with significantly more fragments.";
    pick_vs_sledge.tags = std::span<const char* const>(pick_vs_sledge_tags);
    pick_vs_sledge.seed = 0;
    pick_vs_sledge.version = 1;
    pick_vs_sledge.ci_smoke = true;
    pick_vs_sledge.frames = 20;
    pick_vs_sledge.capture_frame = -1;
    pick_vs_sledge.capture_reason = "final_frame";
    pick_vs_sledge.setup = pick_vs_sledge_setup;
    pick_vs_sledge.tick = pick_vs_sledge_tick;
    pick_vs_sledge.evaluate = pick_vs_sledge_evaluate;
    pick_vs_sledge.auto_gate = pick_vs_sledge_gate;
    pick_vs_sledge.eval_prompt = "Sledge should break wider area than pickaxe. "
                                  "Pick should concentrate force into a narrower crack.";

    register_scenario(pick_vs_sledge);
}
