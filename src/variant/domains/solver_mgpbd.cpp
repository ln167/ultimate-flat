// MGPBD: Projective Dynamics + AMG global solve (Li et al. 2025)
//
// POSITION-SPACE solver. Unknowns are cell positions (3 floats per cell),
// NOT bond lambdas (1 float per bond) like our pcg_jacobi/pcg_amg solvers.
//
// Uses the Projective Dynamics (Bouaziz 2014) local-global split:
//   LOCAL:  project each bond onto its distance constraint manifold
//   GLOBAL: solve (M/h^2 + L) * x = rhs with PCG + AMG V-cycle
//
// Key advantage: the system matrix (M/h^2 + L) depends ONLY on topology
// (masses and bond connectivity), not positions. Pre-factorize once per
// topology change, reuse across PD iterations and substeps.
//
// Per-axis decomposition: axis-aligned lattice bonds decompose into 3
// independent N x N systems (one per coordinate). Build ONE matrix + ONE
// AMG hierarchy, solve 3 times per PD iteration (different RHS each time).
//
// Self-contained: everything needed is in this file. No shared state.

#include "variant/domains/solver_variants.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>
#include <numeric>

// ========================================================================
// CSR matrix (cell-space, N x N where N = active cells)
// ========================================================================

struct MgCSR {
    std::vector<float> val;
    std::vector<int>   col;
    std::vector<int>   ptr;     // size = n+1
    std::vector<float> diag;    // extracted diagonal
    int n = 0;

    void spmv(const float* __restrict x, float* __restrict y) const {
        for (int i = 0; i < n; i++) {
            float s = 0.0f;
            for (int k = ptr[i]; k < ptr[i + 1]; k++)
                s += val[k] * x[col[k]];
            y[i] = s;
        }
    }
};

// ========================================================================
// Prolongation operator (sparse rectangular, CSR)
// ========================================================================

struct MgProlongOp {
    std::vector<float> val;
    std::vector<int>   col;
    std::vector<int>   ptr;  // size = fine_n + 1
    int fine_n  = 0;
    int coarse_n = 0;

    void prolongate(const float* coarse, float* fine) const {
        for (int i = 0; i < fine_n; i++) {
            float s = 0.0f;
            for (int k = ptr[i]; k < ptr[i + 1]; k++)
                s += val[k] * coarse[col[k]];
            fine[i] += s;
        }
    }

    void restrict_op(const float* fine, float* coarse) const {
        for (int i = 0; i < fine_n; i++) {
            for (int k = ptr[i]; k < ptr[i + 1]; k++)
                coarse[col[k]] += val[k] * fine[i];
        }
    }
};

// ========================================================================
// AMG level
// ========================================================================

struct MgAMGLevel {
    MgCSR A;
    MgProlongOp P;
    std::vector<float> x, rhs, res, tmp;

    void alloc(int m) {
        x.assign(m, 0.0f);
        rhs.assign(m, 0.0f);
        res.assign(m, 0.0f);
        tmp.assign(m, 0.0f);
    }
};

// ========================================================================
// Build cell-space system matrix (M/h^2 + L)
//
// For each active cell i (inv_mass > 0):
//   diagonal: mass_i / dt^2 + sum of w_b for all bonds touching cell i
//   off-diagonal A[i,j] = -w_b if bond between i and j
//
// w_b = 1 / compliance_b (physical stiffness)
//
// This is a weighted graph Laplacian + mass/inertia diagonal.
// CONSTANT when topology doesn't change.
// ========================================================================

// ========================================================================
// AMG: Ruge-Stuben C/F splitting (copied from solver_pcg_amg.cpp, adapted)
// ========================================================================

enum MgCFTag : uint8_t { MG_CF_UNDECIDED = 0, MG_CF_COARSE = 1, MG_CF_FINE = 2 };

