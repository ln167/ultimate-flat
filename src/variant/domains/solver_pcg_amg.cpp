// PCG + Algebraic Multigrid Preconditioner (lambda-space)
// Classical Ruge-Stuben AMG with strength-of-connection coarsening.
// Uses the same lambda-space system as pcg_jacobi: (G + A~)lambda = -C
//
// Key advantage over pcg_geomg: coarsening is based on the constraint graph
// (algebraic), not grid coordinates (geometric). This means:
//   - No grid_dim needed for hierarchy construction
//   - No stale-normals issue from geometric aggregation
//   - Better coarsening for irregular/broken topologies
//
// Self-contained: everything needed is copied here. No shared state with other solvers.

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
// Sparse matrix (CSR, indexed by bond)
// ========================================================================

struct AmgLamCSR {
    std::vector<float> val;
    std::vector<int>   col;
    std::vector<int>   ptr;     // size = n+1
    std::vector<float> diag;    // extracted diagonal
    int n = 0;                  // number of rows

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
// Prolongation operator in CSR format (sparse rectangular matrix)
// ========================================================================

struct ProlongOp {
    std::vector<float> val;
    std::vector<int>   col;
    std::vector<int>   ptr;  // size = fine_n + 1
    int fine_n  = 0;
    int coarse_n = 0;

    // P * x: prolongate coarse -> fine
    void prolongate(const float* coarse, float* fine) const {
        for (int i = 0; i < fine_n; i++) {
            float s = 0.0f;
            for (int k = ptr[i]; k < ptr[i + 1]; k++)
                s += val[k] * coarse[col[k]];
            fine[i] += s;
        }
    }

    // P^T * x: restrict fine -> coarse
    void restrict(const float* fine, float* coarse) const {
        for (int i = 0; i < fine_n; i++) {
            for (int k = ptr[i]; k < ptr[i + 1]; k++)
                coarse[col[k]] += val[k] * fine[i];
        }
    }
};

// ========================================================================
// AMG level
// ========================================================================

struct AMGLevel {
    AmgLamCSR A;              // system matrix at this level
    ProlongOp P;              // prolongation to next finer level
    std::vector<float> x, rhs, res, tmp;  // scratch buffers

    void alloc(int m) {
        x.assign(m, 0.0f);
        rhs.assign(m, 0.0f);
        res.assign(m, 0.0f);
        tmp.assign(m, 0.0f);
    }
};

// ========================================================================
// Build lambda-space system matrix (G + A~)
// Identical to pcg_jacobi's build — copied to keep self-contained.
// ========================================================================

static void amg_build_lambda_system(AmgLamCSR& A,
                                     const BondSystem& bonds,
                                     const SolverState& state,
                                     float inv_dt2,
                                     std::vector<int>& bond_compact,
                                     int& n_active) {
    // Step 1: identify active (unbroken) bonds, build compact indexing
    bond_compact.assign(bonds.count, -1);
    std::vector<uint32_t> active_bonds;
    active_bonds.reserve(bonds.count);
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (!bonds.broken[b]) {
            bond_compact[b] = static_cast<int>(active_bonds.size());
            active_bonds.push_back(b);
        }
    }
    n_active = static_cast<int>(active_bonds.size());
    if (n_active == 0) { A.n = 0; return; }

    // Step 2: build cell -> bond adjacency (for finding bond-bond coupling)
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

                float s1 = ai ? 1.0f : -1.0f;
                float s2 = aj ? 1.0f : -1.0f;

                float ndot = n1x*n2x + n1y*n2y + n1z*n2z;
                float coupling = w_cell * s1 * s2 * ndot;

                A.val[fill[ci]] = coupling;
                A.col[fill[ci]] = cj;
                fill[ci]++;
            }
        }
    }
}

// ========================================================================
// AMG: Classical Ruge-Stuben C/F splitting
// ========================================================================

// Point classification
enum CFTag : uint8_t { CF_UNDECIDED = 0, CF_COARSE = 1, CF_FINE = 2 };

