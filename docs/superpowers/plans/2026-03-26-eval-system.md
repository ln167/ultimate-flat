# MFD Visual Evaluation System — Implementation Plan

**Spec:** `docs/superpowers/specs/2026-03-26-eval-system-design.md`
**Strategy:** Thinnest end-to-end slice first (headless), then visual layer, then scale out.

---

## Phase 1A: Headless End-to-End (no UI, no SDL window)

### Task 1: Scenario core types + JSON writer
- Create `src/eval/scenario.h` with all types from spec Section 1:
  - `ScenarioCategory` enum
  - `ScenarioMetrics` (unordered_map-based)
  - `GateResult` struct
  - `RunnerStatus` enum
  - `ScenarioContext` struct with abort()
  - `ScenarioDef` struct with all fields including `ci_smoke` flag
- `scenario_hash` computed from `hash(id + version + seed + frames + category)` — stable across builds. **NOT** from function pointers (ASLR/link order makes those unstable).
- `constexpr int EVAL_VERSION = 1;` in `src/eval/scenario.h`
- Create `src/eval/scenario.cpp` with registry:
  - `register_scenario()`, `all_scenarios()`, `find_scenario()`, `find_by_category()`, `find_by_tag()`
  - `compute_scenario_hash()` using stable identity fields
- Create `src/eval/eval_tags.h` with predefined tag constants
- Create `src/eval/json_writer.h` — minimal JSON writer utility (~100 lines):
  - `JsonWriter` class wrapping a FILE*
  - `begin_object()`, `end_object()`, `begin_array()`, `end_array()`
  - `key(const char*)`, `value_string(const char*)`, `value_int(int)`, `value_float(float)`, `value_bool(bool)`, `value_null()`
  - `escape_string()` handles quotes, newlines, backslashes, control chars, UTF-8 passthrough
  - No external dependency. Correct by construction.
- Add `eval` library to CMakeLists.txt (links `mfd`)
- Verify: compiles, registry can store and retrieve a scenario def, JsonWriter produces valid JSON with special characters

**Files:** `src/eval/scenario.h`, `src/eval/scenario.cpp`, `src/eval/eval_tags.h`, `src/eval/json_writer.h`, `CMakeLists.txt`

### Task 2: Building blocks — core subset
- Create `src/eval/scenario_blocks.h` and `src/eval/scenario_blocks.cpp`
- Implement the minimum blocks needed for pick_vs_sledge:
  - `spawn_ground()`
  - `spawn_block()` — returns stable block_id, sets topology_dirty
  - `rebuild()` — calls sim.rebuild_bonds(), clears topology_dirty
  - `strike_center()` — applies tool at center of tracked block
  - `step_frames()` — advances sim N frames, aborts on NaN
  - `count_fragments_from()` — needs `track_region()` for source tracking
  - `track_region()` — snapshots which cells belong to a block_id
  - `any_nan()` — safety check
- Internal: block_id → cell range mapping stored in ScenarioContext (add `tracked_blocks` map)
- Verify: can set up an 8^3 stone block, strike it, count fragments

**Files:** `src/eval/scenario_blocks.h`, `src/eval/scenario_blocks.cpp`, update `src/eval/scenario.h` if ScenarioContext needs tracked_blocks

### Task 3: First scenario — pick_vs_sledge
- Create `src/eval/scenarios/tool_material.h` and `src/eval/scenarios/tool_material.cpp`
- Implement `pick_vs_sledge` scenario:
  - `setup`: spawn_ground + spawn two side-by-side 8^3 stone blocks + track_region each + rebuild
  - `tick`: frame 0 → strike_center block A with PICKAXE, strike_center block B with SLEDGEHAMMER
  - `evaluate`: count_fragments_from each region, record metrics
  - `auto_gate`: sledge frags > 2x pickaxe frags (ratio threshold, NOT exact counts)
  - metadata: id, name, category=TOOL_MATERIAL, tags, description, eval_prompt, 20 frames, ci_smoke=true
- Register in a `register_all_scenarios()` function
- Verify: headless run produces reasonable metrics (sledge > 2x pick), auto_gate returns PASS