static void mg_cf_splitting(const MgCSR& A,
                             std::vector<MgCFTag>& cf,
                             std::vector<std::vector<int>>& strong_neighbors,
                             std::vector<std::vector<int>>& strong_dependents) {
    int n = A.n;
    cf.assign(n, MG_CF_UNDECIDED);
    strong_neighbors.resize(n);
    strong_dependents.resize(n);

    // Strength of connection: |A[i,j]| > 0.25 * max_offdiag for row i
    for (int i = 0; i < n; i++) {
        strong_neighbors[i].clear();
        float max_offdiag = 0.0f;
        for (int k = A.ptr[i]; k < A.ptr[i + 1]; k++) {
            if (A.col[k] != i) {
                float absv = std::abs(A.val[k]);
                if (absv > max_offdiag) max_offdiag = absv;
            }
        }
        float threshold = 0.25f * max_offdiag;
        for (int k = A.ptr[i]; k < A.ptr[i + 1]; k++) {
            int j = A.col[k];
            if (j != i && std::abs(A.val[k]) > threshold) {
                strong_neighbors[i].push_back(j);
            }
        }
    }

    // Transpose
    for (int i = 0; i < n; i++) strong_dependents[i].clear();
    for (int i = 0; i < n; i++) {
        for (int j : strong_neighbors[i])
            strong_dependents[j].push_back(i);
    }

    // C/F splitting: Ruge-Stuben first pass
    std::vector<int> lambda(n);
    for (int i = 0; i < n; i++)
        lambda[i] = static_cast<int>(strong_dependents[i].size());

    int remaining = n;
    while (remaining > 0) {
        int best = -1, best_lam = -1;
        for (int i = 0; i < n; i++) {
            if (cf[i] == MG_CF_UNDECIDED && lambda[i] > best_lam) {
                best_lam = lambda[i];
                best = i;
            }
        }
        if (best < 0) break;

        cf[best] = MG_CF_COARSE;
        remaining--;

        for (int dep : strong_dependents[best]) {
            if (cf[dep] == MG_CF_UNDECIDED) {
                cf[dep] = MG_CF_FINE;
                remaining--;
                for (int dep2 : strong_dependents[dep]) {
                    if (cf[dep2] == MG_CF_UNDECIDED)
                        lambda[dep2]++;
                }
            }
        }
    }

    for (int i = 0; i < n; i++) {
        if (cf[i] == MG_CF_UNDECIDED) cf[i] = MG_CF_COARSE;
    }
}

// ========================================================================
// AMG: Build prolongation operator
// ========================================================================

static void mg_build_prolongation(const MgCSR& A,
                                   const std::vector<MgCFTag>& cf,
                                   const std::vector<std::vector<int>>& strong_neighbors,
                                   MgProlongOp& P) {
    int n = A.n;
    std::vector<int> c_index(n, -1);
    int coarse_n = 0;
    for (int i = 0; i < n; i++) {
        if (cf[i] == MG_CF_COARSE)
            c_index[i] = coarse_n++;
    }

    P.fine_n = n;
    P.coarse_n = coarse_n;
    P.ptr.resize(n + 1);

    if (coarse_n == 0) {
        P.ptr.assign(n + 1, 0);
        return;
    }

    // Count entries per row
    for (int i = 0; i < n; i++) {
        if (cf[i] == MG_CF_COARSE) {
            P.ptr[i + 1] = 1;
        } else {
            int count = 0;
            for (int j : strong_neighbors[i]) {
                if (cf[j] == MG_CF_COARSE) count++;
            }
            P.ptr[i + 1] = (count > 0) ? count : 0;
        }
    }

    // Prefix sum
    P.ptr[0] = 0;
    for (int i = 0; i < n; i++)
        P.ptr[i + 1] += P.ptr[i];

    int nnz = P.ptr[n];
    P.val.resize(nnz);
    P.col.resize(nnz);

    // Fill entries
    for (int i = 0; i < n; i++) {
        int pos = P.ptr[i];
        if (cf[i] == MG_CF_COARSE) {
            P.val[pos] = 1.0f;
            P.col[pos] = c_index[i];
        } else {
            float aii = A.diag[i];
            if (aii < 1e-30f) aii = 1.0f;

            float wsum = 0.0f;
            int count = 0;
            int start = P.ptr[i];
            int end = P.ptr[i + 1];

            for (int j : strong_neighbors[i]) {
                if (cf[j] == MG_CF_COARSE && count < (end - start)) {
                    float aij = 0.0f;
                    for (int k = A.ptr[i]; k < A.ptr[i + 1]; k++) {
                        if (A.col[k] == j) { aij = A.val[k]; break; }
                    }
                    float w = -aij / aii;
                    P.val[start + count] = w;
                    P.col[start + count] = c_index[j];
                    wsum += w;
                    count++;
                }
            }

            if (std::abs(wsum) > 1e-30f) {
                float inv_wsum = 1.0f / wsum;
                for (int k = start; k < start + count; k++)
                    P.val[k] *= inv_wsum;
            }
        }
    }
}

