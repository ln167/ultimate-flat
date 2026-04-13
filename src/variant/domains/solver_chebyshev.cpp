// Chebyshev Semi-Iterative Acceleration for XPBD
// Reference: Wang 2015, "A Chebyshev Semi-Iterative Approach for Accelerating
//            Projective and Position-Based Dynamics", SIGGRAPH/TOG
// Papers: papers/03_chebyshev_wang_2015.pdf
//
// The Chebyshev method accelerates convergence by extrapolating the iteration
// trajectory using the recurrence:
//   q^(k+1) = omega_(k+1) * (q_hat^(k+1) - q^(k-1)) + q^(k-1)
//
// where q_hat is the raw GS iteration result, and omega follows:
//   omega_1 = 1 (no acceleration for first iteration)
//   omega_2 = 2 / (2 - rho^2)
//   omega_(k+1) = 4 / (4 - rho^2 * omega_k)
//
// rho is the estimated spectral radius of the iteration matrix (~0.96-0.999).
// Higher rho = more acceleration but risk of divergence.
// The method converges to omega_inf = 2 / (1 + sqrt(1 - rho^2)).
//
// For XPBD with Gauss-Seidel: apply Chebyshev to positions after each GS pass.
// Lambdas are recomputed from positions each iteration (XPBD formula).
//
// Expected improvement: 2-5x convergence for stiff systems (rock).
// With only 4 iterations per substep, the benefit is moderate but real.

#include "variant/domains/solver_variants.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>
#include <vector>

// ── Chebyshev parameters ──

// Spectral radius estimate. Depends on system stiffness, not on state.
// rho = 0: no acceleration. rho = 0.98: moderate. rho = 0.999: aggressive.
// Per Wang 2015 Table 1: stiff systems use rho = 0.9992-0.9999.
// For our 4-iteration case, aggressive rho causes divergence. Start conservative.
// Wang 2015: PBD/XPBD is nonlinear — aggressive rho causes overshooting
// that breaks bonds catastrophically. Conservative values essential.
// Paper uses gamma=0.0025 for tet PBD. We use GS which is better but
// still needs caution with only 4 iterations per substep.
// Tuning log (pre-fix, lambda inconsistent — DO NOT TRUST these results):
//   rho=0.96, gamma=0.95: all bonds break (catastrophic overshoot)
//   rho=0.80, gamma=0.50: 13.9% frag delta, 2.16x speed, RMS lower — close but DRIFT
//   rho=0.70, gamma=0.40: target: <10% frag delta while keeping speed gain
// Post-fix (lambda reset per-iteration):
//   Lambda is now consistent with extrapolated positions. Sweep results:
//   rho=0.80, gamma=1.00: RMS 58μ    (4.6x improvement, 1.15x slower)
//   rho=0.85, gamma=1.00: RMS 20.7μ  (13x improvement, 1.16x slower) ← OPTIMAL
//   rho=0.90, gamma=1.00: RMS 36.9μ  (7.3x improvement, 1.16x slower)
//   rho=0.95, gamma=1.00: RMS 3558μ  (divergent, too aggressive)
static constexpr float CHEBYSHEV_RHO = 0.85f;
static constexpr int CHEBYSHEV_SKIP = 1;
static constexpr float CHEBYSHEV_GAMMA = 1.00f;

// ── Cached buffers for Chebyshev blend (avoid per-substep allocation) ──

static std::vector<float> s_cheb_prev_px, s_cheb_prev_py, s_cheb_prev_pz;
static std::vector<float> s_cheb_before_px, s_cheb_before_py, s_cheb_before_pz;

static void ensure_cheb_buffers(uint32_t count) {
    if (s_cheb_prev_px.size() < count) {
        s_cheb_prev_px.resize(count);
        s_cheb_prev_py.resize(count);
        s_cheb_prev_pz.resize(count);
        s_cheb_before_px.resize(count);
        s_cheb_before_py.resize(count);
        s_cheb_before_pz.resize(count);
    }
}

// ── Bond solve kernel (same as baseline) ──

static void cheb_solve_bonds(SolverState& state, BondSystem& bonds,
                              float inv_dt2, uint32_t start, uint32_t end) {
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

    for (uint32_t b = start; b < end; b++) {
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
        spx[ia] += nx * corr_a; spy[ia] += ny * corr_a; spz[ia] += nz * corr_a;
        spx[ib] -= nx * corr_b; spy[ib] -= ny * corr_b; spz[ib] -= nz * corr_b;
    }
}

// ── Chebyshev-accelerated XPBD solver substep ──

