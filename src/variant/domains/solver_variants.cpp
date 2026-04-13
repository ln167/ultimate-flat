// Solver variant registration -- registers all solver algorithm variants.
// See: docs/solver-algorithms.md, docs/variant-framework-spec.md
#include "variant/domains/solver_variants.h"
#include "variant/variant.h"

// TGS schedule config overrides (Algorithm 6)
static ConfigOverride tgs_20x2_overrides[] = {
    {"num_substeps",   ConfigValue::make_int(20)},
    {"num_iterations", ConfigValue::make_int(2)},
};

void register_solver_variants() {
    // ── Production Solvers ──

    // Baseline XPBD: scalar GS, 10 substeps x 4 iterations
    register_variant({
        "baseline", "XPBD Gauss-Seidel, scalar (formulation: baseline, backend: scalar)",
        nullptr, nullptr, nullptr, nullptr, 0
    });

    // AVX2: same baseline XPBD formulation, SIMD backend
    register_variant({
        "baseline_avx2", "Baseline XPBD with AVX2 SIMD bond solve (backend: AVX2)",
        solver_avx2_substep,
        nullptr, nullptr, nullptr, 0, false
    });

    // Warmstarting at 4 iterations: same iteration count as baseline
    register_variant({
        "warmstart", "Warmstarted XPBD, 4 iters (formulation: warmstart, same work as baseline)",
        solver_warmstart_substep,
        nullptr, nullptr, nullptr, 0
    });

    // TGS schedule: 20 substeps x 2 iterations (same total work, different ratio)
    register_variant({
        "tgs_20x2", "20 substeps x 2 iterations (formulation: TGS schedule)",
        nullptr, nullptr, nullptr,
        tgs_20x2_overrides, 2
    });

    // ── Experimental: DOF Reduction ──

    // ABD: affine body dynamics (Lan et al. 2022)
    {
        VariantDef v;
        v.name = "abd";
        v.description = "Affine Body Dynamics: 12 DOF intact bulk + XPBD crack band (DOF: ABD)";
        v.solver_fn = solver_abd_substep;
        v.experimental = true; // until interface coupling + A_dot reconstruction validated
        register_variant(v);
    }

    // Hybrid rigid-deforming: reduced DOFs for intact regions
    {
        VariantDef v;
        v.name = "hybrid_rigid";
        v.description = "Rigid-deforming decomposition with rotation DOFs (formulation: hybrid)";
        v.solver_fn = solver_hybrid_substep;
        v.experimental = true;
        register_variant(v);
    }

    // ── Experimental: Convergence Acceleration ──

    // Chebyshev: extrapolates iteration trajectory (Wang 2015)
    // 13x better convergence at 4 iters, but changes fracture path (adapted PBD scheme).
    // Cannot replace iterations for fracture-equivalent physics.
    {
        VariantDef v;
        v.name = "chebyshev";
        v.description = "Chebyshev semi-iterative acceleration (convergence: Chebyshev, adapted PBD)";
        v.solver_fn = solver_chebyshev_substep;
        v.experimental = true; // different fracture path than baseline XPBD
        register_variant(v);
    }

    // Multigrid-preconditioned XPBD: V-cycle for long-range convergence
    {
        VariantDef v;
        v.name = "multigrid";
        v.description = "Multigrid V-cycle preconditioned XPBD (formulation: multigrid)";
        v.solver_fn = solver_multigrid_substep;
        v.experimental = true;
        register_variant(v);
    }

    // ── Archived: Correct but not production-viable ──

    // Packed brick: correct physics (anchor bug fixed), lowest RMS, but 4.5x slower
    {
        VariantDef v;
        v.name = "packed_brick";
        v.description = "[ARCHIVED] 8x8x8 packed bricks, lattice-native bonds (4.5x slower, no arch path)";
        v.solver_fn = solver_brick_substep;
        v.prepare = brick_prepare;
        v.cleanup = brick_cleanup;
        v.experimental = true;
        register_variant(v);
    }

    // PCG + Jacobi (24x slower, no benefit at game scale)
    {
        VariantDef v;
        v.name = "pcg_jacobi";
        v.description = "[ARCHIVED] PCG + Jacobi preconditioner (24x slower, no benefit at <10K bonds)";
        v.solver_fn = solver_pcg_jacobi_substep;
        v.experimental = true;
        register_variant(v);
    }

    // PCG + AMG (12x slower, best RMS, useful only at 100K+ bonds)
    {
        VariantDef v;
        v.name = "pcg_amg";
        v.description = "[ARCHIVED] PCG + algebraic MG (12x slower, relevant at 100K+ bonds only)";
        v.solver_fn = solver_pcg_amg_substep;
        v.experimental = true;
        register_variant(v);
    }

    // PCG + geometric MG (8x slower)
    {
        VariantDef v;
        v.name = "pcg_geomg";
        v.description = "[ARCHIVED] PCG + geometric MG (8x slower, unvalidated formulation)";
        v.solver_fn = solver_pcg_geomg_substep;
        v.experimental = true;
        register_variant(v);
    }

    // MGPBD: Li 2025 (51x slower, high-accuracy offline sim only)
    {
        VariantDef v;
        v.name = "mgpbd";
        v.description = "[ARCHIVED] Projective Dynamics + AMG (51x slower, offline sim only)";
        v.solver_fn = solver_mgpbd_substep;
        v.experimental = true;
        register_variant(v);
    }

    // ── REMOVED (2026-03-31 engineer review round 3) ──
    // warmstart_chebyshev: mislabeled, pointed to chebyshev with no warmstart logic
    // warmstart_2iter: 55.6% fragment delta, marginal value
    // tgs_40x1: DRIFT, 7.7% fragment delta at 0.28x speed
}
