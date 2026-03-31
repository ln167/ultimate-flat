# Engineer Review Checklist — Three Files

## Files to review
1. `src/mfd/simulation.cpp` — game loop, fracture timing
2. `src/mfd/solver.cpp` — force recovery function
3. `src/mfd/materials.h` — material table, G0 values

---

## simulation.cpp

- [ ] Verify fracture is evaluated only after the substep solve completes for the frame (Phase 2, not inside Phase 1 substep loop)
- [ ] Check for hidden mid-substep topology mutation: demotion inside the substep loop calls generate_bonds + init_solver_from_grid (KNOWN ISSUE — violates "constant topology" claim)
- [ ] Check the post-solve ordering: solve -> rigid bodies -> fracture test -> topology rebuild -> connectivity/promotion
- [ ] Fracture is currently once per frame with no same-frame re-solve cascade (KNOWN ISSUE — makes rock too hard to break). Decide: add cascade loop or accept conservative fracture?
- [ ] Multiple bonds can break in one fracture pass, but stress redistribution from those breaks is not resolved until next frame
- [ ] The BRITTLE path uses bond elastic energy (E_bond = 0.5 * k * C^2 vs G_critical = G0 * cell_size^2). Comment says "Griffith" but it's a local bond energy threshold, not true released-energy Griffith
- [ ] DIRECTIONAL/DUCTILE path still uses force-based damage accumulation with `dt` (not `substep_dt` since it now runs once per frame)

## solver.cpp

- [ ] `recover_bond_forces()` uses constitutive relation: lambda = -C / alpha_tilde, force = |lambda| / dt^2
- [ ] Verify units: alpha_tilde = compliance * inv_dt2 [1/kg], C [m], lambda [kg*m], force [N]
- [ ] Skips broken bonds correctly (lambda=0, force=0)
- [ ] Guard: alpha_tilde > 1e-30f prevents division by zero. But effectively-zero compliance still produces enormous lambda (edge case, not currently triggered by any material)
- [ ] Uses final solved positions (state.px/py/pz), not stale or intermediate state

## materials.h

- [ ] G0 values were tuned for old mid-convergence per-substep fracture evaluation. They need systematic retune for converged-state + energy-based criterion
- [ ] Stone (MAT_STONE): G0 = 50000 J/m^2. Real granite is ~50 J/m^2. The 1000x factor was from using yield_strength^2 * 0.05 / (2 * stiffness) with stiffness = 5e7 (should be ~5e10 for real granite). These values are gameplay calibration, not physical constants
- [ ] Rock materials are correctly tagged BRITTLE (no damage ramp, binary break)
- [ ] SOIL is tagged PLASTIC but falls through to damage accumulation (known, deferred)
