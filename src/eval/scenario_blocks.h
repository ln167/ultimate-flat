#pragma once
// Composable building blocks for scenario authoring.
// Every block takes ScenarioContext& as first arg.
// Topology-changing blocks set ctx.topology_dirty — never call rebuild_bonds() internally.
// See: docs/superpowers/specs/2026-03-26-eval-system-design.md Section 2.

#include "eval/scenario.h"
#include "mfd/tool.h"

namespace blocks {

// ── World Setup ──

// Fills y=0 layer with material. Sets topology_dirty.
void spawn_ground(ScenarioContext& ctx, MaterialId mat = MAT_STONE);

// Fills a rectangular block. Returns stable block_id. Sets topology_dirty.
uint32_t spawn_block(ScenarioContext& ctx, MaterialId mat,
                     int sx, int sy, int sz,
                     int x0, int y0, int z0);

// Explicit topology rebuild — call after all spawns/carves are done.
void rebuild(ScenarioContext& ctx);

// ── Tool Actions ──

// Strike center of a tracked block.
void strike_center(ScenarioContext& ctx, const ToolDef& tool,
                   uint32_t block_id, Vec3 dir = {0, -1, 0});

// ── Measurement ──

// Snapshot a block's AABB for fragment counting.
uint32_t track_region(ScenarioContext& ctx, uint32_t block_id);

// Count entities whose center falls within a tracked region's AABB.
int count_fragments_from(ScenarioContext& ctx, uint32_t region_id);

// Check for NaN in all solver positions and entity positions.
bool any_nan(ScenarioContext& ctx);

// ── Flow Control ──

// Advance simulation N frames. Calls sim.step(1/60) each frame.
// Aborts on NaN detection.
void step_frames(ScenarioContext& ctx, int n);

} // namespace blocks
