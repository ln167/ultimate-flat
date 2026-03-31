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
// Scenario: Sledgehammer Strike (visual-first)
// ════════════════════════════════════════════════════════════════
//
// A stone block sitting on brown soil ground. Sledgehammer strikes
// the top. Fragments scatter and fall to the ground. Designed to
// be WATCHED — 180 frames (3 seconds) with visible ground, falling
// debris, and a camera that frames the action.

static const char* sledge_strike_tags[] = {
    "sledgehammer", "stone", "fragmentation", "visual"
};

// Simple hash for deterministic per-bond randomization
static uint32_t hash_u32(uint32_t x) {
    x ^= x >> 16; x *= 0x45d9f3b; x ^= x >> 16; x *= 0x45d9f3b; x ^= x >> 16;
    return x;
}

// Randomize bond yields by ±variation using a seed.
// Makes fracture patterns varied — no two seeds break the same way.
static void randomize_bond_yields(BondSystem& bonds, uint32_t seed, float variation = 0.2f) {
    for (uint32_t b = 0; b < bonds.count; b++) {
        uint32_t h = hash_u32(seed ^ b ^ (bonds.cell_a[b] * 7919) ^ (bonds.cell_b[b] * 6271));
        float t = static_cast<float>(h & 0xFFFF) / 65535.0f; // 0..1
        float scale = 1.0f + variation * (2.0f * t - 1.0f);  // (1-var)..(1+var)
        bonds.yield_force[b] *= scale;
    }
}

static void sledge_strike_setup(ScenarioContext& ctx) {
    // Small cells (0.025m) = lots of voxels = rubble-sized fragments.
    // Block is 32x32x32 = 0.8m cube with 32K cells.
    // Grid is 48x48x48 = 1.2m workspace.
    SimConfig cfg;
    cfg.cell_size = 0.025f;
    cfg.grid_dim = 48;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.num_solver_threads = 0;
    ctx.sim->init(cfg);

    // Soil ground floor
    for (int z = 0; z < 48; z++)
        for (int x = 0; x < 48; x++)
            ctx.sim->grid.set(x, 0, z, {static_cast<uint8_t>(MAT_SOIL), 0,
                              static_cast<uint16_t>(CELL_ACTIVE | CELL_GROUND)});

    // Stone block: 32x32x32 starting at y=1, centered
    for (int z = 8; z < 40; z++)
        for (int y = 1; y < 33; y++)
            for (int x = 8; x < 40; x++)
                ctx.sim->grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});

    // NO rebuild_bonds() here — bonds are generated on-demand when the strike
    // happens via activate_zone(). This avoids 90K bonds for the full 32³ block.
    // Cells exist in the grid for rendering; physics is activated locally.
}

// Sledgehammer scaled for 0.025m cells.
// Force scales with cell_size² (contact area) relative to reference 0.05m:
// 50000 * (0.025/0.05)² = 50000 * 0.25 = 12500N
// Sledgehammer for 0.025m cells. High force to break bonds,
// but fragment velocity is capped at promotion time (MAX_FRAGMENT_SPEED in simulation.cpp).
static const ToolDef SCALED_SLEDGE = {
    ToolDef::DISC,   // contact_shape
    0.08f,           // contact_radius (~3 cells)
    0.0f,            // contact_width
    15000.0f,        // force_magnitude (fractures visibly, fragments don't fly off-screen)
    {0, -1, 0},      // force_direction
    ToolDef::IMPULSE,
    0.0f, -1, 0.0f,
};

static void sledge_strike_tick(ScenarioContext& ctx, int frame) {
    if (frame == 10) {
        // Activate physics zone around the impact point.
        // Radius 8 cells = 16x16x16 zone ≈ ~1200 bonds instead of 90K.
        ctx.sim->activate_zone(24, 32, 24, 8);
        randomize_bond_yields(ctx.sim->bonds, ctx.seed, 0.25f);

        Vec3 center = ctx.sim->grid.cell_center(24, 32, 24);
        // Slight angle (not perfectly vertical) so fragments scatter laterally
        apply_tool(*ctx.sim, SCALED_SLEDGE, center, norm(Vec3{0.15f, -1.0f, 0.1f}));
    }
}

static void sledge_strike_evaluate(ScenarioContext& ctx) {
    int frags = static_cast<int>(ctx.sim->entities.size());
    ctx.metrics.record("fragments", static_cast<float>(frags));
    LOG_INFO("sledge_strike: {} fragments", frags);
}