**Files:** `src/eval/scenarios/tool_material.h`, `src/eval/scenarios/tool_material.cpp`, `src/eval/scenarios/register.h`

### Task 4: Session log writer
- Create `src/eval/session_log.h` and `src/eval/session_log.cpp`
- `EvalSession` struct holding session metadata + vector of `EvalRecord`
- `EvalRecord`: scenario_id, version, hash, category, seed, runner_status, abort_reason, verdict, tags, notes, auto_gate (GateResult), metrics (map), capture (frame+reason), timing, artifacts (map<string,string>)
- `begin_session()` — creates timestamped directory under `test_results/eval_sessions/`, starts wall-clock timer
- `record_evaluation()` — appends to session
- `write_session()` — writes session.json using `JsonWriter` (proper escaping for all string fields)
- `get_session_dir()` — returns path for screenshot/artifact saving
- `build_type` and `git_hash` populated from `ENGINE_BUILD_TYPE` and `ENGINE_BUILD_GIT_HASH` (engine/build_info.h)
- `git_dirty` detected at runtime via `_popen("git status --porcelain")` on Windows (`popen` on POSIX) at session start — accurate even if tree changed after build. If git is not available or the command fails, defaults to `"unknown"` rather than crashing. Wrapped in a small helper: `bool detect_git_dirty()` that returns false on failure.
- `duration_sec` tracked via wall-clock timer: start at `begin_session()`, record at `write_session()`
- Verify: write a session with one evaluation containing special chars in notes (quotes, newlines), read back JSON, validate it parses correctly and schema matches spec

**Files:** `src/eval/session_log.h`, `src/eval/session_log.cpp`

### Task 5: Eval runner — headless mode
- Create `src/eval/eval_main.cpp` — the `mfd_eval` entry point
- Add `mfd_eval` executable target to CMakeLists.txt (links eval, mfd, engine_core — NO SDL, NO ImGui for headless)
- Parse command-line args: `--headless`, `--scenario <id>`, `--all`, `--category <cat>`
- Headless mode:
  - No SDL window, no renderer
  - Iterate selected scenarios
  - For each: create Simulation + ScenarioContext, call setup(), loop tick() + sim.step(), call evaluate(), call auto_gate()
  - Write session.json with verdict="unreviewed"
  - Print summary to stdout
- Verify: `mfd_eval --headless --scenario pick_vs_sledge` produces correct session.json with valid JSON, parseable by Python

**Files:** `src/eval/eval_main.cpp`, `CMakeLists.txt`

**Milestone: headless feedback loop works end-to-end. No UI needed.**

---

## Phase 1B: Visual Layer

### Task 6: Add ImGui dependency
- Fetch imgui (v1.91+) via CMake FetchContent or git subtree
- Add imgui SDL3 + SDL_Renderer backend files
- Create `CMakeLists.txt` target for imgui that links SDL3
- Verify: build succeeds, blank ImGui window renders over SDL viewport

**Files:** `CMakeLists.txt`, `third_party/` or FetchContent in cmake

### Task 7: Screenshot capture
- Create `src/eval/screenshot.h` and `src/eval/screenshot.cpp`
- `capture_screenshot(SDL_Renderer*, const char* path)` — uses `SDL_RenderReadPixels` to get pixel data, writes PNG
- PNG writing: use `stb_image_write.h` (single header)
- Verify: captures a frame from the sim viewport, saves readable PNG to disk

**Files:** `src/eval/screenshot.h`, `src/eval/screenshot.cpp`, `third_party/stb_image_write.h`

