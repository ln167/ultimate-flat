// PCG + Jacobi Preconditioner (lambda-space) with nonlinear outer loop
// Textbook PCG with diagonal (Jacobi) preconditioning only — NO multigrid.
// Uses the same lambda-space system as pcg_geomg: (G + Ã)λ = -C
//
// CRITICAL: XPBD distance constraints are nonlinear. The system matrix depends on
// bond direction normals which change as positions update. An outer nonlinear loop
// re-linearizes (rebuilds system + RHS from current positions) each iteration.
// Without this, the solver converges beautifully to the solution of the WRONG
// (frozen) system, producing positions that diverge from GS XPBD.
//
// Structure: num_iterations outer loops × 1 PCG step each.
// Each outer loop: rebuild system → compute RHS → 1 PCG step → apply corrections.
// This matches GS's behavior of seeing fresh geometry at every iteration.
//
// Self-contained: everything needed is copied here from pcg_geomg. No shared state.

#include "variant/domains/solver_variants.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>

// ════════════════════════════════════════════════════════════════════════
// Sparse matrix (CSR, indexed by bond)
// ════════════════════════════════════════════════════════════════════════

struct JacLamCSR {
    std::vector<float> val;
    std::vector<int> col;
    std::vector<int> ptr;       // size = n_bonds+1
    std::vector<float> diag;    // extracted diagonal
    int n = 0;                  // number of rows (active bonds)

    void spmv(const float* __restrict x, float* __restrict y) const {
        for (int i = 0; i < n; i++) {
            float s = 0.0f;
            for (int k = ptr[i]; k < ptr[i + 1]; k++)
                s += val[k] * x[col[k]];
            y[i] = s;
        }
    }
};

// ════════════════════════════════════════════════════════════════════════
// Build lambda-space system matrix (G + Ã)
//
// G_{b,b} = w_{cell_a} + w_{cell_b}   (bond self-coupling)
// G_{b1,b2} = sign · w_shared_cell    (bonds sharing a cell)
//   sign = +1 if both are cell_a or both cell_b of shared cell
//   sign = -1 if one is cell_a and other is cell_b
// Ã_{b,b} = alpha_tilde = compliance / dt²
// ════════════════════════════════════════════════════════════════════════