static GateResult sledge_strike_gate(const ScenarioMetrics& m) {
    GateResult result;
    float frags = m.get("fragments");
    result.pass = (frags >= 3.0f);
    if (result.pass)
        result.summary = std::to_string(static_cast<int>(frags)) + " fragments (gate: >=3)";
    else {
        result.summary = "only " + std::to_string(static_cast<int>(frags)) + " fragments (gate: >=3)";
        result.failed_checks.push_back("too few fragments");
    }
    return result;
}

// ════════════════════════════════════════════════════════════════
// Scenario: Progressive Damage (multi-strike)
// ════════════════════════════════════════════════════════════════
//
// Same stone block on soil. Multiple moderate strikes instead of
// one massive hit. Tests whether damage accumulates and cracks
// propagate between strikes. Realistic: chip → crack → break.

static const char* progressive_tags[] = {
    "pickaxe", "stone", "progressive_damage", "multi_strike", "visual"
};

static void progressive_setup(ScenarioContext& ctx) {
    // Same small cells as sledge_strike for visual consistency
    SimConfig cfg;
    cfg.cell_size = 0.025f;
    cfg.grid_dim = 48;
    cfg.num_substeps = 10;
    cfg.num_iterations = 4;
    cfg.num_solver_threads = 0;
    ctx.sim->init(cfg);

    // Soil ground
    for (int z = 0; z < 48; z++)
        for (int x = 0; x < 48; x++)
            ctx.sim->grid.set(x, 0, z, {static_cast<uint8_t>(MAT_SOIL), 0,
                              static_cast<uint16_t>(CELL_ACTIVE | CELL_GROUND)});

    // Stone block: 32x32x32 centered
    for (int z = 8; z < 40; z++)
        for (int y = 1; y < 33; y++)
            for (int x = 8; x < 40; x++)
                ctx.sim->grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});

    // NO rebuild_bonds() — zone activated on first strike
}

// Custom moderate pickaxe — less force than the standard one
// so it damages rather than instantly shatters.
static const ToolDef MODERATE_PICKAXE = {
    ToolDef::POINT,  // contact_shape
    0.0f,            // contact_radius
    0.0f,            // contact_width
    5000.0f,         // force_magnitude (1/3 of standard pickaxe)
    {0, -1, 0},      // force_direction
    ToolDef::IMPULSE, // mode
    0.0f,            // removal_depth_per_sec
    -1,              // sustained_ticks
    0.0f,            // fragment_scale
};

static void progressive_tick(ScenarioContext& ctx, int frame) {
    // Strike every 60 frames (1 sec apart) — find the CURRENT top surface
    bool should_strike = (frame == 60 || frame == 120 || frame == 180 ||
                          frame == 240 || frame == 300 || frame == 360);
    if (!should_strike) return;

    // Find highest solid cell near center column (x=24, z=24)
    int cx = 24, cz = 24;
    int hit_y = -1;
    for (int y = ctx.sim->config.grid_dim - 1; y >= 0; y--) {
        if (is_solid(static_cast<MaterialId>(ctx.sim->grid.get(cx, y, cz).material_id))) {
            hit_y = y;
            break;
        }
    }
    if (hit_y < 0) return; // nothing left to hit

    // Activate or expand physics zone around the impact
    if (!ctx.sim->zone) {
        ctx.sim->activate_zone(cx, hit_y, cz, 6);
        randomize_bond_yields(ctx.sim->bonds, ctx.seed, 0.25f);
    } else {
        ctx.sim->expand_zone(cx, hit_y, cz, 6);
        randomize_bond_yields(ctx.sim->bonds, ctx.seed + frame, 0.25f);
    }

    Vec3 target = ctx.sim->grid.cell_center(cx, hit_y, cz);
    apply_tool(*ctx.sim, MODERATE_PICKAXE, target, {0, -1, 0});
    LOG_INFO("  strike at frame {} -> cell ({},{},{})", frame, cx, hit_y, cz);
}

static void progressive_evaluate(ScenarioContext& ctx) {
    int frags = static_cast<int>(ctx.sim->entities.size());
    ctx.metrics.record("fragments", static_cast<float>(frags));
    ctx.metrics.record("strikes", 6.0f);
    ctx.metrics.record("force_per_strike", 5000.0f);
    LOG_INFO("progressive: {} fragments from 6 strikes", frags);
}

static GateResult progressive_gate(const ScenarioMetrics& m) {
    GateResult result;
    float frags = m.get("fragments");
    // With progressive damage, we expect at least SOME breaking
    result.pass = (frags >= 1.0f);
    result.summary = std::to_string(static_cast<int>(frags)) + " fragments from 6x 5000N strikes";
    if (!result.pass)
        result.failed_checks.push_back("no fragments after 6 strikes — damage system may not be accumulating");
    return result;
}