// ========================================================================
// AMG: Galerkin coarse operator A_c = P^T * A * P
// ========================================================================

static void mg_galerkin(MgCSR& Ac, const MgCSR& Af, const MgProlongOp& P) {
    int fn = Af.n;
    int cn = P.coarse_n;

    if (cn == 0) { Ac.n = 0; return; }

    Ac.n = cn;
    Ac.diag.assign(cn, 0.0f);

    // Build P^T as list of (fine_row, weight) per coarse column
    std::vector<std::vector<std::pair<int,float>>> pt_cols(cn);
    for (int i = 0; i < fn; i++) {
        for (int k = P.ptr[i]; k < P.ptr[i + 1]; k++)
            pt_cols[P.col[k]].push_back({i, P.val[k]});
    }

    struct Entry { int col; float val; };
    std::vector<std::vector<Entry>> crows(cn);
    std::vector<float> racc(cn, 0.0f);
    std::vector<bool>  touched(cn, false);
    std::vector<int>   touched_list;

    for (int I = 0; I < cn; I++) {
        touched_list.clear();

        for (auto& [i, pt_val] : pt_cols[I]) {
            for (int ka = Af.ptr[i]; ka < Af.ptr[i + 1]; ka++) {
                int j = Af.col[ka];
                float aij = Af.val[ka];
                for (int kp = P.ptr[j]; kp < P.ptr[j + 1]; kp++) {
                    int J = P.col[kp];
                    float pjJ = P.val[kp];
                    float contrib = pt_val * aij * pjJ;
                    if (!touched[J]) {
                        touched[J] = true;
                        touched_list.push_back(J);
                        racc[J] = 0.0f;
                    }
                    racc[J] += contrib;
                }
            }
        }

        for (int J : touched_list) {
            if (std::abs(racc[J]) > 1e-30f) {
                crows[I].push_back({J, racc[J]});
                if (I == J) Ac.diag[I] = racc[J];
            }
            touched[J] = false;
            racc[J] = 0.0f;
        }
    }

    // Build CSR
    Ac.ptr.resize(cn + 1);
    Ac.ptr[0] = 0;
    for (int I = 0; I < cn; I++)
        Ac.ptr[I + 1] = Ac.ptr[I] + static_cast<int>(crows[I].size());
    int nnz = Ac.ptr[cn];
    Ac.val.resize(nnz);
    Ac.col.resize(nnz);
    for (int I = 0; I < cn; I++) {
        int pos = Ac.ptr[I];
        for (const auto& e : crows[I]) {
            Ac.val[pos] = e.val;
            Ac.col[pos] = e.col;
            pos++;
        }
    }
}

// ========================================================================
// AMG: Build full hierarchy
// ========================================================================

static void mg_build_hierarchy(std::vector<MgAMGLevel>& levels, const MgCSR& A0) {
    levels.clear();
    if (A0.n == 0) return;

    levels.emplace_back();
    levels[0].A = A0;
    levels[0].alloc(A0.n);

    int max_levels = 6;
    int min_coarse = 50;

    while (static_cast<int>(levels.size()) < max_levels) {
        auto& finest = levels.back();
        int fn = finest.A.n;
        if (fn <= min_coarse) break;

        std::vector<MgCFTag> cf;
        std::vector<std::vector<int>> strong_nbrs, strong_deps;
        mg_cf_splitting(finest.A, cf, strong_nbrs, strong_deps);

        MgProlongOp P;
        mg_build_prolongation(finest.A, cf, strong_nbrs, P);

        if (P.coarse_n == 0 || P.coarse_n >= fn) break;

        MgCSR Ac;
        mg_galerkin(Ac, finest.A, P);
        if (Ac.n == 0) break;

        finest.P = std::move(P);

        levels.emplace_back();
        auto& coarse = levels.back();
        coarse.A = std::move(Ac);
        coarse.alloc(coarse.A.n);
    }
}

