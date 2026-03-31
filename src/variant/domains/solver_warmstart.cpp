// Algorithm 5: Warmstarting
// Reference: docs/solver-algorithms.md, Algorithm 5
//
// Removes the lambda memset from solver_substep. Lambdas persist across
// substeps within a frame AND across frames. Only invalidated on topology change.
//
// Expected: stable configurations converge faster (fewer iterations needed).
// Risk: oscillating systems may amplify. Monitor constraint_rms.

#include "variant/domains/solver_variants.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>

// Topology version tracking for lambda invalidation.
// If bond topology changed since our last run, lambdas are stale and must be zeroed.
static uint32_t s_warmstart_last_topology_version = 0;

// Same solve_bonds_range as baseline (shared implementation).
// Duplicated here to keep each variant self-contained and independently benchmarkable.
struct WarmSolveCtx {
    SolverState* state;
    BondSystem* bonds;
    float inv_dt2;
    uint32_t range_start;
};

static void warmstart_solve_bonds(void* ctx_ptr, uint32_t local_start, uint32_t local_end) {
    auto* ctx = static_cast<WarmSolveCtx*>(ctx_ptr);
    SolverState& state = *ctx->state;
    BondSystem& bonds = *ctx->bonds;
    float inv_dt2 = ctx->inv_dt2;
    uint32_t global_start = ctx->range_start;

    float* __restrict spx = state.px.data();
    float* __restrict spy = state.py.data();
    float* __restrict spz = state.pz.data();
    const float* __restrict sim = state.inv_mass.data();
    float* __restrict blam = bonds.lambda.data();
    const float* __restrict bcomp = bonds.compliance.data();
    const float* __restrict brest = bonds.rest_distance.data();
    const uint8_t* __restrict bbrk = bonds.broken.data();
    const uint32_t* __restrict bca = bonds.cell_a.data();
    const uint32_t* __restrict bcb = bonds.cell_b.data();

    for (uint32_t local_b = local_start; local_b < local_end; local_b++) {
        uint32_t b = global_start + local_b;
        float active = 1.0f - static_cast<float>(bbrk[b]);

        uint32_t ia = bca[b], ib = bcb[b];
        float dx = spx[ia] - spx[ib];
        float dy = spy[ia] - spy[ib];
        float dz = spz[ia] - spz[ib];
        float dist_sq = dx*dx + dy*dy + dz*dz;

        float dist = std::sqrt(dist_sq);
        float safe_dist = dist + 1e-20f;
        float inv_dist = 1.0f / safe_dist;
        float dist_mask = (dist > 1e-7f) ? 1.0f : 0.0f;
        inv_dist *= dist_mask;

        float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
        float C = dist - brest[b];
        float w_a = sim[ia], w_b = sim[ib];
        float alpha_tilde = bcomp[b] * inv_dt2;
        float denom = w_a + w_b + alpha_tilde;

        float safe_denom = denom + 1e-20f;
        float denom_mask = (denom > 1e-10f) ? 1.0f : 0.0f;

        float delta_lambda = -(C + alpha_tilde * blam[b]) / safe_denom;
        delta_lambda *= active * dist_mask * denom_mask;

        blam[b] += delta_lambda;
        float corr_a = w_a * delta_lambda;
        float corr_b = w_b * delta_lambda;
        spx[ia] += nx * corr_a;
        spy[ia] += ny * corr_a;
        spz[ia] += nz * corr_a;
        spx[ib] -= nx * corr_b;
        spy[ib] -= ny * corr_b;
        spz[ib] -= nz * corr_b;
    }
}