### Task 8: Eval runner — visual mode with ImGui
- Extend eval_main.cpp with SDL window + ImGui initialization (conditionally, only when not `--headless`)
- Implement the full lifecycle from spec Section 3:
  - **Menu screen**: ImGui list of scenarios grouped by category, show previous verdict, filter controls
  - **Run phase**: SDL viewport renders sim (reuse main game render code — extract render functions to shared location if needed), HUD overlay, frame counter, progress bar.
  - **Screenshot capture**: Two modes:
    - **Static**: `capture_frame` known in ScenarioDef → screenshot taken during run at that frame. This is the default and common path.
    - **Dynamic**: scenario calls `ctx.mark_capture(frame, reason)` during `evaluate()` → runner re-creates Simulation with same SimConfig, same seed, replays same setup() + tick() sequence to reach the target frame, then captures screenshot. Determinism guarantee: same seed + same ScenarioDef + same tick() scripted inputs = identical sim state. The runner must NOT use any external state (clock, random, user input) during replay — only the scenario's own scripted actions.
  - **Eval screen**: Split layout. Left: frozen viewport + metrics table + GateResult (structured failure reasons, not just PASS/FAIL). Right: ImGui panel with verdict buttons (GOOD→"pass" / WRONG→"fail" / SKIP→"skip" in JSON), quick-tag toggles, InputTextMultiline for short notes, eval_prompt text, replay button. **'E' hotkey** opens temp file in `$EDITOR` for long notes (like `git commit` without `-m`).
  - **Record**: save evaluation + screenshot, advance to next or return to menu
  - **Summary screen**: table of all evaluations, export info
- The sim viewport rendering should share code with main.cpp (extract `draw_wireframe_box`, `draw_filled_triangles`, `extract_surface_mesh`, `extract_entity_mesh`, orbit camera, raycasting into shared files if not already)
- Update CMakeLists.txt: `mfd_eval` links SDL3 + imgui when visual mode is available
- Verify: can run a scenario visually, see the sim, enter verdict + tags + notes, session.json saved correctly with screenshot

**Files:** `src/eval/eval_main.cpp`, `src/eval/eval_ui.h`, `src/eval/eval_ui.cpp`, potentially refactor render code out of main.cpp

**Milestone: full visual eval loop works. Human-in-the-loop feedback cycle is complete.**

---

## Phase 2: Scale Out

### Task 9: Remaining building blocks
- `spawn_entity()` — detached block that auto-promotes, returns stable entity_id
- `strike_at()` — explicit targeting by block_id + local offset
- `place_tool()` / `remove_tool()` — sustained forces
- `launch_entity()` / `drop_entity()` — entity manipulation
- `find_entity()` — resolve entity_id to current index
- `count_broken_bonds()`
- `max_entity_drift()` / `max_penetration()`
- `settle()` — returns SettleResult
- Verify: each block works in isolation via a small test

**Files:** `src/eval/scenario_blocks.h`, `src/eval/scenario_blocks.cpp`

### Task 10: All tool-material scenarios
- `shale_vs_stone` — pickaxe on shale (layered break) vs stone (uniform)
- `wedge_splitting` — sustained wedge force propagates crack
- `drill_removal` — drill removes cells along strike direction
- `wood_grain` — cross-grain vs along-grain fragment count difference
- Each with: metadata, setup, tick, evaluate, auto_gate (ratio/range thresholds, not exact counts), eval_prompt
- Verify: headless run, all auto_gates pass

**Files:** `src/eval/scenarios/tool_material.cpp`

### Task 11: Rigid body scenarios
- `block_drop` — stone falls, settles on ground, no jitter
- `stack_4` — four blocks stacked, stable for warmup_frames=300
- `boulder_impact` — boulder launched at stack, demotion + fragmentation
- Verify: headless run, all auto_gates pass

**Files:** `src/eval/scenarios/rigid_body.h`, `src/eval/scenarios/rigid_body.cpp`

### Task 12: End-to-end scenarios
- `full_pipeline` — carve → promote → stack → impact (adapted from scene_1)
- `stacking_benchmark` — scripted scene_2 as eval scenario
- Verify: headless run, all auto_gates pass

**Files:** `src/eval/scenarios/end_to_end.h`, `src/eval/scenarios/end_to_end.cpp`

### Task 13: Recheck mode + comparison tool
- Implement `--recheck <session_timestamp>` — reads previous session.json, re-runs only fail/skip/unreviewed scenarios
- Create `tools/eval_compare.py`:
  - Takes two session directories
  - Shows flipped verdicts (fail→pass, pass→fail)
  - Metric deltas
  - Side-by-side screenshot paths