static void jac_build_lambda_system(JacLamCSR& A,
                                     const BondSystem& bonds,
                                     const SolverState& state,
                                     float inv_dt2,
                                     const std::vector<int>& bond_compact,
                                     const std::vector<uint32_t>& active_bonds,
                                     int n_active) {
    if (n_active == 0) { A.n = 0; return; }

    // Step 2: build cell → bond adjacency (for finding bond-bond coupling)
    struct CellBond { int compact_idx; bool is_cell_a; };
    std::vector<std::vector<CellBond>> cell_bonds(state.count);

    for (int ci = 0; ci < n_active; ci++) {
        uint32_t b = active_bonds[ci];
        cell_bonds[bonds.cell_a[b]].push_back({ci, true});
        cell_bonds[bonds.cell_b[b]].push_back({ci, false});
    }

    // Step 3: count entries per row (diagonal + off-diagonals from shared cells)
    std::vector<int> nnz_per_row(n_active, 1); // 1 for diagonal
    A.diag.assign(n_active, 0.0f);

    for (int ci = 0; ci < n_active; ci++) {
        uint32_t b = active_bonds[ci];
        float w_a = state.inv_mass[bonds.cell_a[b]];
        float w_b = state.inv_mass[bonds.cell_b[b]];
        float alpha_tilde = bonds.compliance[b] * inv_dt2;
        A.diag[ci] = w_a + w_b + alpha_tilde;
    }

    // Count off-diagonal: for each cell, every pair of its bonds creates coupling
    for (uint32_t cell = 0; cell < state.count; cell++) {
        const auto& cb = cell_bonds[cell];
        for (size_t i = 0; i < cb.size(); i++) {
            nnz_per_row[cb[i].compact_idx] += static_cast<int>(cb.size()) - 1;
        }
    }

    // Step 4: build CSR structure
    A.n = n_active;
    A.ptr.resize(n_active + 1);
    A.ptr[0] = 0;
    for (int i = 0; i < n_active; i++)
        A.ptr[i + 1] = A.ptr[i] + nnz_per_row[i];

    int total_nnz = A.ptr[n_active];
    A.val.assign(total_nnz, 0.0f);
    A.col.assign(total_nnz, 0);

    // Fill diagonal
    std::vector<int> fill(n_active);
    for (int i = 0; i < n_active; i++) {
        fill[i] = A.ptr[i];
        A.val[fill[i]] = A.diag[i];
        A.col[fill[i]] = i;
        fill[i]++;
    }

    // Fill off-diagonal from shared cells
    for (uint32_t cell = 0; cell < state.count; cell++) {
        const auto& cb = cell_bonds[cell];
        if (cb.size() < 2) continue;

        float w_cell = state.inv_mass[cell];

        for (size_t i = 0; i < cb.size(); i++) {
            int ci = cb[i].compact_idx;
            bool ai = cb[i].is_cell_a;

            for (size_t j = 0; j < cb.size(); j++) {
                if (i == j) continue;
                int cj = cb[j].compact_idx;
                bool aj = cb[j].is_cell_a;

                uint32_t gb1 = active_bonds[ci], gb2 = active_bonds[cj];

                // Compute unit normals from current positions
                float dx1 = state.px[bonds.cell_a[gb1]] - state.px[bonds.cell_b[gb1]];
                float dy1 = state.py[bonds.cell_a[gb1]] - state.py[bonds.cell_b[gb1]];
                float dz1 = state.pz[bonds.cell_a[gb1]] - state.pz[bonds.cell_b[gb1]];
                float d1 = std::sqrt(dx1*dx1 + dy1*dy1 + dz1*dz1);
                if (d1 < 1e-10f) continue;
                float id1 = 1.0f / d1;
                float n1x = dx1*id1, n1y = dy1*id1, n1z = dz1*id1;

                float dx2 = state.px[bonds.cell_a[gb2]] - state.px[bonds.cell_b[gb2]];
                float dy2 = state.py[bonds.cell_a[gb2]] - state.py[bonds.cell_b[gb2]];
                float dz2 = state.pz[bonds.cell_a[gb2]] - state.pz[bonds.cell_b[gb2]];
                float d2 = std::sqrt(dx2*dx2 + dy2*dy2 + dz2*dz2);
                if (d2 < 1e-10f) continue;
                float id2 = 1.0f / d2;
                float n2x = dx2*id2, n2y = dy2*id2, n2z = dz2*id2;

                // Sign: +n if cell is cell_a of bond, -n if cell_b
                float s1 = ai ? 1.0f : -1.0f;
                float s2 = aj ? 1.0f : -1.0f;

                // G_{b1,b2} contribution from this shared cell:
                // w_cell * (s1*n1) · (s2*n2) = w_cell * s1 * s2 * (n1·n2)
                float ndot = n1x*n2x + n1y*n2y + n1z*n2z;
                float coupling = w_cell * s1 * s2 * ndot;

                A.val[fill[ci]] = coupling;
                A.col[fill[ci]] = cj;
                fill[ci]++;
            }
        }
    }
}

// ════════════════════════════════════════════════════════════════════════
// PCG with Jacobi (diagonal) preconditioner
// ════════════════════════════════════════════════════════════════════════