// ========================================================================
// Damped Jacobi smoother
// ========================================================================

static void mg_jacobi(const MgCSR& A, const float* rhs, float* x,
                       float* tmp, int iters) {
    float omega = 2.0f / 3.0f;
    float omm = 1.0f - omega;
    int n = A.n;
    for (int it = 0; it < iters; it++) {
        for (int i = 0; i < n; i++) {
            float off = 0.0f;
            for (int k = A.ptr[i]; k < A.ptr[i + 1]; k++)
                if (A.col[k] != i) off += A.val[k] * x[A.col[k]];
            float d = A.diag[i];
            tmp[i] = (d > 1e-30f) ? omm * x[i] + omega * (rhs[i] - off) / d : 0.0f;
        }
        std::memcpy(x, tmp, n * sizeof(float));
    }
}

// ========================================================================
// AMG V-cycle
// ========================================================================

static void mg_vcycle(std::vector<MgAMGLevel>& levels, int idx,
                       float* x, const float* rhs) {
    auto& lv = levels[idx];
    int n = lv.A.n;

    if (idx == static_cast<int>(levels.size()) - 1) {
        mg_jacobi(lv.A, rhs, x, lv.tmp.data(), 50);
        return;
    }

    // Pre-smooth
    mg_jacobi(lv.A, rhs, x, lv.tmp.data(), 2);

    // Residual: res = rhs - A*x
    lv.A.spmv(x, lv.res.data());
    for (int i = 0; i < n; i++) lv.res[i] = rhs[i] - lv.res[i];

    // Restrict to coarse
    auto& coarse = levels[idx + 1];
    std::memset(coarse.rhs.data(), 0, coarse.A.n * sizeof(float));
    lv.P.restrict_op(lv.res.data(), coarse.rhs.data());

    // Recurse
    std::memset(coarse.x.data(), 0, coarse.A.n * sizeof(float));
    mg_vcycle(levels, idx + 1, coarse.x.data(), coarse.rhs.data());

    // Prolongate correction
    lv.P.prolongate(coarse.x.data(), x);

    // Post-smooth
    mg_jacobi(lv.A, rhs, x, lv.tmp.data(), 2);
}

// ========================================================================
// PCG with AMG V-cycle preconditioner
// ========================================================================

static float mg_dot(const float* a, const float* b, int n) {
    float s = 0.0f;
    for (int i = 0; i < n; i++) s += a[i] * b[i];
    return s;
}

static void mg_pcg(MgCSR& A, std::vector<MgAMGLevel>& levels,
                    const float* b, float* x, int max_iter,
                    float* r, float* z, float* p, float* Ap) {
    int n = A.n;
    if (n == 0) return;

    // r = b - A*x (x may be warm from previous PD iteration)
    A.spmv(x, Ap); // use Ap as temp
    for (int i = 0; i < n; i++) r[i] = b[i] - Ap[i];

    // z = precond(r)
    std::memset(z, 0, n * sizeof(float));
    if (!levels.empty()) {
        std::memset(levels[0].x.data(), 0, n * sizeof(float));
        mg_vcycle(levels, 0, z, r);
    } else {
        for (int i = 0; i < n; i++)
            z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;
    }

    std::memcpy(p, z, n * sizeof(float));
    float rz = mg_dot(r, z, n);
    if (rz < 1e-30f) return;

    for (int iter = 0; iter < max_iter; iter++) {
        A.spmv(p, Ap);
        float pAp = mg_dot(p, Ap, n);
        if (std::abs(pAp) < 1e-30f) break;

        float alpha = rz / pAp;
        for (int i = 0; i < n; i++) x[i] += alpha * p[i];
        for (int i = 0; i < n; i++) r[i] -= alpha * Ap[i];

        float rnorm = mg_dot(r, r, n);
        if (rnorm < 1e-20f) return;

        // Precondition
        std::memset(z, 0, n * sizeof(float));
        if (!levels.empty()) {
            std::memset(levels[0].x.data(), 0, n * sizeof(float));
            mg_vcycle(levels, 0, z, r);
        } else {
            for (int i = 0; i < n; i++)
                z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;
        }

        float rz_new = mg_dot(r, z, n);
        float beta = (std::abs(rz) > 1e-30f) ? rz_new / rz : 0.0f;
        for (int i = 0; i < n; i++) p[i] = z[i] + beta * p[i];
        rz = rz_new;
    }
}

