# MFD Visual Evaluation System — Design Spec

**Date:** 2026-03-26
**Status:** Locked
**Approach:** C + E + small F (C++ registry, composable blocks, test-framework gates)

## Purpose

Two-layer testing for MFD physics:

| Layer | Catches | Who | Exists? |
|-------|---------|-----|---------|
| **Automated correctness** | Crashes, force ratios, mass conservation, regressions | CI / headless | Yes (82 tests) |
| **Human-evaluated realism** | "Looks wrong", "feels floaty", "fragments too dusty" | Developer, visually | **This system** |

Automated gates say PASS at 0.168mm drift. The human eye catches the wobble. Both layers are needed.

---

## 1. Scenario Definition & Registry

### ScenarioDef

```cpp
// src/eval/scenario.h

enum class ScenarioCategory : uint8_t {
    TOOL_MATERIAL,
    RIGID_BODY,
    END_TO_END,
    REGRESSION,   // "this used to look wrong, verify it's fixed"
};

struct ScenarioMetrics {
    std::unordered_map<std::string, float> values;
    void record(const std::string& name, float val) { values[name] = val; }
    float get(const std::string& name, float fallback = 0.0f) const;
};

struct GateResult {
    bool pass;
    std::string summary;                    // "frag ratio 3.03x (gate: >2.0x)"
    std::vector<std::string> failed_checks; // individual failures
};

enum class RunnerStatus : uint8_t {
    COMPLETED,
    ABORTED_NAN,
    ABORTED_TIMEOUT,
    ABORTED_BLOWUP,    // entity count or bond count explosion
    HEADLESS_ONLY,
};

struct ScenarioContext {
    Simulation* sim;
    ScenarioMetrics metrics;
    int current_frame = 0;
    int total_frames = 0;
    bool topology_dirty = false;   // blocks set this; runner/scenario rebuilds explicitly
    RunnerStatus status = RunnerStatus::COMPLETED;
    std::string abort_reason;

    void abort(RunnerStatus s, const std::string& reason) {
        status = s;
        abort_reason = reason;
    }
};

struct ScenarioDef {
    // Identity
    const char* id;                         // "pick_vs_sledge"
    const char* name;                       // "Pickaxe vs Sledgehammer"
    ScenarioCategory category;
    const char* description;
    std::span<const char* const> tags;

    // Reproducibility
    uint32_t seed = 0;                      // deterministic RNG seed (0 = none)
    uint16_t version = 1;                   // manual bump for major logic changes
    // scenario_hash computed from hash(id + version + seed + frames + category).
    // Stable across builds — NOT based on function pointers (ASLR/link order unstable).
    bool ci_smoke = false;          // include in CI smoke test subset

    // Timing
    int warmup_frames = 0;                  // run headlessly before visual starts
    int frames;                             // main simulation frames
    int capture_frame = -1;                 // frame to freeze for eval (-1 = last)
    int capture_window = 1;                 // frames around capture_frame for scrubbing
    const char* capture_reason = "final_frame"; // "final_frame", "impact_frame", "max_fragments_frame"

    // Functions
    void (*setup)(ScenarioContext&);
    void (*tick)(ScenarioContext&, int frame);
    void (*evaluate)(ScenarioContext&);     // computes metrics. Pure measurement. No judgment.
    GateResult (*auto_gate)(const ScenarioMetrics&); // judges metrics. No side effects.

    // Human eval guidance
    const char* eval_prompt;                // "Sledge should break wider than pickaxe"
};
```

### Registry

```cpp
void register_scenario(const ScenarioDef& def);
const std::vector<ScenarioDef>& all_scenarios();
const ScenarioDef* find_scenario(const char* id);
std::vector<const ScenarioDef*> find_by_category(ScenarioCategory cat);
std::vector<const ScenarioDef*> find_by_tag(const char* tag);
```

### Contracts

- `setup()` builds world state. May set `topology_dirty`.
- `tick(ctx, frame)` runs per-frame scripted actions. May set `topology_dirty`.
- `evaluate()` reads final state, calls `metrics.record()`. Pure measurement.
- `auto_gate()` reads metrics, returns `GateResult`. Pure judgment. No side effects.
- Topology rebuild is always explicit — never hidden inside blocks or runner.

---

## 2. Composable Building Blocks

