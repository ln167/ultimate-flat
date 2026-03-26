# Conventions

Patterns accepted through use and review. Follow these and suggest additions during code review.

## Accepted Patterns
- SoA layout for physics arrays (SolverState: px/py/pz, BondSystem: SoA vectors)
- `SolverWorkers` pattern: condvar-based thread pool for solver dispatch (always on, even in tests — test like you ship)
- `JobFn + void*` pattern for parallel dispatch (from engine's jobs.h) — no `std::function`
- `LOG_*` macros only — never raw `spdlog::` calls in game code
- Pre-allocate in init(), no allocations during simulation step
- Component structs < 64 bytes target (one cache line)
- Unaligned SIMD loads by default (`_mm_loadu_ps`) — aligned only when proven necessary
- Bond coloring for parallel-safe Gauss-Seidel (6-color axis+parity scheme)
- G0-based fracture scaling (resolution-invariant quantity)
- Generation counters for async job staleness detection
- Config via SimConfig structs — no hardcoded magic numbers in simulation code

## Rejected Approaches
- AoS (`std::vector<Vec3>`) for batch-processed physics data — use SoA
- `generate_bonds()` after every bond break — only rebuild on topology changes (chisel, promote, demote)
- Camera-centric LOD — many units operate independently across the map
