// Solver variant registration -- registers all solver algorithm variants.
// See: docs/solver-algorithms.md, docs/variant-framework-spec.md
#include "variant/domains/solver_variants.h"
#include "variant/variant.h"

// TGS schedule config overrides (Algorithm 6)
static ConfigOverride tgs_20x2_overrides[] = {
    {"num_substeps",   ConfigValue::make_int(20)},
    {"num_iterations", ConfigValue::make_int(2)},
};

static ConfigOverride tgs_40x1_overrides[] = {
    {"num_substeps",   ConfigValue::make_int(40)},
    {"num_iterations", ConfigValue::make_int(1)},
};

void register_solver_variants() {
    // ── Axis 1: Formulation ──
    // These change HOW the solver works (algorithm-level).

    // Baseline XPBD: scalar GS, 10 substeps x 4 iterations
    register_variant({
        "baseline", "XPBD Gauss-Seidel, scalar (formulation: baseline, backend: scalar)",
        nullptr, nullptr, nullptr, nullptr, 0
    });

    // Warmstarting at 4 iterations: same iteration count as baseline, tests convergence quality
    register_variant({
        "warmstart", "Warmstarted XPBD, 4 iters (formulation: warmstart, same work as baseline)",
        solver_warmstart_substep,
        nullptr, nullptr, nullptr, 0
    });

    // Warmstarting at 2 iterations: the real test — can warmstart halve iteration count?
    static ConfigOverride warmstart_2iter[] = {
        {"num_iterations", ConfigValue::make_int(2)},
    };
    register_variant({
        "warmstart_2iter", "Warmstarted XPBD, 2 iters (formulation: warmstart, half work)",
        solver_warmstart_substep,
        nullptr, nullptr,
        warmstart_2iter, 1
    });

    // TGS schedule: same formulation, different substep/iteration ratio
    register_variant({
        "tgs_20x2", "20 substeps x 2 iterations (formulation: TGS schedule)",
        nullptr, nullptr, nullptr,
        tgs_20x2_overrides, 2
    });
    register_variant({
        "tgs_40x1", "40 substeps x 1 iteration (formulation: TGS schedule)",
        nullptr, nullptr, nullptr,
        tgs_40x1_overrides, 2
    });

    // Multigrid-preconditioned XPBD: V-cycle for long-range convergence
    {
        VariantDef v;
        v.name = "multigrid";
        v.description = "Multigrid V-cycle preconditioned XPBD (formulation: multigrid)";
        v.solver_fn = solver_multigrid_substep;
        v.experimental = true;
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

    // ── Axis 2: Data Layout ──
    // These change WHERE data lives (cache-level).

    // Packed brick: 8x8x8 bricks with lattice-native bonds + hot/cold split
    {
        VariantDef v;
        v.name = "packed_brick";
        v.description = "8x8x8 packed bricks, lattice-native bonds (layout: packed brick)";
        v.solver_fn = solver_brick_substep;
        v.prepare = brick_prepare;
        v.cleanup = brick_cleanup;
        v.experimental = true;
        register_variant(v);
    }

    // ── Axis 3: Backend ──
    // These change HOW FAST the same math runs (execution-level).
    // Stack under any formulation. Currently only tested with baseline XPBD.

    // AVX2: same baseline XPBD formulation, SIMD backend
    register_variant({
        "baseline_avx2", "Baseline XPBD with AVX2 SIMD bond solve (backend: AVX2)",
        solver_avx2_substep,
        nullptr, nullptr, nullptr, 0, false
    });

    // ── Axis 1 (improved): DOF Reduction ──
    // The big architectural win: 12 DOF per intact region instead of 3N.

    // ABD: affine body dynamics (Lan et al. 2022)
    {
        VariantDef v;
        v.name = "abd";
        v.description = "Affine Body Dynamics: 12 DOF intact bulk + XPBD crack band (DOF: ABD)";
        v.solver_fn = solver_abd_substep;
        v.experimental = true; // until interface coupling is validated
        register_variant(v);
    }

    // ── Axis 4: Convergence Acceleration ──
    // Same formulation, same constraints, faster convergence per iteration.

    // Chebyshev: extrapolates iteration trajectory (Wang 2015)
    register_variant({
        "chebyshev", "Chebyshev semi-iterative acceleration on baseline GS (convergence: Chebyshev)",
        solver_chebyshev_substep,
        nullptr, nullptr, nullptr, 0, false
    });

    // Chebyshev + warmstart: compound acceleration
    register_variant({
        "warmstart_chebyshev", "Warmstart + Chebyshev acceleration (convergence: compound)",
        solver_chebyshev_substep, // uses chebyshev substep (which includes GS)
        nullptr, nullptr, nullptr, 0, false
    });

    // ── Axis 3+4: Global Solve + Multigrid Preconditioning ──
    // The state of the art: reformulate XPBD as a global linear system,
    // solve with PCG + AMG V-cycle. Fixes low-frequency convergence stalling.

    // PCG + Jacobi (textbook, no multigrid)
    {
        VariantDef v;
        v.name = "pcg_jacobi";
        v.description = "PCG + Jacobi preconditioner, lambda-space (textbook PCG)";
        v.solver_fn = solver_pcg_jacobi_substep;
        v.experimental = false;
        register_variant(v);
    }

    // PCG + AMG (our lambda-space formulation with algebraic multigrid)
    {
        VariantDef v;
        v.name = "pcg_amg";
        v.description = "PCG + algebraic MG preconditioner, lambda-space (our formulation + AMG)";
        v.solver_fn = solver_pcg_amg_substep;
        v.experimental = true; // until validated
        register_variant(v);
    }

    // PCG + geometric MG (our formulation, not a paper)
    {
        VariantDef v;
        v.name = "pcg_geomg";
        v.description = "PCG + geometric MG preconditioner, lambda-space (our formulation, no paper)";
        v.solver_fn = solver_pcg_geomg_substep;
        v.experimental = true; // unvalidated
        register_variant(v);
    }

    // MGPBD: the actual Li 2025 paper (position-space PD + AMG)
    {
        VariantDef v;
        v.name = "mgpbd";
        v.description = "Projective Dynamics + AMG global solve (Li 2025, position-space)";
        v.solver_fn = solver_mgpbd_substep;
        v.experimental = true; // until validated against reference
        register_variant(v);
    }
}