```cpp
// src/eval/scenario_blocks.h
namespace blocks {

// ── World Setup ──
// Returns a stable block_id for targeting
uint32_t spawn_block(ScenarioContext& ctx, MaterialId mat,
                     int sx, int sy, int sz,
                     int x0, int y0, int z0);

void spawn_ground(ScenarioContext& ctx, MaterialId mat = MAT_STONE);

// Spawns block detached from ground. Returns stable entity_id after promotion.
uint32_t spawn_entity(ScenarioContext& ctx, MaterialId mat,
                      int sx, int sy, int sz, Vec3 world_pos);

// Explicit topology rebuild — call after all spawns/carves are done
void rebuild(ScenarioContext& ctx);

// ── Tool Actions ──
void strike_at(ScenarioContext& ctx, const ToolDef& tool,
               uint32_t block_id, Vec3 local_offset, Vec3 dir);

// Convenience: strikes center of a given block
void strike_center(ScenarioContext& ctx, const ToolDef& tool,
                   uint32_t block_id, Vec3 dir = {0,-1,0});

// Sustained tool — returns force_id for later removal
uint32_t place_tool(ScenarioContext& ctx, const ToolDef& tool,
                    Vec3 pos, Vec3 dir);

void remove_tool(ScenarioContext& ctx, uint32_t force_id);

// ── Entity Actions ──
void launch_entity(ScenarioContext& ctx, uint32_t entity_id,
                   Vec3 target, float speed);

void drop_entity(ScenarioContext& ctx, uint32_t entity_id);

// Resolve entity_id to current index (-1 if demoted/gone)
int find_entity(ScenarioContext& ctx, uint32_t entity_id);

// ── Measurement ──
// Track a source region at setup time for fragment counting
uint32_t track_region(ScenarioContext& ctx, uint32_t block_id);

// Count entities that originated from tracked region
int count_fragments_from(ScenarioContext& ctx, uint32_t region_id);

int count_broken_bonds(ScenarioContext& ctx);
float max_entity_drift(ScenarioContext& ctx);
float max_penetration(ScenarioContext& ctx);
bool any_nan(ScenarioContext& ctx);

// ── Flow Control ──
struct SettleResult {
    float max_drift;
    float max_penetration;
    float final_kinetic_energy;
    bool converged;
    int frames_to_settle;
};

void step_frames(ScenarioContext& ctx, int n);  // aborts on NaN
SettleResult settle(ScenarioContext& ctx, int max_frames = 60,
                    float drift_threshold = 0.001f);

}  // namespace blocks
```

### Building Block Contracts

- Every block takes `ScenarioContext&` as first arg.
- Topology-changing blocks set `ctx.topology_dirty = true`. They never call `rebuild_bonds()`.
- `rebuild()` is called explicitly by the scenario author when ready.
- `step_frames()` checks for NaN/abort each frame.
- IDs returned by `spawn_block`, `spawn_entity`, `track_region` are stable across promote/demote.
- Measurement blocks are pure reads.

---

## 3. Eval Runner Application

### Binary: `mfd_eval`

Separate executable from the main game. Links `mfd` library + new `eval` library.

### Modes

| Mode | Command | Behavior |
|------|---------|----------|
| Menu | `mfd_eval` | SDL window, scenario picker, run + evaluate interactively |
| Run All | `mfd_eval --all` | Run every scenario, pause for eval on each |
| Single | `mfd_eval --scenario pick_vs_sledge` | Run one scenario |
| Filter | `mfd_eval --category tool_material` | Run all in category |
| Recheck | `mfd_eval --recheck 2026-03-26_143000` | Re-run FAIL/SKIP from previous session |
| Headless | `mfd_eval --headless` | No window, auto_gates only, output JSON |

### Lifecycle (menu mode)

```
STARTUP
  → SDL init (window + renderer)
  → ImGui init (SDL3 + SDL_Renderer backend)
  → Register all scenarios
  → Load previous session results for status display
  → Show menu

MENU
  → ImGui scenario list grouped by category
  → Each card: name, description, tags, previous verdict
  → Filter by category/tag/status
  → Click or Enter to run

WARMUP (if warmup_frames > 0)
  → Sim runs headlessly, progress bar shown
  → Abort check each frame

RUN
  → SDL viewport renders sim each frame (same renderer as main game)
  → tick(ctx, frame) called each frame
  → HUD overlay: frame counter, perf bars, scenario info
  → Abort check each frame (NaN, blowup, timeout)
  → Screenshot auto-captured at capture_frame

EVALUATE
  → evaluate(ctx) called — computes metrics
  → auto_gate(metrics) called — gets GateResult
  → Viewport frozen on capture_frame
  → ImGui eval panel:
    - Left: frozen viewport + metrics table + GateResult display
    - Right: GOOD / WRONG / SKIP buttons
    - Quick tags (predefined, click to toggle)
    - Notes input (ImGui InputTextMultiline)
    - eval_prompt shown as guidance text
    - 'E' hotkey: open temp file in $EDITOR for long notes
    - Replay button to re-run

RECORD
  → Append evaluation to session data
  → Save screenshot PNG
  → Return to menu (or next scenario in --all mode)

SESSION END
  → Write session.json + all artifacts to session directory
  → Print summary to terminal
  → Show summary screen in ImGui
```

### UI Technology

- **ImGui** (with SDL3 + SDL_Renderer backend) for all eval UI
- **Raw SDL3 renderer** for the 3D sim viewport (same code as main game)
- ImGui renders over/beside the viewport
- No other UI dependencies

### What the Runner Does NOT Do

- No 3D camera control during eval (frozen viewport + capture_window scrubbing only)
- No scenario editing at runtime
- No save/load of simulation state
- No network

---

## 4. Feedback Log Format

### Directory Structure

```
test_results/
  eval_sessions/
    2026-03-26_143000/
      session.json
      pick_vs_sledge_frame20.png
      wood_grain_frame20.png
      ...
```

