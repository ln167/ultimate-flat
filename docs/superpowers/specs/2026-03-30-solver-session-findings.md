# Solver Session Findings — 2026-03-30

## What was built

### New solver variants (Tier 1, all self-contained files)
- `src/variant/domains/solver_pcg_jacobi.cpp` — PCG + Jacobi preconditioner, lambda-space, with incremental outer loop
- `src/variant/domains/solver_pcg_geomg.cpp` — PCG + geometric MG, lambda-space (renamed from solver_mgpbd.cpp, KNOWN BROKEN: stale normals)
- `src/variant/domains/solver_pcg_amg.cpp` — PCG + algebraic MG (Ruge-Stuben), lambda-space
- `src/variant/domains/solver_mgpbd.cpp` — Projective Dynamics + AMG, position-space (Li 2025 attempt, KNOWN BROKEN: still diverges)

### Benchmark infrastructure
- `tests/solver_compare.cpp` — Fair fixed-workload benchmark (no fracture, snapshot/restore, two scales: 512 + 4096 cells)
- `tests/solver_correctness.cpp` — Converged correctness gate (64 iters, all solvers must agree)
- `src/variant/domains/solver_metrics.cpp` — `compute_constraint_violation_rms()` (position-based, solver-independent)

### Physics changes
- `src/mfd/solver.cpp` — `recover_bond_forces()`: universal constitutive force recovery (lambda = -C / alpha_tilde)
- `src/mfd/simulation.cpp` — Two structural changes:
  1. Energy-based Griffith fracture criterion for BRITTLE materials (E_bond > G_critical)
  2. Fracture evaluation moved to AFTER all substeps (converged state, not mid-convergence)

### Design documents
- `docs/superpowers/specs/2026-03-30-solver-comparison-framework-design.md`
- `docs/superpowers/plans/2026-03-30-solver-comparison-framework.md`

---

## Key findings (in order of discovery)

### 1. Lambda-space PCG is our own invention, not MGPBD
The original `solver_mgpbd.cpp` was NOT the Li 2025 paper. It was our own lambda-space
PCG + geometric MG formulation. Renamed to `solver_pcg_geomg.cpp` for honest labeling.

### 2. Fair benchmarking requires no-fracture fixed-workload tests
Different solvers produce different physics (different fragment counts), making speed
comparisons meaningless. The fair benchmark (solver_compare.cpp) freezes topology and
compares pure solver speed + convergence quality on identical input.

### 3. Fair benchmark results (no fracture, 4096 cells)

| Solver | Time | RMS violation | Verdict |
|--------|------|---------------|---------|
| baseline GS | 1.4 ms | 270 u | Reference |
| warmstart | 1.4 ms | 307 u | No improvement |
| PCG+Jacobi | 1.8 ms | 34 u | 10x better convergence, 1.3x slower |
| PCG+geoMG | 11 ms | 26 u | Broken (stale normals) |
| PCG+AMG | 16 ms | 23 u | Best convergence, 11x slower |
| MGPBD (PD) | 70 ms | 23 u | 50x slower |

**PCG+Jacobi is the convergence winner by cost/benefit.** All MG variants are too expensive at our scale.

### 4. Frozen linearization bug in lambda-space PCG
The original PCG solvers built one system matrix from initial positions and solved it.
XPBD distance constraints are nonlinear — bond directions change as positions update.
GS naturally re-evaluates each bond with fresh geometry. PCG solved a frozen system
very well, but it was the WRONG system. This caused massive fracture divergence.

Fix: incremental outer loop that re-linearizes each iteration. This matches GS's
nonlinear behavior but is 20x slower due to matrix rebuild overhead. RMS converges
to within 10% of GS.

### 5. Force recovery must be solver-independent
All solvers now use the constitutive relation: lambda = -C / alpha_tilde,
force = |lambda| * inv_dt2. This is the correct total Lagrange multiplier from
the XPBD paper, not a per-iteration GS artifact.

### 6. Energy-based fracture criterion is solver-independent
BRITTLE materials now use: E_bond = 0.5 * k * C^2, break when E_bond > G0 * cell_size^2.
This reads directly from solved positions, independent of how forces were computed.

### 7. Fracture must be evaluated on converged state, not during convergence
Moving fracture evaluation to AFTER all substeps collapsed the solver disagreement:
baseline, warmstart, and pcg_amg all agree at 1 fragment (down from 125-1258).
This was the single most impactful correctness fix of the session.

### 8. Global solvers don't help at our scale (500-12000 bonds)
GS is faster than all PCG/AMG/MGPBD variants at 4096 cells. The overhead of matrix
construction and SpMV doesn't amortize at this scale. The papers show benefits at
50K+ DOFs. Our game zones are 4K-8K cells.

**The real win is not a better solver — it's ABD (reducing DOFs from 3N to 12).**

---

## Known remaining issues

### Critical (blocks correct fracture)
1. **No intra-frame cascade loop.** Fracture evaluates once per frame. Bonds that
   become overstressed from neighbor breakage aren't detected until next frame.
   This makes rock too hard to break (1 fragment from sledgehammer). Fix: add a
   solve-break-resolve loop within one frame until no more bonds break.

2. **Demotion mutates topology inside Phase 1.** The "constant topology" substep
   loop still allows rigid body demotion to regenerate bonds mid-loop. Move
   demotion to Phase 2 or guard it.

3. **G0 calibration.** Current fracture_energy values were tuned for the old
   mid-convergence per-substep fracture evaluation. Need systematic retune for
   converged-state + energy-based criterion.

### Non-critical (known broken, not blocking)
4. **pcg_geomg stale normals.** Off-diagonal coupling terms cache bond direction
   normals and go stale across substeps. Produces 2601 fragments (catastrophic).
   Either fix or delete this solver.

5. **mgpbd formulation.** Our PD+AMG implementation produces 268 fragments vs 1
   for baseline. Likely incomplete local/global iteration or incorrect constraint
   geometry update. Either fix to match the paper exactly or delete.

6. **Griffith comment overstates.** Code uses local bond strain-energy threshold,
   not true released-energy Griffith criterion. Comment should be corrected.

7. **PLASTIC/DUCTILE materials unimplemented.** They fall through to damage
   accumulation path. Known, deferred per user.

---

## Recommended next steps (priority order)

1. **Add crack cascade loop** in simulation.cpp: after fracture pass, if bonds broke,
   re-solve a few substeps, re-evaluate fracture, repeat until stable or budget exhausted.
2. **Recalibrate G0** for converged-state energy-based fracture.
3. **Move demotion out of Phase 1** substep loop.
4. **Build ABD + GS crack band** — the real architecture win.
5. Delete or fix pcg_geomg and mgpbd (low priority — GS is the baseline solver).

---

## The honest summary for the next session

GS XPBD is the right solver at our scale. The session proved this with data.
The architecture win is ABD (don't solve most bonds), not MGPBD (solve them faster).
Energy-based fracture + post-convergence evaluation is the correct physics model.
The missing piece is the cascade loop to make brittle fracture actually propagate.
