---
paths: ["src/**/*.cpp", "src/**/*.h"]
---

# Hot Path Rules

## Banned in Hot Paths (per-cell, per-bond, per-voxel loops)
- No virtual dispatch — use function pointers + context or direct calls
- No heap allocations — use arenas/pools pre-allocated by the owning domain
- No `std::function` — use function pointers + void* context
- No logging — use debug counters, dump once per second
- No exceptions in inner loops — use explicit error returns

## Branch Misprediction Awareness
- Branch misprediction costs ~14 cycles (pipeline depth). Heavy misprediction = 10x+ slowdown.
- In hot loops with unpredictable conditions, consider branchless alternatives: compute both outcomes and select with a mask, use SIMD blendv, or multiply by 0/1 instead of branching.
- Sometimes doing MORE work with fewer branches is faster than doing less work with more branches.
- Code alignment matters: misaligned hot loop entry can be up to 2x slower. If a hot loop shows unexpected variance between builds, check alignment.

## Allowed Outside Hot Paths
- Virtual dispatch: OK in GameState, UI layers, backend interfaces
- `std::function`: OK in one-shot setup/teardown
- Logging: OK at startup, shutdown, state transitions, errors

## Detailed References
- Data layout patterns: `.claude/references/data-layout.md`
- Memory patterns (arenas, pools): `.claude/references/memory-patterns.md`
- SIMD patterns: `.claude/references/simd-patterns.md`