// ════════════════════════════════════════════════════════════════
// Registration
// ════════════════════════════════════════════════════════════════

void register_tool_material_scenarios() {
    // ── 1. Automated: Pickaxe vs Sledgehammer comparison ──
    {
        ScenarioDef s{};
        s.id          = "pick_vs_sledge";
        s.name        = "Stone | Pick vs Sledge | Fragment Count";
        s.category    = ScenarioCategory::TOOL_MATERIAL;
        s.material    = "Stone (8x8x8, 0.05m cells)";
        s.tool        = "Pickaxe 15000N vs Sledgehammer 50000N";
        s.environment = "Floating (no ground, headless only)";
        s.test_question = "Does the sledgehammer produce >2x more fragments than the pickaxe?";
        s.description = "Automated comparison. Each tool gets its own simulation. "
                         "Sledge has wider contact (DISC) and higher force.";
        s.tags        = std::span<const char* const>(pick_vs_sledge_tags);
        s.ci_smoke    = true;
        s.frames      = 20;
        s.setup       = pick_vs_sledge_setup;
        s.tick        = pick_vs_sledge_tick;
        s.evaluate    = pick_vs_sledge_evaluate;
        s.auto_gate   = pick_vs_sledge_gate;
        s.eval_prompt = "Sledge should break wider. Pick should concentrate force.";
        register_scenario(s);
    }

    // ── 2. Visual: Single sledgehammer strike ──
    {
        ScenarioDef s{};
        s.id          = "sledge_strike";
        s.name        = "Stone | Sledgehammer | Single Strike";
        s.category    = ScenarioCategory::TOOL_MATERIAL;
        s.material    = "Stone (32x32x32, 0.025m cells, 0.04kg/cell)";
        s.tool        = "Sledgehammer 50000N, DISC contact, single impulse";
        s.environment = "On soil ground (48x48 grid, 1.2m workspace)";
        s.test_question = "Does a single heavy strike look realistic? Do fragments scatter and land naturally?";
        s.description = "One massive sledgehammer hit on a stone block sitting on soil. "
                         "Strike at frame 10. Watch fragments fly and fall.";
        s.tags        = std::span<const char* const>(sledge_strike_tags);
        s.ci_smoke    = true;
        s.frames      = 120;
        s.capture_frame  = 30;
        s.capture_reason = "post_impact";
        s.setup       = sledge_strike_setup;
        s.tick        = sledge_strike_tick;
        s.evaluate    = sledge_strike_evaluate;
        s.auto_gate   = sledge_strike_gate;
        s.eval_prompt = "Do fragments feel heavy? Do they arc and land, or float?";
        register_scenario(s);
    }

    // ── 3. Visual: Repeated pickaxe strikes (progressive damage) ──
    {
        ScenarioDef s{};
        s.id          = "stone_pickaxe_repeated";
        s.name        = "Stone | Pickaxe | 6 Repeated Strikes";
        s.category    = ScenarioCategory::TOOL_MATERIAL;
        s.material    = "Stone (32x32x32, 0.025m cells, 0.04kg/cell)";
        s.tool        = "Pickaxe 5000N, POINT contact, 6 strikes every 1s";
        s.environment = "On soil ground (48x48 grid, 1.2m workspace)";
        s.test_question = "Does damage accumulate across strikes? Do later hits break more than early hits?";
        s.description = "6 moderate pickaxe strikes, dynamically targeting the current top surface. "
                         "Tests progressive fracture: chip → crack → break, not all-or-nothing.";
        s.tags        = std::span<const char* const>(progressive_tags);
        s.ci_smoke    = true;
        s.frames      = 420;
        s.capture_frame  = 400;
        s.capture_reason = "post_all_strikes";
        s.setup       = progressive_setup;
        s.tick        = progressive_tick;
        s.evaluate    = progressive_evaluate;
        s.auto_gate   = progressive_gate;
        s.eval_prompt = "Watch each strike. Does damage build up visually? "
                         "Do later strikes break bigger pieces?";
        register_scenario(s);
    }

    // ── 4. Large boulder: stress-tests solver convergence ──
    // 48x48x48 stone boulder in 64^3 grid. This is where algorithmic improvements
    // (Chebyshev, multigrid, ABD) actually matter — the constraint chain is long
    // enough that baseline GS stalls on low-frequency modes.
    {
        static const char* boulder_tags[] = {"stone", "sledgehammer", "large", "convergence"};

        auto boulder_setup = [](ScenarioContext& ctx) {
            SimConfig cfg;
            cfg.cell_size = 0.05f;   // 5cm cells (standard)
            cfg.grid_dim = 64;       // 3.2m workspace
            cfg.num_substeps = 10;
            cfg.num_iterations = 4;
            cfg.num_solver_threads = 0;
            ctx.sim->init(cfg);

            // Ground
            for (int z = 0; z < 64; z++)
                for (int x = 0; x < 64; x++)
                    ctx.sim->grid.set(x, 0, z, {static_cast<uint8_t>(MAT_SOIL), 0,
                                      static_cast<uint16_t>(CELL_ACTIVE | CELL_GROUND)});

            // Large stone boulder: 40x40x40 block centered in grid
            // That's 64,000 cells — a serious solver workload
            for (int z = 12; z < 52; z++)
                for (int y = 1; y < 41; y++)
                    for (int x = 12; x < 52; x++)
                        ctx.sim->grid.set(x, y, z, {static_cast<uint8_t>(MAT_STONE), 0, CELL_ACTIVE});
        };

        auto boulder_tick = [](ScenarioContext& ctx, int frame) {
            if (frame == 5) {
                // Activate large zone: radius 16 = 32^3 zone ≈ ~30K+ bonds
                ctx.sim->activate_zone(32, 40, 32, 16);
                randomize_bond_yields(ctx.sim->bonds, ctx.seed, 0.20f);

                // Heavy sledgehammer strike from above
                Vec3 center = ctx.sim->grid.cell_center(32, 40, 32);
                apply_tool(*ctx.sim, SCALED_SLEDGE, center, norm(Vec3{0.1f, -1.0f, 0.05f}));
            }
            if (frame == 60) {
                // Second strike — different angle, tests crack propagation from existing damage
                if (ctx.sim->zone) {
                    ctx.sim->expand_zone(28, 38, 28, 12);
                    Vec3 center = ctx.sim->grid.cell_center(28, 38, 28);
                    apply_tool(*ctx.sim, SCALED_SLEDGE, center, norm(Vec3{-0.2f, -0.8f, 0.15f}));
                }
            }
        };

        auto boulder_evaluate = [](ScenarioContext& ctx) {
            int frags = static_cast<int>(ctx.sim->entities.size());
            ctx.metrics.record("fragments", static_cast<float>(frags));
            ctx.metrics.record("bonds_remaining", static_cast<float>(ctx.sim->bonds.count));
            int broken = 0;
            for (uint32_t b = 0; b < ctx.sim->bonds.count; b++)
                if (ctx.sim->bonds.broken[b]) broken++;
            ctx.metrics.record("bonds_broken", static_cast<float>(broken));
            LOG_INFO("boulder_strike: {} fragments, {} bonds ({} broken)",
                     frags, ctx.sim->bonds.count, broken);
        };

        auto boulder_gate = [](const ScenarioMetrics& m) -> GateResult {
            GateResult g;
            float frags = m.get("fragments", 0.0f);
            if (frags < 2.0f) {
                g.pass = false;
                g.summary = "boulder should produce at least 2 fragments";
                g.failed_checks.push_back("fragments >= 2");
            } else {
                g.summary = "boulder produced " + std::to_string(static_cast<int>(frags)) + " fragments";
            }
            return g;
        };

        ScenarioDef s{};
        s.id          = "boulder_strike";
        s.name        = "Large Boulder | Sledgehammer | Two Strikes";
        s.category    = ScenarioCategory::TOOL_MATERIAL;
        s.material    = "Stone (40x40x40, 0.05m cells, 64K cells)";
        s.tool        = "Sledgehammer, two strikes at different angles";
        s.environment = "On soil ground (64x64 grid, 3.2m workspace)";
        s.test_question = "Does solver converge on a large grid? Do algorithmic improvements show?";
        s.description = "Large boulder with two sledgehammer strikes. Tests solver convergence "
                         "across long constraint chains. This is where Chebyshev/multigrid matter.";
        s.tags        = std::span<const char* const>(boulder_tags);
        s.ci_smoke    = false; // too slow for CI
        s.frames      = 120;
        s.capture_frame  = 80;
        s.capture_reason = "post_second_strike";
        s.setup       = boulder_setup;
        s.tick        = boulder_tick;
        s.evaluate    = boulder_evaluate;
        s.auto_gate   = boulder_gate;
        s.eval_prompt = "Does the boulder break realistically? Do fragments feel heavy?";
        register_scenario(s);
    }
}