// ========================================================================
// Cached state
// ========================================================================

static constexpr uint32_t kMgpbdTopoOffset = 0x2000'0000u;
static constexpr int kPCGItersPerPD = 4;

// Bond info for PD local step (defined outside the anonymous struct for MSVC)
struct MgBondInfo {
    uint32_t global_idx;
    int compact_a, compact_b;
    float rest_dist;
    float weight; // 1/compliance
};

static struct {
    uint32_t topo_ver = UINT32_MAX;

    // Cell-space system matrix (M/h^2 + L), same for all 3 axes
    MgCSR sys;
    std::vector<MgAMGLevel> hier;

    // Compact cell indexing: cell_compact[global_idx] = compact 0..N-1, or -1
    std::vector<int> cell_compact;
    std::vector<uint32_t> compact_to_global; // reverse map
    int n_cells = 0;

    // Bond data for local step
    std::vector<MgBondInfo> active_bonds;
    int n_bonds = 0;

    // Per-axis position buffers (compact indexing)
    std::vector<float> pos_x, pos_y, pos_z;     // current PD positions
    std::vector<float> pred_x, pred_y, pred_z;   // predicted positions

    // PCG scratch (reused for each axis solve)
    std::vector<float> rhs, r, z, p, Ap;

    // Mass/dt^2 per compact cell (for RHS building)
    std::vector<float> mass_inv_dt2;
} s_mgpbd;

// ========================================================================
// MGPBD solver substep
// ========================================================================

