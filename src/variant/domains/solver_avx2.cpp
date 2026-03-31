// Algorithm 7: AVX2 Bond Solve
// Reference: docs/solver-algorithms.md, Algorithm 7
//
// Uses AVX2 gather-based SIMD for the bond constraint solve.
// Processes 8 bonds per iteration using 256-bit registers.
// rsqrt + Newton-Raphson for inverse square root (~22-bit accuracy).
//
// Initial approach: gather from scattered positions.
// Future: axis-packed layout for sequential loads.

#include "variant/domains/solver_variants.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>

#ifdef __AVX2__
#include <immintrin.h>
#endif

// ── AVX2 bond solve (8 bonds at a time) ──

#ifdef __AVX2__
static void solve_bonds_avx2(SolverState& state, BondSystem& bonds,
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

    __m256 v_inv_dt2 = _mm256_set1_ps(inv_dt2);
    __m256 v_eps = _mm256_set1_ps(1e-7f);
    __m256 v_eps_tiny = _mm256_set1_ps(1e-20f);
    __m256 v_one = _mm256_set1_ps(1.0f);
    __m256 v_half = _mm256_set1_ps(0.5f);
    __m256 v_three_half = _mm256_set1_ps(1.5f);

    uint32_t count = end - start;
    uint32_t simd_end = count - (count % 8);

    for (uint32_t i = 0; i < simd_end; i += 8) {
        uint32_t b = start + i;

        // Load 8 bond indices
        __m256i idx_a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&bca[b]));
        __m256i idx_b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&bcb[b]));

        // Gather positions for cell_a and cell_b
        __m256 ax = _mm256_i32gather_ps(spx, idx_a, 4);
        __m256 ay = _mm256_i32gather_ps(spy, idx_a, 4);
        __m256 az = _mm256_i32gather_ps(spz, idx_a, 4);
        __m256 bx = _mm256_i32gather_ps(spx, idx_b, 4);
        __m256 by = _mm256_i32gather_ps(spy, idx_b, 4);
        __m256 bz = _mm256_i32gather_ps(spz, idx_b, 4);

        // d = x_a - x_b
        __m256 dx = _mm256_sub_ps(ax, bx);
        __m256 dy = _mm256_sub_ps(ay, by);
        __m256 dz = _mm256_sub_ps(az, bz);

        // dist_sq = dx*dx + dy*dy + dz*dz
        __m256 dist_sq = _mm256_fmadd_ps(dx, dx,
                         _mm256_fmadd_ps(dy, dy,
                         _mm256_mul_ps(dz, dz)));

        // rsqrt + Newton-Raphson for 1/sqrt(dist_sq)
        __m256 y = _mm256_rsqrt_ps(dist_sq);
        __m256 half_x = _mm256_mul_ps(dist_sq, v_half);
        y = _mm256_mul_ps(y, _mm256_fnmadd_ps(half_x, _mm256_mul_ps(y, y), v_three_half));

        // dist = sqrt(dist_sq) = dist_sq * rsqrt(dist_sq)
        __m256 dist = _mm256_mul_ps(dist_sq, y);

        // dist_mask: 1.0 where dist > eps, 0.0 otherwise
        __m256 dist_mask = _mm256_cmp_ps(dist, v_eps, _CMP_GT_OQ);
        dist_mask = _mm256_and_ps(dist_mask, v_one);

        // inv_dist = rsqrt result, masked
        __m256 inv_dist = _mm256_mul_ps(y, dist_mask);

        // Normal
        __m256 nx = _mm256_mul_ps(dx, inv_dist);
        __m256 ny = _mm256_mul_ps(dy, inv_dist);
        __m256 nz = _mm256_mul_ps(dz, inv_dist);

        // Load bond data
        __m256 rest = _mm256_loadu_ps(&brest[b]);
        __m256 comp = _mm256_loadu_ps(&bcomp[b]);
        __m256 lam = _mm256_loadu_ps(&blam[b]);

        // Gather inv_mass
        __m256 wa = _mm256_i32gather_ps(sim, idx_a, 4);
        __m256 wb = _mm256_i32gather_ps(sim, idx_b, 4);

        // Broken mask (load 8 bytes, convert to float mask)
        // Load broken flags individually since they're uint8_t
        float broken_f[8];
        for (int k = 0; k < 8; k++) {
            broken_f[k] = 1.0f - static_cast<float>(bbrk[b + k]);
        }
        __m256 active = _mm256_loadu_ps(broken_f);

        // C = dist - rest
        __m256 C = _mm256_sub_ps(dist, rest);

        // alpha_tilde = compliance * inv_dt2
        __m256 alpha = _mm256_mul_ps(comp, v_inv_dt2);

        // denom = wa + wb + alpha_tilde
        __m256 denom = _mm256_add_ps(_mm256_add_ps(wa, wb), alpha);
        __m256 safe_denom = _mm256_add_ps(denom, v_eps_tiny);
        __m256 denom_mask_cmp = _mm256_cmp_ps(denom, _mm256_set1_ps(1e-10f), _CMP_GT_OQ);
        __m256 denom_mask = _mm256_and_ps(denom_mask_cmp, v_one);

        // delta_lambda = -(C + alpha * lambda) / denom
        __m256 numerator = _mm256_add_ps(C, _mm256_mul_ps(alpha, lam));
        __m256 neg_num = _mm256_sub_ps(_mm256_setzero_ps(), numerator);
        __m256 delta_lambda = _mm256_div_ps(neg_num, safe_denom);
        delta_lambda = _mm256_mul_ps(delta_lambda, _mm256_mul_ps(active, _mm256_mul_ps(dist_mask, denom_mask)));

        // Update lambda
        __m256 new_lam = _mm256_add_ps(lam, delta_lambda);
        _mm256_storeu_ps(&blam[b], new_lam);

        // Corrections
        __m256 corr_a = _mm256_mul_ps(wa, delta_lambda);
        __m256 corr_b = _mm256_mul_ps(wb, delta_lambda);

        // We must scatter the corrections back -- AVX2 has no scatter.
        // Extract and apply individually.
        float corr_a_arr[8], corr_b_arr[8];
        float nx_arr[8], ny_arr[8], nz_arr[8];
        _mm256_storeu_ps(corr_a_arr, corr_a);
        _mm256_storeu_ps(corr_b_arr, corr_b);
        _mm256_storeu_ps(nx_arr, nx);
        _mm256_storeu_ps(ny_arr, ny);
        _mm256_storeu_ps(nz_arr, nz);

        for (int k = 0; k < 8; k++) {
            uint32_t ia = bca[b + k], ib = bcb[b + k];
            spx[ia] += nx_arr[k] * corr_a_arr[k];
            spy[ia] += ny_arr[k] * corr_a_arr[k];
            spz[ia] += nz_arr[k] * corr_a_arr[k];
            spx[ib] -= nx_arr[k] * corr_b_arr[k];
            spy[ib] -= ny_arr[k] * corr_b_arr[k];
            spz[ib] -= nz_arr[k] * corr_b_arr[k];
        }
    }

    // Scalar tail for remaining bonds
    for (uint32_t i = simd_end; i < count; i++) {
        uint32_t b = start + i;
        float active_f = 1.0f - static_cast<float>(bbrk[b]);
        uint32_t ia = bca[b], ib = bcb[b];
        float dx = spx[ia] - spx[ib];
        float dy = spy[ia] - spy[ib];
        float dz = spz[ia] - spz[ib];
        float dist_sq_s = dx*dx + dy*dy + dz*dz;
        float dist_s = std::sqrt(dist_sq_s);
        float safe_dist_s = dist_s + 1e-20f;
        float inv_dist_s = 1.0f / safe_dist_s;
        float dm = (dist_s > 1e-7f) ? 1.0f : 0.0f;
        inv_dist_s *= dm;
        float nxs = dx * inv_dist_s, nys = dy * inv_dist_s, nzs = dz * inv_dist_s;
        float C_s = dist_s - brest[b];
        float wa_s = sim[ia], wb_s = sim[ib];
        float at = bcomp[b] * inv_dt2;
        float den = wa_s + wb_s + at;
        float sd = den + 1e-20f;
        float dmask = (den > 1e-10f) ? 1.0f : 0.0f;
        float dl = -(C_s + at * blam[b]) / sd;
        dl *= active_f * dm * dmask;
        blam[b] += dl;
        float ca = wa_s * dl, cb = wb_s * dl;
        spx[ia] += nxs * ca; spy[ia] += nys * ca; spz[ia] += nzs * ca;
        spx[ib] -= nxs * cb; spy[ib] -= nys * cb; spz[ib] -= nzs * cb;
    }
}
#endif