// Build strength-of-connection sets and perform C/F splitting
static void amg_cf_splitting(const AmgLamCSR& A,
                              std::vector<CFTag>& cf,
                              std::vector<std::vector<int>>& strong_neighbors,
                              std::vector<std::vector<int>>& strong_dependents) {
    int n = A.n;
    cf.assign(n, CF_UNDECIDED);
    strong_neighbors.resize(n);   // S_i: j strongly influences i
    strong_dependents.resize(n);  // S_i^T: j is strongly influenced by i

    // Step 1: Strength of connection
    // For each row i, find max |A[i,j]| for j != i
    // Bond j strongly connected to i if |A[i,j]| > 0.25 * max_offdiag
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

    // Build transpose: strong_dependents[j] = set of i where j in strong_neighbors[i]
    for (int i = 0; i < n; i++) {
        strong_dependents[i].clear();
    }
    for (int i = 0; i < n; i++) {
        for (int j : strong_neighbors[i]) {
            strong_dependents[j].push_back(i);
        }
    }

    // Step 2: C/F splitting (Ruge-Stuben first pass)
    // lambda_i = |strong_dependents[i]| = number of points that i strongly influences
    std::vector<int> lambda(n);
    for (int i = 0; i < n; i++) {
        lambda[i] = static_cast<int>(strong_dependents[i].size());
    }

    // Use a simple priority scheme: pick highest lambda, mark as C, mark dependents as F
    int remaining = n;
    while (remaining > 0) {
        // Find undecided point with highest lambda
        int best = -1;
        int best_lam = -1;
        for (int i = 0; i < n; i++) {
            if (cf[i] == CF_UNDECIDED && lambda[i] > best_lam) {
                best_lam = lambda[i];
                best = i;
            }
        }
        if (best < 0) break;

        // Mark as C-point
        cf[best] = CF_COARSE;
        remaining--;

        // Mark all undecided points that best strongly influences as F-points
        for (int dep : strong_dependents[best]) {
            if (cf[dep] == CF_UNDECIDED) {
                cf[dep] = CF_FINE;
                remaining--;
                // When dep becomes F, all undecided points that dep strongly influences
                // gain +1 lambda (they need another C-point neighbor)
                for (int dep2 : strong_dependents[dep]) {
                    if (cf[dep2] == CF_UNDECIDED) {
                        lambda[dep2]++;
                    }
                }
            }
        }
    }

    // Any remaining undecided -> C
    for (int i = 0; i < n; i++) {
        if (cf[i] == CF_UNDECIDED) cf[i] = CF_COARSE;
    }
}

// ========================================================================
// AMG: Build prolongation operator P
// ========================================================================

