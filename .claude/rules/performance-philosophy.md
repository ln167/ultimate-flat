---
paths: ["src/**", "engine/**"]
---

# Performance Philosophy

Optimize in this order — each multiplier builds on the previous:

1. **WASTE** (10-100x) — Better algorithms, less work. Fix O(n^2) before anything else.
2. **CACHING** (10-50x) — Cache-friendly data layout. SoA for batch, hot/cold separation.
3. **SIMD/ILP** (2-8x) — Vectorize batch ops (SIMD) and break dependency chains (ILP). Only worth it if cache-friendly already.
4. **THREADING** (Nx) — Parallelize across cores. Multiplies all previous gains.

## Mandate
- You cannot optimize without measuring. Profile -> Optimize -> Measure -> Verify.
- Never start with SIMD/threading before fixing algorithms and data layout.
- Every system that generates unbounded work MUST have a per-frame budget and backpressure.

## Detailed Reference
For code examples, practical workflows, budgets/backpressure patterns, and working-set analysis, see:
`.claude/references/performance-framework.md`