void solver_mgpbd_substep(SolverState& state, BondSystem& bonds,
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

    // ── 2. BUILD/REUSE SYSTEM ──
    uint32_t our_key = bonds.topology_version + kMgpbdTopoOffset;
    bool need_rebuild = (our_key != s_mgpbd.topo_ver);

    if (need_rebuild) {
        s_mgpbd.topo_ver = our_key;

        // Build compact cell indexing (active cells only, inv_mass > 0)
        s_mgpbd.cell_compact.assign(state.count, -1);
        s_mgpbd.compact_to_global.clear();
        s_mgpbd.compact_to_global.reserve(state.active_count);

        for (uint32_t a = 0; a < state.active_count; a++) {
            uint32_t i = state.active_cells[a];
            s_mgpbd.cell_compact[i] = static_cast<int>(s_mgpbd.compact_to_global.size());
            s_mgpbd.compact_to_global.push_back(i);
        }
        s_mgpbd.n_cells = static_cast<int>(s_mgpbd.compact_to_global.size());
        int nc = s_mgpbd.n_cells;

        // Build active bonds list with compact indices
        s_mgpbd.active_bonds.clear();
        s_mgpbd.active_bonds.reserve(bonds.count);
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;
            int ca = s_mgpbd.cell_compact[bonds.cell_a[b]];
            int cb = s_mgpbd.cell_compact[bonds.cell_b[b]];
            // Skip bonds where both endpoints are static (neither in compact)
            // For bonds with one static endpoint, we still need them for projection
            // but they only affect the dynamic cell's position
            if (ca < 0 && cb < 0) continue;

            s_mgpbd.active_bonds.push_back({
                b, ca, cb, bonds.rest_distance[b], 1.0f / bonds.compliance[b]
            });
        }
        s_mgpbd.n_bonds = static_cast<int>(s_mgpbd.active_bonds.size());

        // Build cell-space system matrix (M/h^2 + L)
        // Only dynamic cells are in the system. Static cells provide boundary conditions.
        {
            s_mgpbd.sys.n = nc;
            s_mgpbd.sys.diag.assign(nc, 0.0f);

            // Count neighbors per cell (for CSR allocation)
            // Use a set to avoid duplicates (shouldn't happen in lattice, but be safe)
            std::vector<std::vector<std::pair<int,float>>> cell_adj(nc);

            for (const auto& bi : s_mgpbd.active_bonds) {
                if (bi.compact_a >= 0 && bi.compact_b >= 0) {
                    // Both dynamic: mutual coupling
                    cell_adj[bi.compact_a].push_back({bi.compact_b, bi.weight});
                    cell_adj[bi.compact_b].push_back({bi.compact_a, bi.weight});
                    s_mgpbd.sys.diag[bi.compact_a] += bi.weight;
                    s_mgpbd.sys.diag[bi.compact_b] += bi.weight;
                } else if (bi.compact_a >= 0) {
                    // Only a is dynamic: bond to static cell adds to diagonal only
                    s_mgpbd.sys.diag[bi.compact_a] += bi.weight;
                } else if (bi.compact_b >= 0) {
                    // Only b is dynamic
                    s_mgpbd.sys.diag[bi.compact_b] += bi.weight;
                }
            }

            // Add mass/dt^2 to diagonal
            s_mgpbd.mass_inv_dt2.resize(nc);
            for (int ci = 0; ci < nc; ci++) {
                uint32_t gi = s_mgpbd.compact_to_global[ci];
                float mass = 1.0f / state.inv_mass[gi]; // mass = 1/inv_mass
                float m_over_h2 = mass * inv_dt2;
                s_mgpbd.sys.diag[ci] += m_over_h2;
                s_mgpbd.mass_inv_dt2[ci] = m_over_h2;
            }

            // Build CSR
            std::vector<int> nnz_per_row(nc);
            for (int i = 0; i < nc; i++)
                nnz_per_row[i] = 1 + static_cast<int>(cell_adj[i].size());

            s_mgpbd.sys.ptr.resize(nc + 1);
            s_mgpbd.sys.ptr[0] = 0;
            for (int i = 0; i < nc; i++)
                s_mgpbd.sys.ptr[i + 1] = s_mgpbd.sys.ptr[i] + nnz_per_row[i];

            int total_nnz = s_mgpbd.sys.ptr[nc];
            s_mgpbd.sys.val.assign(total_nnz, 0.0f);
            s_mgpbd.sys.col.assign(total_nnz, 0);

            for (int i = 0; i < nc; i++) {
                int pos = s_mgpbd.sys.ptr[i];
                s_mgpbd.sys.val[pos] = s_mgpbd.sys.diag[i];
                s_mgpbd.sys.col[pos] = i;
                pos++;
                for (const auto& [j, w] : cell_adj[i]) {
                    s_mgpbd.sys.val[pos] = -w;
                    s_mgpbd.sys.col[pos] = j;
                    pos++;
                }
            }
        }

        // Build AMG hierarchy
        mg_build_hierarchy(s_mgpbd.hier, s_mgpbd.sys);

        // Allocate scratch
        s_mgpbd.pos_x.resize(nc); s_mgpbd.pos_y.resize(nc); s_mgpbd.pos_z.resize(nc);
        s_mgpbd.pred_x.resize(nc); s_mgpbd.pred_y.resize(nc); s_mgpbd.pred_z.resize(nc);
        s_mgpbd.rhs.resize(nc);
        s_mgpbd.r.resize(nc); s_mgpbd.z.resize(nc);
        s_mgpbd.p.resize(nc); s_mgpbd.Ap.resize(nc);
    }

    int nc = s_mgpbd.n_cells;
    if (nc == 0) goto velocity_update;

    // ── 3. INITIALIZE PD POSITIONS FROM PREDICTED ──
    {
        for (int ci = 0; ci < nc; ci++) {
            uint32_t gi = s_mgpbd.compact_to_global[ci];
            s_mgpbd.pos_x[ci] = state.px[gi];
            s_mgpbd.pos_y[ci] = state.py[gi];
            s_mgpbd.pos_z[ci] = state.pz[gi];
            s_mgpbd.pred_x[ci] = state.px[gi];
            s_mgpbd.pred_y[ci] = state.py[gi];
            s_mgpbd.pred_z[ci] = state.pz[gi];
        }
    }

    // ── 4. PD LOCAL-GLOBAL ITERATIONS ──
    for (int pd_iter = 0; pd_iter < num_iterations; pd_iter++) {

        // ── LOCAL STEP: project bonds, accumulate RHS contributions ──
        // For each axis, rhs[ci] = mass/h^2 * pred[ci] + sum_bonds w_b * proj_contribution
        //
        // For a bond between dynamic cells a,b with projection targets p_a, p_b:
        //   rhs[a] += w_b * p_a,  rhs[b] += w_b * p_b
        //
        // For a bond from dynamic cell a to static cell (position fixed):
        //   p_a and p_b are the projections, but since the static cell's position
        //   is known (not a variable), its contribution moves to the RHS:
        //   rhs[a] += w_b * p_a + w_b * static_pos  (the off-diagonal -w_b * static_pos moves to RHS)
        //
        // Actually, let's think about this more carefully for the PD formulation.
        // The energy for distance constraint between i,j is:
        //   E = (w/2) * ||A*x - p||^2 where A*x = [x_i, x_j] and p = [p_i, p_j]
        // The global step gradient gives:
        //   sum_j A_j^T * S_j^T * S_j * A_j * x = sum_j A_j^T * S_j^T * p_j
        //
        // For distance constraint: S = [I, -I] so S^T*S = [[I, -I],[-I, I]]
        // and the contribution is the Laplacian. The RHS contribution is:
        //   A_j^T * S_j^T * p_j = A_j^T * [p_i - p_j, p_j - p_i] ... hmm
        //
        // Actually for distance constraints with the standard PD formulation:
        //   The constraint projects onto the target position pair.
        //   For a bond between i,j with rest distance d0:
        //     n = (x_i - x_j) / |x_i - x_j|
        //     p_i = (x_i + x_j)/2 + (d0/2)*n
        //     p_j = (x_i + x_j)/2 - (d0/2)*n
        //   The RHS contribution (for the standard PD formulation) per coordinate:
        //     For cell i from this bond: w * p_i = w * ((x_i+x_j)/2 + (d0/2)*n)
        //     For cell j from this bond: w * p_j = w * ((x_i+x_j)/2 - (d0/2)*n)
        //
        // But we need to be more careful. The standard PD global step for distance constraints:
        //   (M/h^2 + L) * x = M/h^2 * x_pred + J^T * p_proj
        //
        // where J^T * p_proj for a distance bond between i,j (per-axis):
        //   cell i gets: +w * (d0/2) * n_axis  (where n_axis is the axis component of the normal)
        //   cell j gets: -w * (d0/2) * n_axis
        //
        // Wait, let me derive this properly. The energy for a distance constraint is:
        //   E = (w/2) * ||(x_i - x_j) - d0 * n||^2
        // where n is the unit direction (computed in local step from current positions).
        //
        // Taking the derivative and setting to zero (per-axis, say x-coordinate):
        //   For cell i: w * (x_i - x_j - d0*nx) = 0  ->  contributes w*x_i - w*x_j = w*d0*nx to equation
        //   For cell j: -w * (x_i - x_j - d0*nx) = 0 -> contributes -w*x_i + w*x_j = -w*d0*nx
        //
        // The LHS is the Laplacian: L[i,i]+=w, L[j,j]+=w, L[i,j]-=w, L[j,i]-=w  ✓
        // The RHS contribution (per bond, per axis):
        //   rhs[i] += w * d0 * n_axis
        //   rhs[j] -= w * d0 * n_axis

        // Process each axis with the same matrix but different RHS
        float* pos_arrays[3] = { s_mgpbd.pos_x.data(), s_mgpbd.pos_y.data(), s_mgpbd.pos_z.data() };
        const float* pred_arrays[3] = { s_mgpbd.pred_x.data(), s_mgpbd.pred_y.data(), s_mgpbd.pred_z.data() };

        for (int axis = 0; axis < 3; axis++) {
            float* pos = pos_arrays[axis];
            const float* pred = pred_arrays[axis];
            float* rhs = s_mgpbd.rhs.data();

            // Initialize RHS with inertia term: M/h^2 * x_pred
            for (int ci = 0; ci < nc; ci++)
                rhs[ci] = s_mgpbd.mass_inv_dt2[ci] * pred[ci];

            // Add bond projection contributions
            for (int bi = 0; bi < s_mgpbd.n_bonds; bi++) {
                const auto& bond = s_mgpbd.active_bonds[bi];
                int ca = bond.compact_a;
                int cb = bond.compact_b;
                float w = bond.weight;
                float d0 = bond.rest_dist;

                // Get current positions for direction computation
                // Need all 3 axes for the direction vector
                float dx, dy, dz;
                float pos_a_x, pos_a_y, pos_a_z, pos_b_x, pos_b_y, pos_b_z;

                if (ca >= 0) {
                    pos_a_x = s_mgpbd.pos_x[ca];
                    pos_a_y = s_mgpbd.pos_y[ca];
                    pos_a_z = s_mgpbd.pos_z[ca];
                } else {
                    uint32_t ga = bonds.cell_a[bond.global_idx];
                    pos_a_x = state.px[ga];
                    pos_a_y = state.py[ga];
                    pos_a_z = state.pz[ga];
                }

                if (cb >= 0) {
                    pos_b_x = s_mgpbd.pos_x[cb];
                    pos_b_y = s_mgpbd.pos_y[cb];
                    pos_b_z = s_mgpbd.pos_z[cb];
                } else {
                    uint32_t gb = bonds.cell_b[bond.global_idx];
                    pos_b_x = state.px[gb];
                    pos_b_y = state.py[gb];
                    pos_b_z = state.pz[gb];
                }

                dx = pos_a_x - pos_b_x;
                dy = pos_a_y - pos_b_y;
                dz = pos_a_z - pos_b_z;
                float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (dist < 1e-10f) continue;
                float inv_dist = 1.0f / dist;

                float nx = dx * inv_dist;
                float ny = dy * inv_dist;
                float nz = dz * inv_dist;

                float n_axis;
                if (axis == 0) n_axis = nx;
                else if (axis == 1) n_axis = ny;
                else n_axis = nz;

                float rhs_contrib = w * d0 * n_axis;

                if (ca >= 0 && cb >= 0) {
                    // Both dynamic
                    rhs[ca] += rhs_contrib;
                    rhs[cb] -= rhs_contrib;
                } else if (ca >= 0) {
                    // a dynamic, b static: add +rhs_contrib to a
                    // Also need to move the off-diagonal contribution to RHS:
                    // The system equation for cell a has: ... - w * x_b = ...
                    // Since x_b is known (static), move it: rhs[a] += w * static_b_axis
                    float static_b_axis;
                    if (axis == 0) static_b_axis = pos_b_x;
                    else if (axis == 1) static_b_axis = pos_b_y;
                    else static_b_axis = pos_b_z;

                    rhs[ca] += rhs_contrib;
                    rhs[ca] += w * static_b_axis; // move -w*x_b to RHS
                } else if (cb >= 0) {
                    // b dynamic, a static
                    float static_a_axis;
                    if (axis == 0) static_a_axis = pos_a_x;
                    else if (axis == 1) static_a_axis = pos_a_y;
                    else static_a_axis = pos_a_z;

                    rhs[cb] -= rhs_contrib;
                    rhs[cb] += w * static_a_axis; // move -w*x_a to RHS
                }
            }

            // ── GLOBAL STEP: solve (M/h^2 + L) * x = rhs with PCG + AMG ──
            // Position is warm-started from current PD iterate
            mg_pcg(s_mgpbd.sys, s_mgpbd.hier,
                   rhs, pos, kPCGItersPerPD,
                   s_mgpbd.r.data(), s_mgpbd.z.data(),
                   s_mgpbd.p.data(), s_mgpbd.Ap.data());
        }
    }

    // ── 5. WRITE BACK SOLVED POSITIONS ──
    for (int ci = 0; ci < nc; ci++) {
        uint32_t gi = s_mgpbd.compact_to_global[ci];
        state.px[gi] = s_mgpbd.pos_x[ci];
        state.py[gi] = s_mgpbd.pos_y[ci];
        state.pz[gi] = s_mgpbd.pos_z[ci];
    }

    // ── 6. FORCE RECOVERY: solver-independent constitutive relation ──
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