- Verify: recheck mode runs correct subset, comparison tool produces readable output

**Files:** `src/eval/eval_main.cpp`, `tools/eval_compare.py`

### Task 14: CI smoke test integration
- Add a doctest test file `tests/test_eval_headless.cpp`
- Runs only scenarios where `ci_smoke = true`, verifies all auto_gates pass
- This is the "small F" — same scenarios, same gates, no window, runs in CI
- Full batch (`mfd_eval --headless --all`) is a separate target / nightly run, not in default ctest
- Verify: `ctest` runs smoke eval scenarios alongside existing 82 tests without slowing CI

**Files:** `tests/test_eval_headless.cpp`, `tests/CMakeLists.txt`

---

## Phase 3: Polish

### Task 15: Render code extraction
- Extract shared rendering functions from main.cpp into `src/render/`:
  - `draw_wireframe_box()`, `draw_filled_triangles()`, `OrbitCamera`, `raycast_grid()`, `extract_surface_mesh()`, `extract_entity_mesh()`
- Both main game and eval runner link the same render code
- Verify: main game still works identically, eval runner uses same render functions

**Files:** `src/render/renderer.h`, `src/render/renderer.cpp`, update `src/main.cpp`

### Task 16: Session history in menu
- Menu loads all previous sessions from `test_results/eval_sessions/`
- Shows most recent verdict per scenario (color-coded)
- Shows trend: was this scenario pass→fail (regression) or fail→pass (fixed)?
- Verify: menu correctly reflects historical data

**Files:** `src/eval/eval_ui.cpp`

---

## Dependency Graph

```
Phase 1A (headless — no UI):
Task 1 (Core types + JSON writer)
  ├── Task 2 (Blocks) ── Task 3 (First scenario) ──┐
  └── Task 4 (Session log) ─────────────────────────┤
                                                     └── Task 5 (Headless runner)
                                                         ★ MILESTONE: headless e2e

Phase 1B (visual — needs SDL + ImGui):
Task 6 (ImGui) ──────┐
Task 7 (Screenshot) ──┤
                      └── Task 8 (Visual runner)
                          ★ MILESTONE: full eval loop
                          requires Phase 1A complete

Phase 2 (scale out):
Task 9 (More blocks) ──┬── Task 10 (Tool scenarios)
                       ├── Task 11 (Rigid body scenarios)
                       └── Task 12 (E2E scenarios)
Task 13 (Recheck + compare)
Task 14 (CI smoke test)

Phase 3 (polish):
Task 15 (Render extraction)
Task 16 (Session history)
```

## Critical Path

**Phase 1A: Task 1 → Task 2 → Task 3 → Task 4 → Task 5** gets headless working. No UI dependency.
**Phase 1B: Task 6 + Task 7 → Task 8** adds visual mode. Can start in parallel with Phase 1A tasks 4-5.
Everything after that is scaling out scenarios.

## Verification Criteria

| Task | Done When |
|------|-----------|
| 1 | Scenario registered/found by ID/category. JsonWriter produces valid JSON with quotes/newlines in strings |
| 2 | spawn_block + strike + count_fragments works in isolation |
| 3 | pick_vs_sledge: sledge frags > 2x pickaxe frags, auto_gate PASS |
| 4 | session.json written with correct schema, special chars in notes parse correctly |
| 5 | `mfd_eval --headless --scenario pick_vs_sledge` → valid JSON, correct schema |
| 6 | ImGui demo window renders over SDL viewport |
| 7 | PNG screenshot captured from SDL renderer, viewable |
| 8 | Full visual loop: menu → run → eval → record → session.json + screenshot |
| 9 | All blocks work, entity_id stable across promote/demote |
| 10 | 5 tool-material scenarios, all auto_gates PASS headless |
| 11 | 3 rigid body scenarios, all auto_gates PASS headless |
| 12 | 2 end-to-end scenarios, all auto_gates PASS headless |
| 13 | Recheck re-runs only failed, compare shows deltas |
| 14 | `ctest` runs smoke scenarios without slowing CI |
| 15 | Main game renders identically, eval runner shares code |
| 16 | Menu shows historical verdicts per scenario |
