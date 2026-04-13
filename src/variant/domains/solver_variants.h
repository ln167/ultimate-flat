#pragma once
// Solver domain variants -- all 10 solver algorithms.
// Each implements the SolverDispatchFn signature.
// See: docs/solver-algorithms.md

#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"

// Register all solver variants into the variant registry.
void register_solver_variants();

// ── Algorithm 1: Baseline (existing solver_substep) ──
// Uses the default solver_substep() from solver.cpp.
// Registered with solver_fn = nullptr (dispatch uses default).

// ── Algorithm 2: Packed Brick Domain ──
void solver_brick_substep(SolverState& state, BondSystem& bonds,
                          float dt, int num_iterations,
                          SolverWorkers* workers, bool use_simd);
void brick_prepare(SolverState& state, BondSystem& bonds);
void brick_cleanup(SolverState& state, BondSystem& bonds);

// ── Algorithm 3: Lattice-Native Interior Bonds ──
// Combined with Algorithm 2 (brick solver uses lattice-native bonds internally).

// ── Algorithm 4: Hot/Cold Bond Split ──
// Data layout optimization within brick solver, not a separate dispatch.

// ── Algorithm 5: Warmstarting ──
void solver_warmstart_substep(SolverState& state, BondSystem& bonds,
                              float dt, int num_iterations,
                              SolverWorkers* workers, bool use_simd);

// ── Algorithm 6: TGS Schedule ──
// Config variant (different num_substeps/num_iterations), not a function variant.
// Uses baseline solver_substep with different SimConfig.

// ── Algorithm 7: AVX2 Bond Solve ──
void solver_avx2_substep(SolverState& state, BondSystem& bonds,
                         float dt, int num_iterations,
                         SolverWorkers* workers, bool use_simd);

// ── Algorithm 8: Flat CSR Connectivity ──
// Modifies connectivity.cpp, not the solver substep.
// Tested via experiment but not a dispatch point variant.

// ── Algorithm 9: Geometric Multigrid ──
void solver_multigrid_substep(SolverState& state, BondSystem& bonds,
                              float dt, int num_iterations,
                              SolverWorkers* workers, bool use_simd);

// ── Algorithm 10: Hybrid Rigid-Deforming ──
void solver_hybrid_substep(SolverState& state, BondSystem& bonds,
                           float dt, int num_iterations,
                           SolverWorkers* workers, bool use_simd);

// ── Affine Body Dynamics (Lan et al. 2022) ──
// Intact regions as 12-DOF affine bodies. XPBD bonds only at crack interface.
void solver_abd_substep(SolverState& state, BondSystem& bonds,
                         float dt, int num_iterations,
                         SolverWorkers* workers, bool use_simd);

// ABD state management — for testing. Clears all file-static caches.
void abd_reset_state();

// ABD test mode — disable fallback and/or velocity seeding so tests
// actually exercise the ABD solver instead of baseline through fallback.
void abd_set_test_mode(bool disable_fallback, bool disable_velocity_seeding);

// ABD diagnostics — query internal state for tests/debugging.
struct ABDDiagnostics {
    uint32_t body_count = 0;
    uint32_t band_cell_count = 0;
    uint32_t total_abd_cells = 0;
    bool fallback_active = false;
    uint32_t pending_dissolve_count = 0;
};
ABDDiagnostics get_abd_diagnostics();

// ── Chebyshev Semi-Iterative Acceleration (Wang 2015) ──
// Accelerates convergence of any iterative solver by extrapolating the
// iteration trajectory. Applied on top of baseline GS.
void solver_chebyshev_substep(SolverState& state, BondSystem& bonds,
                               float dt, int num_iterations,
                               SolverWorkers* workers, bool use_simd);

// ── PCG + Geometric Multigrid (lambda-space, our formulation) ──
// NOT the MGPBD paper. Our own lambda-space PCG + geometric MG preconditioner.
void solver_pcg_geomg_substep(SolverState& state, BondSystem& bonds,
                                float dt, int num_iterations,
                                SolverWorkers* workers, bool use_simd);

// ── PCG + Jacobi Preconditioner (textbook, lambda-space) ──
// Same lambda-space system as pcg_geomg but with diagonal preconditioning only.
// No multigrid. Validates that PCG itself helps over GS.
void solver_pcg_jacobi_substep(SolverState& state, BondSystem& bonds,
                                float dt, int num_iterations,
                                SolverWorkers* workers, bool use_simd);

// ── PCG + Algebraic Multigrid (lambda-space, our formulation + AMG) ──
// Same lambda-space system as pcg_jacobi/pcg_geomg but with strength-of-connection
// AMG preconditioner. Isolates algebraic vs geometric coarsening.
void solver_pcg_amg_substep(SolverState& state, BondSystem& bonds,
                              float dt, int num_iterations,
                              SolverWorkers* workers, bool use_simd);

// ── MGPBD: Projective Dynamics + AMG (Li et al. 2025) ──
// Position-space PD local-global split with AMG-preconditioned PCG global solve.
// The actual paper algorithm, not our lambda-space formulation.
void solver_mgpbd_substep(SolverState& state, BondSystem& bonds,
                            float dt, int num_iterations,
                            SolverWorkers* workers, bool use_simd);