void solver_chebyshev_substep(SolverState& state, BondSystem& bonds,
                               float dt, int num_iterations,
                               SolverWorkers* workers, bool use_simd) {
    (void)workers;
    (void)use_simd;

    float inv_dt2 = 1.0f / (dt * dt);

    // 1. PREDICT (same as baseline)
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

    // 2. Lambda is reset per-iteration inside the solve loop (see below).
    //    Chebyshev extrapolation invalidates accumulated lambda between iterations.

    // 3. SOLVE with Chebyshev acceleration
    //
    // Wang 2015 Algorithm 1 adapted for XPBD GS:
    //   - GS iteration produces q_hat (raw solve result)
    //   - Chebyshev blends: q_new = omega * (gamma*(q_hat - q_cur) + q_cur - q_prev) + q_prev
    //   - With gamma=1: q_new = omega * (q_hat - q_prev) + q_prev
    //
    // We maintain two position buffers:
    //   cheb_prev  = q^(k-1) — accelerated positions from two iterations ago
    //   before     = q^(k)   — accelerated positions before the current GS pass

    ensure_cheb_buffers(state.count);

    // Initialize cheb_prev to predicted positions (pre-solve state)
    if (ac_count > 0) {
        for (uint32_t a = 0; a < ac_count; a++) {
            uint32_t i = ac[a];
            s_cheb_prev_px[i] = state.px[i];
            s_cheb_prev_py[i] = state.py[i];
            s_cheb_prev_pz[i] = state.pz[i];
        }
    }

    float omega = 1.0f;
    constexpr float rho = CHEBYSHEV_RHO;
    constexpr float rho2 = rho * rho;
    constexpr float gamma = CHEBYSHEV_GAMMA;

    for (int iter = 0; iter < num_iterations; iter++) {
        // Save current positions before GS modifies them
        if (ac_count > 0) {
            for (uint32_t a = 0; a < ac_count; a++) {
                uint32_t i = ac[a];
                s_cheb_before_px[i] = state.px[i];
                s_cheb_before_py[i] = state.py[i];
                s_cheb_before_pz[i] = state.pz[i];
            }
        }

        // Reset lambda before each GS pass.
        // Chebyshev extrapolation changes positions between iterations,
        // making the accumulated lambda inconsistent with the current state.
        // Each GS pass must solve fresh from the current position configuration.
        // (Wang 2015 was designed for PBD which has no lambda — this adapts
        // the method to XPBD by treating each iteration independently.)
        if (bonds.count > 0) {
            std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
        }

        // GS iteration (produces q_hat in state.px/py/pz)
        cheb_solve_bonds(state, bonds, inv_dt2, 0, bonds.count);

        // Compute omega for this iteration
        // Wang 2015 Eq. 13-14:
        //   For k < S: omega = 1 (no acceleration)
        //   For k = S: omega = 2 / (2 - rho^2)
        //   For k > S: omega = 4 / (4 - rho^2 * omega_prev)
        if (iter < CHEBYSHEV_SKIP) {
            omega = 1.0f;
        } else if (iter == CHEBYSHEV_SKIP) {
            omega = 2.0f / (2.0f - rho2);
        } else {
            omega = 4.0f / (4.0f - rho2 * omega);
        }

        // Apply Chebyshev blend to active cells
        // Wang 2015 Eq. 21:
        //   q^(k+1) = omega * (gamma * (q_hat - q^(k)) + q^(k) - q^(k-1)) + q^(k-1)
        //
        // Where q_hat = state.px (after GS), q^(k) = before (pre-GS), q^(k-1) = cheb_prev
        if (ac_count > 0 && omega != 1.0f) {
            for (uint32_t a = 0; a < ac_count; a++) {
                uint32_t i = ac[a];
                // q_hat = state.px[i] (raw GS result)
                // q_k   = s_cheb_before_px[i] (before this GS pass)
                // q_km1 = s_cheb_prev_px[i] (from previous Chebyshev step)

                float qhat_x = state.px[i], qk_x = s_cheb_before_px[i], qkm1_x = s_cheb_prev_px[i];
                float qhat_y = state.py[i], qk_y = s_cheb_before_py[i], qkm1_y = s_cheb_prev_py[i];
                float qhat_z = state.pz[i], qk_z = s_cheb_before_pz[i], qkm1_z = s_cheb_prev_pz[i];

                state.px[i] = omega * (gamma * (qhat_x - qk_x) + qk_x - qkm1_x) + qkm1_x;
                state.py[i] = omega * (gamma * (qhat_y - qk_y) + qk_y - qkm1_y) + qkm1_y;
                state.pz[i] = omega * (gamma * (qhat_z - qk_z) + qk_z - qkm1_z) + qkm1_z;
            }
        }

        // Update cheb_prev for next iteration
        // cheb_prev = q^(k) (the pre-GS positions of THIS iteration)
        if (ac_count > 0) {
            for (uint32_t a = 0; a < ac_count; a++) {
                uint32_t i = ac[a];
                s_cheb_prev_px[i] = s_cheb_before_px[i];
                s_cheb_prev_py[i] = s_cheb_before_py[i];
                s_cheb_prev_pz[i] = s_cheb_before_pz[i];
            }
        }
    }

    // 4. Force recovery: solver-independent constitutive relation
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