One directory per session. Timestamp is directory name (sortable, unique).

### session.json Schema

```json
{
  "session": {
    "timestamp": "2026-03-26T14:30:00",
    "duration_sec": 522,
    "build_type": "Release",
    "git_hash": "a1b2c3d",
    "git_dirty": true,
    "eval_version": 1
  },
  "summary": {
    "total": 10,
    "pass": 6,
    "fail": 2,
    "skip": 1,
    "unreviewed": 1,
    "abort": 0,
    "auto_gate_failures": 1
  },
  "evaluations": [
    {
      "scenario_id": "pick_vs_sledge",
      "scenario_version": 1,
      "scenario_hash": "a3f8c912",
      "category": "tool_material",
      "seed": 0,

      "runner_status": "completed",
      "abort_reason": null,

      "verdict": "pass",
      "tags": ["looks_realistic"],
      "notes": "Fragment sizes feel right.",

      "auto_gate": {
        "pass": true,
        "summary": "frag ratio 3.03x (gate: >2.0x)",
        "failed_checks": []
      },

      "metrics": {
        "frags_pick": 38,
        "frags_sledge": 115,
        "broken_bonds": 247,
        "frame_ms_avg": 7.3
      },

      "capture": {
        "frame": 20,
        "reason": "final_frame"
      },

      "timing": {
        "warmup_ms": 0,
        "sim_ms": 1240,
        "total_frames": 20
      },

      "artifacts": {
        "screenshot": "pick_vs_sledge_frame20.png"
      }
    }
  ]
}
```

### Schema Decisions

- `scenario_hash` — computed from `hash(id + version + seed + frames + category)`. Stable across builds (NOT function pointers — ASLR makes those unstable). Catches config changes even without manual version bump.
- `runner_status` — one of `completed`, `aborted_nan`, `aborted_timeout`, `aborted_blowup`, `headless_only`. Distinct from human `verdict`.
- `verdict` — one of `pass`, `fail`, `skip`, `unreviewed`. Headless mode writes `unreviewed`, never `null`.
- `capture.frame` + `capture.reason` — ties screenshot to known moment (`final_frame`, `impact_frame`, `max_fragments_frame`).
- `artifacts` — extensible object. Starts with `screenshot`. Can later add `metrics_csv`, `replay_path`, multiple screenshots.
- `auto_gate` — full object with structured failure reasons, not just pass/fail.
- `git_hash` + `git_dirty` — ties session to exact code state.

### Tag Vocabulary

Predefined list maintained in code (single source of truth for UI buttons):

```cpp
// src/eval/eval_tags.h
namespace eval_tags {
    constexpr const char* LOOKS_REALISTIC     = "looks_realistic";
    constexpr const char* FRAGMENTS_TOO_SMALL = "fragments_too_small";
    constexpr const char* FRAGMENTS_TOO_BIG   = "fragments_too_big";
    constexpr const char* NOT_ENOUGH_BREAKING = "not_enough_breaking";
    constexpr const char* TOO_MUCH_BREAKING   = "too_much_breaking";
    constexpr const char* FLOATY_NO_WEIGHT    = "floaty_no_weight";
    constexpr const char* JITTER_UNSTABLE     = "jitter_unstable";
    constexpr const char* PENETRATION         = "penetration";
    constexpr const char* WRONG_DIRECTION     = "wrong_direction";
    constexpr const char* TOO_SLOW            = "too_slow";
    constexpr const char* TOO_FAST            = "too_fast";
    constexpr const char* POPS_OR_TELEPORTS   = "pops_or_teleports";
    constexpr const char* SEAMS_VISIBLE       = "seams_visible";
    constexpr const char* SETTLED_WRONG       = "settled_wrong";
    constexpr const char* GOOD_ENOUGH         = "good_enough_for_now";

    constexpr const char* ALL[] = { /* all of the above */ };
}
```

Stored as strings in JSON — new tags can be typed freely in notes, canonical list just populates UI buttons.

---

## 5. Comparison Tooling

```bash
# Compare two sessions
python tools/eval_compare.py test_results/eval_sessions/2026-03-26_143000 \
                              test_results/eval_sessions/2026-03-26_160000
```

Output: scenarios that flipped (fail→pass, pass→fail), metric deltas, side-by-side screenshot paths.

---

## 6. Claude Integration Workflow

```
1. Claude implements physics change
2. Claude runs automated tests (82 tests, must pass)
3. Developer runs: mfd_eval --all (or --recheck <session>)
4. Developer evaluates each scenario visually
5. Session saved to test_results/eval_sessions/
6. Developer tells Claude: "read the latest eval session"
7. Claude reads session.json, filters verdict=="fail",
   reads tags + notes + metrics + screenshots
8. Claude iterates → back to step 1
```

---

## 7. Implementation Slice Strategy

Thinnest end-to-end slice first:

1. One scenario (`pick_vs_sledge`)
2. One auto gate (fragment ratio > 2.0x)
3. One screenshot capture
4. One human verdict (GOOD/WRONG/SKIP + notes)
5. One saved `session.json`

If that works cleanly, the rest is scaling out, not inventing.