// ── AVX2 solver substep ──

void solver_avx2_substep(SolverState& state, BondSystem& bonds,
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

    // 2. Reset lambdas
    if (bonds.count > 0) {
        std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
    }

    // 3. SOLVE: N iterations x 6 colors (matching baseline GS schedule)
    // Each color's bonds are independent -- no two share an endpoint.
    // This ensures the same Gauss-Seidel convergence behavior as baseline.
    for (int iter = 0; iter < num_iterations; iter++) {
        for (int color = 0; color < 6; color++) {
            uint32_t start = bonds.color_offsets[color];
            uint32_t end = bonds.color_offsets[color + 1];
            if (start >= end) continue;
#ifdef __AVX2__
            solve_bonds_avx2(state, bonds, inv_dt2, start, end);
#else
            // Scalar fallback: same kernel, respecting color boundaries
            for (uint32_t b = start; b < end; b++) {
                float active_f = 1.0f - static_cast<float>(bonds.broken[b]);
                uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
                float dx = state.px[ia] - state.px[ib];
                float dy = state.py[ia] - state.py[ib];
                float dz = state.pz[ia] - state.pz[ib];
                float dist_sq = dx*dx + dy*dy + dz*dz;
                float dist = std::sqrt(dist_sq);
                float safe_dist = dist + 1e-20f;
                float inv_dist = 1.0f / safe_dist;
                float dm = (dist > 1e-7f) ? 1.0f : 0.0f;
                inv_dist *= dm;
                float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
                float C = dist - bonds.rest_distance[b];
                float wa = state.inv_mass[ia], wb = state.inv_mass[ib];
                float at = bonds.compliance[b] * inv_dt2;
                float den = wa + wb + at;
                float sd = den + 1e-20f;
                float dmask = (den > 1e-10f) ? 1.0f : 0.0f;
                float dl = -(C + at * bonds.lambda[b]) / sd;
                dl *= active_f * dm * dmask;
                bonds.lambda[b] += dl;
                float ca = wa * dl, cb = wb * dl;
                state.px[ia] += nx * ca; state.py[ia] += ny * ca; state.pz[ia] += nz * ca;
                state.px[ib] -= nx * cb; state.py[ib] -= ny * cb; state.pz[ib] -= nz * cb;
            }
#endif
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