void solver_warmstart_substep(SolverState& state, BondSystem& bonds,
                              float dt, int num_iterations,
                              SolverWorkers* workers, bool use_simd) {
    float inv_dt2 = 1.0f / (dt * dt);

    // 1. PREDICT (identical to baseline)
    float neg_g_dt = -9.81f * dt;
    const uint32_t* __restrict ac = state.active_cells.data();
    uint32_t ac_count = state.active_count;
    if (ac_count > 0) {
        for (uint32_t a = 0; a < ac_count; a++) {
            uint32_t i = ac[a];
            state.prev_px[i] = state.px[i];
            state.prev_py[i] = state.py[i];
            state.prev_pz[i] = state.pz[i];
            state.vy[i] += neg_g_dt;
            state.px[i] += state.vx[i] * dt;
            state.py[i] += state.vy[i] * dt;
            state.pz[i] += state.vz[i] * dt;
        }
    } else {
        for (uint32_t i = 0; i < state.count; i++) {
            if (state.inv_mass[i] <= 0.0f) continue;
            state.prev_px[i] = state.px[i];
            state.prev_py[i] = state.py[i];
            state.prev_pz[i] = state.pz[i];
            state.vy[i] += neg_g_dt;
            state.px[i] += state.vx[i] * dt;
            state.py[i] += state.vy[i] * dt;
            state.pz[i] += state.vz[i] * dt;
        }
    }

    // 2. Warmstarting: lambdas persist across substeps, scaled by beta.
    //
    //    XPBD lambda is a scaled constraint correction, not a force accumulator.
    //    Using the raw previous lambda as initial guess can push the solver AWAY
    //    from the new solution when positions shift significantly in predict.
    //    Standard fix (Macklin 2016 Section 3.5): scale by beta < 1.0.
    //
    //    If topology changed (bonds broke), zero completely — the old lambdas
    //    correspond to a different constraint configuration.
    //
    //    beta = 0: equivalent to baseline (cold start every substep)
    //    beta = 1: full warmstart (dangerous for dynamic scenarios)
    //    beta = 0.5-0.8: safe warmstart for most scenarios
    constexpr float WARMSTART_BETA = 0.7f;

    if (bonds.topology_version != s_warmstart_last_topology_version) {
        // Topology changed: zero completely
        if (bonds.count > 0) {
            std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
        }
        s_warmstart_last_topology_version = bonds.topology_version;
    } else {
        // No topology change: scale previous lambdas by beta
        for (uint32_t b = 0; b < bonds.count; b++) {
            bonds.lambda[b] *= WARMSTART_BETA;
        }
    }

    // 3. SOLVE: N iterations x 6 colors
    bool use_parallel = (workers != nullptr && workers->thread_count() > 1);

    for (int iter = 0; iter < num_iterations; iter++) {
        if (use_parallel) {
            for (int color = 0; color < 6; color++) {
                uint32_t start = bonds.color_offsets[color];
                uint32_t end = bonds.color_offsets[color + 1];
                uint32_t color_count = end - start;
                if (color_count == 0) continue;

                WarmSolveCtx ctx{&state, &bonds, inv_dt2, start};
                workers->dispatch(warmstart_solve_bonds, &ctx, color_count);
            }
        } else {
            WarmSolveCtx ctx{&state, &bonds, inv_dt2, 0};
            warmstart_solve_bonds(&ctx, 0, bonds.count);
        }
    }

    // 4. Force recovery: solver-independent constitutive relation.
    //    KNOWN ISSUE: recover_bond_forces overwrites bonds.lambda with (-C/alpha_tilde).
    //    On the next substep, warmstart scales this by beta. At 4 iterations the GS
    //    hasn't converged enough for this to be a safe initial guess — it amplifies
    //    forces and causes 40%+ more fracture than baseline. Warmstart requires
    //    higher iteration counts (>=16) to be safe with energy-based fracture.
    recover_bond_forces(state, bonds, inv_dt2);

    // 5. Velocity update
    float inv_dt = 1.0f / dt;
    if (ac_count > 0) {
        for (uint32_t a = 0; a < ac_count; a++) {
            uint32_t i = ac[a];
            state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
            state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
            state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
        }
    } else {
        for (uint32_t i = 0; i < state.count; i++) {
            if (state.inv_mass[i] <= 0.0f) continue;
            state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
            state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
            state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
        }
    }
}