static int jac_pcg(JacLamCSR& A, const float* b, float* x, int max_iter,
                    float* r, float* z, float* p, float* Ap) {
    int n = A.n;
    if (n == 0) return 0;

    // r = b (x starts at 0)
    std::memcpy(r, b, n * sizeof(float));

    // z = Jacobi preconditioner: z[i] = r[i] / A_diag[i]
    for (int i = 0; i < n; i++)
        z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;

    std::memcpy(p, z, n * sizeof(float));
    float rz = 0.0f;
    for (int i = 0; i < n; i++) rz += r[i] * z[i];
    if (rz < 1e-30f) return 0;

    for (int iter = 0; iter < max_iter; iter++) {
        A.spmv(p, Ap);
        float pAp = 0.0f;
        for (int i = 0; i < n; i++) pAp += p[i] * Ap[i];
        if (std::abs(pAp) < 1e-30f) break;

        float alpha = rz / pAp;
        for (int i = 0; i < n; i++) x[i] += alpha * p[i];
        for (int i = 0; i < n; i++) r[i] -= alpha * Ap[i];

        float rnorm = 0.0f;
        for (int i = 0; i < n; i++) rnorm += r[i] * r[i];
        if (rnorm < 1e-20f) return iter + 1;

        // Jacobi preconditioner
        for (int i = 0; i < n; i++)
            z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;

        float rz_new = 0.0f;
        for (int i = 0; i < n; i++) rz_new += r[i] * z[i];
        float beta = (std::abs(rz) > 1e-30f) ? rz_new / rz : 0.0f;
        for (int i = 0; i < n; i++) p[i] = z[i] + beta * p[i];
        rz = rz_new;
    }
    return max_iter;
}

// ════════════════════════════════════════════════════════════════════════
// Cached state — own struct, NOT shared with pcg_geomg
// ════════════════════════════════════════════════════════════════════════

// Topology version offset: avoids cache collision with pcg_geomg when both
// solvers are benchmarked against fixtures that use topology_version = grid_dim.
// pcg_geomg uses raw topology_version; we add this offset so our cache key differs.
static constexpr uint32_t kJacTopoOffset = 0x8000'0000u;

static struct {
    uint32_t topo_ver = UINT32_MAX;
    JacLamCSR sys;
    std::vector<int> bond_compact;
    std::vector<uint32_t> active_bonds;
    int n_active = 0;
    // PCG scratch
    std::vector<float> sol, rhs_buf, r, z, p, Ap, delta_lam;
} s_jac;

// ════════════════════════════════════════════════════════════════════════
// PCG + Jacobi solver substep
// ════════════════════════════════════════════════════════════════════════

