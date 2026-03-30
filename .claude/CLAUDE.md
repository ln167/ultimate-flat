# Instructions for Claude

## Project: Ultimate Flat (C++23)

Game project using ultimate-engine subtree.

## Build Commands
- Debug: `cmake -B build/debug -DCMAKE_BUILD_TYPE=Debug && cmake --build build/debug`
- Release: `cmake -B build/release -DCMAKE_BUILD_TYPE=Release && cmake --build build/release`
- Engine tests: `cmake -B build/debug -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON && cmake --build build/debug && ctest --test-dir build/debug`

## Engine Subtree
`engine/` is a git subtree from ultimate-engine.
- Link: `engine_core` (provides profiler, math, jobs, pool, queue, logging, asserts, test report)
- Update: `git subtree pull --prefix=engine <url> main --squash`

## What Engine Provides
When you link `engine_core`, you get:
- `game_math.h` — Vec2, Vec3, Int3, Quat, AABB, Ray + operations
- `jobs.h` — Thread pool with submit/complete/help_until
- `pool.h` — Fixed-capacity object pool
- `fixed_queue.h` — Fixed-capacity circular queue
- `log.h` — LOG_TRACE/DEBUG/INFO/WARN/ERROR/CRITICAL macros (spdlog)
- `engine_assert.h` — ENGINE_ASSERT (Debug only), ENGINE_VERIFY (always evaluates)
- `test_report.h` — Frame timing, named counters, JSON output
- `build_info.h` — ENGINE_BUILD_GIT_HASH, ENGINE_BUILD_TYPE
- `profiler.h` — RDTSC zone profiling (PROFILE_FUNCTION, PROFILE_SCOPE)

## Work Standards

### No "future work" for fundamental problems
If something is identified as fundamental, critical, or a core correctness requirement, solve it NOW. Do not implement a half-version and label the real solution "future work." If a problem is too hard to solve immediately, say so honestly and discuss the tradeoff — don't paper over it with a WARN and move on. "Future work" is for genuinely optional enhancements, not for known-broken fundamentals.

### No single-player assumptions
This game has many units/characters operating independently across the map. Some on-screen, some off-screen, some close together, some far apart. Do NOT assume "near the player = high detail, far away = low detail" or any camera-centric LOD model. Every active unit needs correct physics wherever it is. Design all systems with distributed multi-agent gameplay in mind.

## Core Philosophy

Based on Casey Muratori's performance-aware programming approach:

- **Data-Oriented Design** — structure code around data layout and cache efficiency, not object hierarchies
- **Structs with free functions** — not classes with methods, no deep inheritance
- **Performance by default** — measure, then optimize in order: WASTE > CACHING > SIMD/ILP > THREADING
- **Explicit memory** — domain-based ownership (arenas/pools), not pointer webs
- **Hard budgets** — every system that generates unbounded work has per-frame limits and backpressure
- **SoA first** — any system processing 100+ items batch-style uses SoA layout (separate float arrays), not AoS

## Quick Rules
- **Smart pointers:** `unique_ptr` for OS/API resources (SDL_Window, file handles). Avoid for game objects — use domain ownership + handles. `shared_ptr` is almost always wrong.
- **Virtual dispatch:** OK in state/UI layers. BANNED in per-cell/per-bond/per-voxel loops.
- **Logging:** `LOG_*` macros only (in `log.h`). No logging in hot loops. TRACE/DEBUG compile out in Release.
- **SIMD:** SSE4 minimum. SoA layout + unaligned loads (`_mm_loadu_ps`). AVX2 for proven bottlenecks.
- **Determinism:** `/fp:fast` may be active in Release. No exact float equality. Use epsilon comparisons.

## Rejected Patterns

| Pattern | Use Instead |
|---------|-------------|
| `std::vector<Vec3>` for batch physics data | SoA: separate `float px[], py[], pz[]` arrays |
| Smart-pointer object graphs | Domain ownership + handles/IDs |
| Hidden allocations in hot paths | Arenas/pools pre-allocated at init |
| `std::function` in hot paths | Function pointers + `void*` context |
| Virtual dispatch in hot paths | Direct calls or function pointers |

## Available References

Read these when you need detailed guidance:
- `.claude/references/performance-framework.md` — Casey's Five Multipliers, budgets, optimization workflow
- `.claude/references/data-layout.md` — SoA/AoS decision guide, cache hierarchy, hot/cold separation
- `.claude/references/memory-patterns.md` — Domain ownership, ZII, arena/pool implementations
- `.claude/references/simd-patterns.md` — SSE4/AVX2 patterns, alignment rules, Highway
- `.claude/references/sdl3-gpu-api.md` — SDL3 GPU API overview (Vulkan/D3D12/Metal), capabilities, maturity
- `.claude/references/sdl3-gpu-patterns.md` — Concrete code patterns: init, buffer upload, instancing, compute, draw indirect
- `.claude/references/shader-workflow.md` — HLSL→SPIR-V with DXC, CMake integration, binding conventions, example shaders
- `.claude/references/voxel-meshing-algorithms.md` — Greedy meshing, per-vertex AO, packed formats, fragment lifecycle
- `.claude/references/voxel-rendering-research.md` — Teardown analysis, instancing perf, RTS-distance fidelity, DOTS/Nanite comparison
- `engine/guides/development/profiling.md` — RDTSC profiling deep dive
- `engine/guides/development/benchmarking.md` — Google Benchmark tutorial

## Rendering Rules
- **NEVER use SDL_Renderer** for 3D visualization. Use SDL3 GPU API (`SDL_gpu.h`).
- SDL3 GPU API provides: Vulkan/D3D12/Metal backends, render passes, depth buffer, instanced draw, compute shaders.
- Shaders: author in HLSL, cross-compile via SDL_shadercross.
- Voxel fragments: GPU instanced rendering (single draw call for thousands of cubes).
- At RTS zoom: AO + shadows + color variation = 80% of visual quality. Surface detail is sub-pixel.

## Available Skills & Agents

These auto-activate based on context:
- `performance-lens` — reviews code for perf issues, checks data layout
- `architecture-lens` — evaluates coupling/ownership, reads `.claude/references/data-layout.md`
- `computational-algorithm` — guides physics/solver implementation, mandates SoA-first design
- `engine-review` agent — applies all three lenses, reads `.claude/conventions.md`
- `profile` — guides RDTSC/Benchmark/Tracy workflows
- `voxel-renderer` — SDL3 GPU rendering, HLSL shaders, instancing, AO, greedy meshing. Auto-activates on ANY rendering work.