static void amg_build_prolongation(const AmgLamCSR& A,
                                    const std::vector<CFTag>& cf,
                                    const std::vector<std::vector<int>>& strong_neighbors,
                                    ProlongOp& P) {
    int n = A.n;

    // Build C-point to coarse index mapping
    std::vector<int> c_index(n, -1);
    int coarse_n = 0;
    for (int i = 0; i < n; i++) {
        if (cf[i] == CF_COARSE) {
            c_index[i] = coarse_n++;
        }
    }

    P.fine_n = n;
    P.coarse_n = coarse_n;
    P.ptr.resize(n + 1);

    if (coarse_n == 0) {
        P.ptr.assign(n + 1, 0);
        return;
    }

    // First pass: count entries per row
    for (int i = 0; i < n; i++) {
        if (cf[i] == CF_COARSE) {
            P.ptr[i + 1] = 1; // identity: P[i, C_index(i)] = 1
        } else {
            // F-point: interpolate from strong C-neighbors
            int count = 0;
            for (int j : strong_neighbors[i]) {
                if (cf[j] == CF_COARSE) count++;
            }
            // If no strong C-neighbors, fall back to diagonal (self)
            P.ptr[i + 1] = (count > 0) ? count : 0;
        }
    }

    // Prefix sum
    P.ptr[0] = 0;
    for (int i = 0; i < n; i++) {
        P.ptr[i + 1] += P.ptr[i];
    }

    int nnz = P.ptr[n];
    P.val.resize(nnz);
    P.col.resize(nnz);

    // Second pass: fill entries
    for (int i = 0; i < n; i++) {
        int pos = P.ptr[i];
        if (cf[i] == CF_COARSE) {
            P.val[pos] = 1.0f;
            P.col[pos] = c_index[i];
        } else {
            // F-point: P[i, C_index(j)] = -A[i,j] / A[i,i] for strong C-neighbors
            // Then normalize so weights sum to 1.
            float aii = A.diag[i];
            if (aii < 1e-30f) aii = 1.0f; // safety

            // Gather raw weights
            float wsum = 0.0f;
            int count = 0;
            int start = P.ptr[i];
            int end = P.ptr[i + 1];

            for (int j : strong_neighbors[i]) {
                if (cf[j] == CF_COARSE && count < (end - start)) {
                    // Find A[i,j] value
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

            // Normalize so weights sum to 1
            if (std::abs(wsum) > 1e-30f) {
                float inv_wsum = 1.0f / wsum;
                for (int k = start; k < start + count; k++) {
                    P.val[k] *= inv_wsum;
                }
            }
        }
    }
}

// ========================================================================
// AMG: Galerkin coarse operator A_c = P^T * A * P
// ========================================================================

static void amg_galerkin(AmgLamCSR& Ac, const AmgLamCSR& Af, const ProlongOp& P) {
    int fn = Af.n;
    int cn = P.coarse_n;

    if (cn == 0) { Ac.n = 0; return; }

    // Compute A*P row by row, then P^T * (A*P)
    // For moderate sizes, use dense accumulation per coarse row
    Ac.n = cn;
    Ac.diag.assign(cn, 0.0f);

    // Build transpose structure: for each coarse col J, which fine rows have P[i,J] != 0?
    // This is just P^T in CSC form, but we can iterate P rows instead.

    // Strategy: accumulate into dense row buffer per coarse row
    // For each coarse row I, iterate fine rows i where P[i,I] != 0 (i.e., P^T[I,i] != 0)
    // For each such fine row i, iterate A[i,*], then for each A[i,j], iterate P[j,*]

    // Build P^T as list of (fine_row, weight) per coarse column
    std::vector<std::vector<std::pair<int,float>>> pt_cols(cn); // pt_cols[J] = {(i, P[i,J]), ...}
    for (int i = 0; i < fn; i++) {
        for (int k = P.ptr[i]; k < P.ptr[i + 1]; k++) {
            pt_cols[P.col[k]].push_back({i, P.val[k]});
        }
    }

    // For each coarse row I, compute row of P^T * A * P
    struct Entry { int col; float val; };
    std::vector<std::vector<Entry>> crows(cn);
    std::vector<float> racc(cn, 0.0f);     // dense accumulator
    std::vector<bool>  touched(cn, false);  // track nonzeros
    std::vector<int>   touched_list;

    for (int I = 0; I < cn; I++) {
        touched_list.clear();

        // For each fine row i where P^T[I,i] != 0
        for (auto& [i, pt_val] : pt_cols[I]) {
            // For each entry A[i,j]
            for (int ka = Af.ptr[i]; ka < Af.ptr[i + 1]; ka++) {
                int j = Af.col[ka];
                float aij = Af.val[ka];
                // For each coarse col J where P[j,J] != 0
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

        // Collect nonzero entries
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

static void amg_build_hierarchy(std::vector<AMGLevel>& levels, const AmgLamCSR& A0) {
    levels.clear();
    if (A0.n == 0) return;

    // Level 0: finest level (the original system)
    levels.emplace_back();
    levels[0].A = A0;
    levels[0].alloc(A0.n);

    int max_levels = 6;
    int min_coarse = 50;

    while (static_cast<int>(levels.size()) < max_levels) {
        auto& finest = levels.back();
        int fn = finest.A.n;
        if (fn <= min_coarse) break;

        // C/F splitting on current finest level
        std::vector<CFTag> cf;
        std::vector<std::vector<int>> strong_nbrs, strong_deps;
        amg_cf_splitting(finest.A, cf, strong_nbrs, strong_deps);

        // Build prolongation
        ProlongOp P;
        amg_build_prolongation(finest.A, cf, strong_nbrs, P);

        if (P.coarse_n == 0 || P.coarse_n >= fn) {
            // No coarsening achieved or actually grew — stop
            break;
        }

        // Galerkin coarse operator
        AmgLamCSR Ac;
        amg_galerkin(Ac, finest.A, P);

        if (Ac.n == 0) break;

        // Store prolongation on the current finest level
        finest.P = std::move(P);

        // Create new coarse level
        levels.emplace_back();
        auto& coarse = levels.back();
        coarse.A = std::move(Ac);
        coarse.alloc(coarse.A.n);
    }
}

// ========================================================================
// Damped Jacobi smoother
// ========================================================================

static void amg_jacobi(const AmgLamCSR& A, const float* rhs, float* x,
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
            tmp[i] = (d > 1e-30f) ? omm*x[i] + omega*(rhs[i] - off)/d : 0.0f;
        }
        std::memcpy(x, tmp, n * sizeof(float));
    }
}

// ========================================================================
// AMG V-cycle
// ========================================================================

static void amg_vcycle(std::vector<AMGLevel>& levels, int idx,
                        float* x, const float* rhs) {
    auto& lv = levels[idx];
    int n = lv.A.n;

    // Coarsest level: many Jacobi iterations as direct solve approximation
    if (idx == static_cast<int>(levels.size()) - 1) {
        amg_jacobi(lv.A, rhs, x, lv.tmp.data(), 50);
        return;
    }

    // Pre-smooth: 2 damped Jacobi iterations
    amg_jacobi(lv.A, rhs, x, lv.tmp.data(), 2);

    // Compute residual: res = rhs - A*x
    lv.A.spmv(x, lv.res.data());
    for (int i = 0; i < n; i++) lv.res[i] = rhs[i] - lv.res[i];

    // Restrict residual to coarse level: rhs_coarse = P^T * res
    auto& coarse = levels[idx + 1];
    std::memset(coarse.rhs.data(), 0, coarse.A.n * sizeof(float));
    lv.P.restrict(lv.res.data(), coarse.rhs.data());

    // Recurse on coarse level
    std::memset(coarse.x.data(), 0, coarse.A.n * sizeof(float));
    amg_vcycle(levels, idx + 1, coarse.x.data(), coarse.rhs.data());

    // Prolongate correction: x += P * x_coarse
    lv.P.prolongate(coarse.x.data(), x);

    // Post-smooth: 2 damped Jacobi iterations
    amg_jacobi(lv.A, rhs, x, lv.tmp.data(), 2);
}

// ========================================================================
// PCG with AMG V-cycle preconditioner
// ========================================================================

static float amg_dot(const float* a, const float* b, int n) {
    float s = 0.0f;
    for (int i = 0; i < n; i++) s += a[i] * b[i];
    return s;
}

static int amg_pcg(AmgLamCSR& A, std::vector<AMGLevel>& levels,
                    const float* b, float* x, int max_iter,
                    float* r, float* z, float* p, float* Ap) {
    int n = A.n;
    if (n == 0) return 0;

    // r = b (x starts at 0)
    std::memcpy(r, b, n * sizeof(float));

    // z = precond(r): apply AMG V-cycle
    std::memset(z, 0, n * sizeof(float));
    if (!levels.empty()) {
        std::memset(levels[0].x.data(), 0, n * sizeof(float));
        amg_vcycle(levels, 0, z, r);
    } else {
        // Fallback to Jacobi if hierarchy is empty
        for (int i = 0; i < n; i++)
            z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;
    }

    std::memcpy(p, z, n * sizeof(float));
    float rz = amg_dot(r, z, n);
    if (rz < 1e-30f) return 0;

    for (int iter = 0; iter < max_iter; iter++) {
        A.spmv(p, Ap);
        float pAp = amg_dot(p, Ap, n);
        if (std::abs(pAp) < 1e-30f) break;

        float alpha = rz / pAp;
        for (int i = 0; i < n; i++) x[i] += alpha * p[i];
        for (int i = 0; i < n; i++) r[i] -= alpha * Ap[i];

        float rnorm = amg_dot(r, r, n);
        if (rnorm < 1e-20f) return iter + 1;

        // Precondition: z = M^{-1} r via AMG V-cycle
        std::memset(z, 0, n * sizeof(float));
        if (!levels.empty()) {
            std::memset(levels[0].x.data(), 0, n * sizeof(float));
            amg_vcycle(levels, 0, z, r);
        } else {
            for (int i = 0; i < n; i++)
                z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;
        }

        float rz_new = amg_dot(r, z, n);
        float beta = (std::abs(rz) > 1e-30f) ? rz_new / rz : 0.0f;
        for (int i = 0; i < n; i++) p[i] = z[i] + beta * p[i];
        rz = rz_new;
    }
    return max_iter;
}

// ========================================================================
// Cached state -- own struct, NOT shared with pcg_jacobi or pcg_geomg
// ========================================================================

// Topology version offset: avoids cache collision with other solvers
static constexpr uint32_t kAmgTopoOffset = 0x4000'0000u;

static struct {
    uint32_t topo_ver = UINT32_MAX;
    AmgLamCSR sys;
    std::vector<AMGLevel> hier;
    std::vector<int> bond_compact;
    std::vector<uint32_t> active_bonds;
    int n_active = 0;
    // PCG scratch
    std::vector<float> sol, rhs_buf, r, z, p, Ap;
} s_amg;

// ========================================================================
// PCG + AMG solver substep
// ========================================================================

void solver_pcg_amg_substep(SolverState& state, BondSystem& bonds,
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

    // -- 1. PREDICT --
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

    // -- 2. BUILD/REUSE SYSTEM --
    uint32_t our_key = bonds.topology_version + kAmgTopoOffset;
    bool need_rebuild = (our_key != s_amg.topo_ver);

    if (need_rebuild) {
        s_amg.topo_ver = our_key;

        // Build lambda-space system
        amg_build_lambda_system(s_amg.sys, bonds, state, inv_dt2,
                                s_amg.bond_compact, s_amg.n_active);

        // Build active bonds list
        s_amg.active_bonds.clear();
        s_amg.active_bonds.reserve(s_amg.n_active);
        for (uint32_t b = 0; b < bonds.count; b++)
            if (!bonds.broken[b]) s_amg.active_bonds.push_back(b);

        // Build AMG hierarchy (algebraic -- no grid coordinates needed)
        amg_build_hierarchy(s_amg.hier, s_amg.sys);

        // Allocate scratch
        int n = s_amg.n_active;
        s_amg.sol.resize(n); s_amg.rhs_buf.resize(n);
        s_amg.r.resize(n);   s_amg.z.resize(n);
        s_amg.p.resize(n);   s_amg.Ap.resize(n);
    }

    int n = s_amg.n_active;
    if (n == 0) goto velocity_update;

    // -- 3. BUILD RHS: -C (constraint violations at predicted positions) --
    {
        float* rhs = s_amg.rhs_buf.data();
        for (int ci = 0; ci < n; ci++) {
            uint32_t b = s_amg.active_bonds[ci];
            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            float C = dist - bonds.rest_distance[b];
            rhs[ci] = -C; // RHS = -C
        }
    }

    // -- 4. PCG SOLVE: (G + A~)lambda = -C --
    {
        std::memset(s_amg.sol.data(), 0, n * sizeof(float));
        amg_pcg(s_amg.sys, s_amg.hier,
                s_amg.rhs_buf.data(), s_amg.sol.data(), num_iterations,
                s_amg.r.data(), s_amg.z.data(),
                s_amg.p.data(), s_amg.Ap.data());
    }

    // -- 5. APPLY CORRECTIONS: dx_i = w_i * n * lambda --
    {
        const float* lam = s_amg.sol.data();
        for (int ci = 0; ci < n; ci++) {
            uint32_t b = s_amg.active_bonds[ci];
            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];

            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            if (dist < 1e-10f) continue;

            float idist = 1.0f / dist;
            float nx = dx*idist, ny = dy*idist, nz = dz*idist;

            float corr_a = state.inv_mass[ia] * lam[ci];
            float corr_b = state.inv_mass[ib] * lam[ci];

            state.px[ia] += nx * corr_a; state.py[ia] += ny * corr_a; state.pz[ia] += nz * corr_a;
            state.px[ib] -= nx * corr_b; state.py[ib] -= ny * corr_b; state.pz[ib] -= nz * corr_b;
        }
    }

    // -- 6. FORCE RECOVERY: solver-independent constitutive relation --
    recover_bond_forces(state, bonds, inv_dt2);

velocity_update:
    // -- 7. VELOCITY UPDATE --
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
        state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
        state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
    }
}