void solver_pcg_jacobi_substep(SolverState& state, BondSystem& bonds,
                                float dt, int num_iterations,
                                SolverWorkers* workers, bool use_simd) {
    (void)workers;
    (void)use_simd;

    if (bonds.count == 0 || state.active_count == 0) {
        solver_substep(state, bonds, dt, num_iterations, workers, use_simd);
        return;
    }

    float inv_dt2 = 1.0f / (dt * dt);
    float inv_dt = 1.0f / dt;

    // ── 1. PREDICT ──
    float neg_g_dt = -9.81f * dt;
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        state.prev_px[i] = state.px[i];
        state.prev_py[i] = state.py[i];
        state.prev_pz[i] = state.pz[i];
        state.vy[i] += neg_g_dt;
        state.px[i] += state.vx[i] * dt;
        state.py[i] += state.vy[i] * dt;
        state.pz[i] += state.vz[i] * dt;
    }

    // ── 2. ENSURE BOND INDEXING (topology-dependent, cached) ──
    {
        uint32_t our_key = bonds.topology_version + kJacTopoOffset;
        if (our_key != s_jac.topo_ver) {
            s_jac.topo_ver = our_key;

            // Build active bonds list (only changes on topology change)
            s_jac.active_bonds.clear();
            s_jac.bond_compact.assign(bonds.count, -1);
            for (uint32_t b = 0; b < bonds.count; b++) {
                if (!bonds.broken[b]) {
                    s_jac.bond_compact[b] = static_cast<int>(s_jac.active_bonds.size());
                    s_jac.active_bonds.push_back(b);
                }
            }
            s_jac.n_active = static_cast<int>(s_jac.active_bonds.size());

            // Allocate scratch
            int n = s_jac.n_active;
            s_jac.sol.resize(n); s_jac.rhs_buf.resize(n);
            s_jac.r.resize(n); s_jac.z.resize(n);
            s_jac.p.resize(n); s_jac.Ap.resize(n);
            s_jac.delta_lam.resize(n);
        }
    }

    {
    int n = s_jac.n_active;
    if (n == 0) goto velocity_update;

    // ── 3. NONLINEAR XPBD SOLVE (incremental, matches GS formulation) ──
    //
    // GS XPBD: Δλ = -(C + α̃·λ_acc) / (w + α̃); λ_acc += Δλ; apply Δx from Δλ
    // PCG equivalent: solve (G + α̃I)·Δλ = -(C + α̃·λ_acc) for the INCREMENT,
    // accumulate λ_acc += Δλ, apply position corrections from Δλ.
    //
    // This matches GS's behavior:
    //   - RHS includes α̃·λ_accumulated (compliance-scaled prior correction)
    //   - We solve for the increment, not the total
    //   - λ accumulates across iterations (like GS)
    //   - System is re-linearized each iteration (fresh C, fresh normals)
    //
    // With num_iterations outer loops × 1 PCG step each:
    //   each step sees updated positions AND accumulated lambda.

    // Zero accumulated lambda at start of substep
    std::memset(s_jac.sol.data(), 0, n * sizeof(float)); // sol = λ_accumulated

    for (int outer = 0; outer < num_iterations; outer++) {

        // 3a. Build system matrix from CURRENT positions (re-linearize)
        jac_build_lambda_system(s_jac.sys, bonds, state, inv_dt2,
                                s_jac.bond_compact, s_jac.active_bonds,
                                s_jac.n_active);

        // 3b. Build RHS: -(C + α̃ · λ_accumulated) from CURRENT positions
        //     This is the XPBD incremental formulation, matching GS exactly.
        float* rhs = s_jac.rhs_buf.data();
        const float* lam_acc = s_jac.sol.data();
        for (int ci = 0; ci < n; ci++) {
            uint32_t b = s_jac.active_bonds[ci];
            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            float C = dist - bonds.rest_distance[b];
            float alpha_tilde = bonds.compliance[b] * inv_dt2;
            rhs[ci] = -(C + alpha_tilde * lam_acc[ci]);
        }

        // 3c. 1 PCG step for Δλ (increment)
        float* dlam = s_jac.delta_lam.data();
        std::memset(dlam, 0, n * sizeof(float));
        jac_pcg(s_jac.sys,
                rhs, dlam, 1,
                s_jac.r.data(), s_jac.z.data(),
                s_jac.p.data(), s_jac.Ap.data());

        // 3d. Accumulate lambda and apply corrections from Δλ
        for (int ci = 0; ci < n; ci++) {
            s_jac.sol[ci] += dlam[ci]; // λ_accumulated += Δλ

            uint32_t b = s_jac.active_bonds[ci];
            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];

            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            if (dist < 1e-10f) continue;

            float idist = 1.0f / dist;
            float nx = dx*idist, ny = dy*idist, nz = dz*idist;

            float corr_a = state.inv_mass[ia] * dlam[ci];
            float corr_b = state.inv_mass[ib] * dlam[ci];

            state.px[ia] += nx * corr_a; state.py[ia] += ny * corr_a; state.pz[ia] += nz * corr_a;
            state.px[ib] -= nx * corr_b; state.py[ib] -= ny * corr_b; state.pz[ib] -= nz * corr_b;
        }
    } // end outer loop
    }

    // ── 4. FORCE RECOVERY: solver-independent constitutive relation ──
    recover_bond_forces(state, bonds, inv_dt2);

velocity_update:
    // ── 7. VELOCITY UPDATE ──
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
        state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
        state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
    }
}
