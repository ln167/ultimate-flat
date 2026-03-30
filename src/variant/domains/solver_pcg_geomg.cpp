// PCG + Geometric Multigrid for XPBD (Lambda-Space)
// NOTE: This is NOT the MGPBD paper (Li 2025). This is our own formulation:
//   lambda-space system (G + Ã)λ = -C solved with PCG + geometric MG preconditioner.
//
// KNOWN ISSUE: The system matrix caches bond direction normals (n1·n2 dot products)
// computed from positions at build time. The matrix only rebuilds on topology_version
// change. Across multiple substeps, positions move and normals drift, making the
// off-diagonal coupling terms stale. This affects convergence accuracy. A correct
// implementation would rebuild the system matrix every substep, but that adds cost.
// For the benchmark comparison, this means pcg_geomg convergence numbers include
// this approximation error. PCG+Jacobi (no off-diagonal caching) does not have
// this issue and serves as a cleaner reference.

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

struct LamCSR {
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
// AMG level for lambda-space system
// ════════════════════════════════════════════════════════════════════════

struct LamAMGLevel {
    LamCSR A;
    std::vector<int> parent;     // fine bond → coarse aggregate
    int coarse_n = 0;
    std::vector<float> x, rhs, res, tmp;

    void alloc(int m) {
        x.assign(m, 0.0f); rhs.assign(m, 0.0f);
        res.assign(m, 0.0f); tmp.assign(m, 0.0f);
    }
};

// ════════════════════════════════════════════════════════════════════════
// Vector helpers
// ════════════════════════════════════════════════════════════════════════

static float lam_dot(const float* a, const float* b, int n) {
    float s = 0.0f;
    for (int i = 0; i < n; i++) s += a[i] * b[i];
    return s;
}

static void lam_axpy(float alpha, const float* x, float* y, int n) {
    for (int i = 0; i < n; i++) y[i] += alpha * x[i];
}

// ════════════════════════════════════════════════════════════════════════
// Build lambda-space system matrix (G + Ã)
//
// G_{b,b} = w_{cell_a} + w_{cell_b}   (bond self-coupling)
// G_{b1,b2} = sign · w_shared_cell    (bonds sharing a cell)
//   sign = +1 if both are cell_a or both cell_b of shared cell
//   sign = -1 if one is cell_a and other is cell_b
// Ã_{b,b} = alpha_tilde = compliance / dt²
// ════════════════════════════════════════════════════════════════════════

static void build_lambda_system(LamCSR& A,
                                 const BondSystem& bonds,
                                 const SolverState& state,
                                 float inv_dt2,
                                 // Output: compact mapping for active bonds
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

    // Step 2: build cell → bond adjacency (for finding bond-bond coupling)
    // For each cell, store which active bonds touch it and how (as cell_a or cell_b)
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
            // Each other bond touching this cell creates an off-diagonal entry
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

                // Coupling sign: J_{b1,cell} · M⁻¹_cell · J_{b2,cell}
                // J_{b,cell} = +n if cell is cell_a of b, -n if cell_b
                // For scalar (1D projection): sign = +1 if same side, -1 if different
                // But for general 3D: need n_b1 · n_b2 term.
                //
                // For the FULL system (not per-axis):
                //   G_{b1,b2} = sum_shared_cells w_c * (sign_b1_c * n_b1) · (sign_b2_c * n_b2)
                //
                // For per-axis decomposition this would simplify, but since we're in
                // lambda space with full 3D bonds, we compute the dot product.

                uint32_t gb1 = active_bonds[ci], gb2 = active_bonds[cj];

                // Compute n_b1 and n_b2 from current positions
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
// AMG: aggregation + Galerkin coarsening
// ════════════════════════════════════════════════════════════════════════

// Aggregate bonds into groups of ~8 (based on bond midpoint grid coords)
static void build_lam_aggregation(LamAMGLevel& level, const LamCSR& A_fine,
                                    const BondSystem& bonds,
                                    const std::vector<uint32_t>& active_bonds,
                                    int grid_dim) {
    int fn = A_fine.n;
    level.A = A_fine;
    level.parent.assign(fn, -1);
    level.alloc(fn);

    int cdim = (grid_dim + 1) / 2;
    int max_agg = cdim * cdim * cdim;
    if (max_agg <= 0) { level.coarse_n = 0; return; }

    std::vector<int> agg_map(max_agg, -1);
    int coarse_n = 0;

    for (int ci = 0; ci < fn; ci++) {
        uint32_t b = active_bonds[ci];
        // Bond midpoint: average of cell_a and cell_b grid coordinates
        uint32_t ga = bonds.cell_a[b], gb = bonds.cell_b[b];
        int ax = static_cast<int>(ga) % grid_dim;
        int ay = (static_cast<int>(ga) / grid_dim) % grid_dim;
        int az = static_cast<int>(ga) / (grid_dim * grid_dim);

        int key = (ax / 2) + (ay / 2) * cdim + (az / 2) * cdim * cdim;
        if (key < 0 || key >= max_agg) key = 0;

        if (agg_map[key] < 0) agg_map[key] = coarse_n++;
        level.parent[ci] = agg_map[key];
    }
    level.coarse_n = coarse_n;
}

// Galerkin coarse operator: A_c = P^T A P
static void build_lam_galerkin(LamCSR& Ac, const LamCSR& Af,
                                const std::vector<int>& parent, int coarse_n) {
    if (coarse_n <= 0) { Ac.n = 0; return; }

    Ac.n = coarse_n;
    Ac.diag.assign(coarse_n, 0.0f);

    // Build children list
    std::vector<std::vector<int>> children(coarse_n);
    for (int i = 0; i < Af.n; i++) {
        int p = parent[i];
        if (p >= 0 && p < coarse_n) children[p].push_back(i);
    }

    // Accumulate coarse entries using dense row buffers
    struct E { int col; float val; };
    std::vector<std::vector<E>> crows(coarse_n);

    for (int I = 0; I < coarse_n; I++) {
        std::vector<float> racc(coarse_n, 0.0f);
        for (int i : children[I]) {
            for (int k = Af.ptr[i]; k < Af.ptr[i + 1]; k++) {
                int j = Af.col[k];
                int J = parent[j];
                if (J >= 0 && J < coarse_n)
                    racc[J] += Af.val[k];
            }
        }
        for (int J = 0; J < coarse_n; J++) {
            if (std::abs(racc[J]) > 1e-30f) {
                crows[I].push_back({J, racc[J]});
                if (I == J) Ac.diag[I] = racc[J];
            }
        }
    }

    // Build CSR
    Ac.ptr.resize(coarse_n + 1);
    Ac.ptr[0] = 0;
    for (int I = 0; I < coarse_n; I++)
        Ac.ptr[I + 1] = Ac.ptr[I] + static_cast<int>(crows[I].size());
    int nnz = Ac.ptr[coarse_n];
    Ac.val.resize(nnz); Ac.col.resize(nnz);
    for (int I = 0; I < coarse_n; I++) {
        int pos = Ac.ptr[I];
        for (const auto& e : crows[I]) {
            Ac.val[pos] = e.val; Ac.col[pos] = e.col; pos++;
        }
    }
}

// Build full AMG hierarchy
static void build_lam_hierarchy(std::vector<LamAMGLevel>& levels,
                                 const LamCSR& A0,
                                 const BondSystem& bonds,
                                 const std::vector<uint32_t>& active_bonds,
                                 int grid_dim) {
    levels.clear();

    // Level 0
    levels.emplace_back();
    build_lam_aggregation(levels[0], A0, bonds, active_bonds, grid_dim);

    // Coarse levels
    int max_levels = 5;
    while (levels.back().coarse_n > 32 &&
           static_cast<int>(levels.size()) < max_levels) {
        int prev_idx = static_cast<int>(levels.size()) - 1;
        auto& prev = levels[prev_idx];

        LamCSR Ac;
        build_lam_galerkin(Ac, prev.A, prev.parent, prev.coarse_n);
        if (Ac.n == 0) break;

        levels.emplace_back();
        auto& next = levels.back();
        next.A = std::move(Ac);
        next.alloc(next.A.n);

        // Simple sequential aggregation for coarse levels
        int cn = next.A.n;
        next.parent.assign(cn, -1);
        int sc_n = 0;
        for (int i = 0; i < cn; i++) {
            next.parent[i] = i / 8;
            if (i % 8 == 0) sc_n++;
        }
        if (sc_n == 0 && cn > 0) sc_n = 1;
        next.coarse_n = sc_n;
    }
}

// ════════════════════════════════════════════════════════════════════════
// AMG V-cycle
// ════════════════════════════════════════════════════════════════════════

static void lam_jacobi(const LamCSR& A, const float* rhs, float* x,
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

static void lam_restrict(const LamAMGLevel& lv, const float* fine, float* coarse) {
    std::memset(coarse, 0, lv.coarse_n * sizeof(float));
    for (int i = 0; i < lv.A.n; i++) {
        int p = lv.parent[i];
        if (p >= 0) coarse[p] += fine[i];
    }
}

static void lam_prolongate(const LamAMGLevel& lv, const float* coarse, float* fine) {
    for (int i = 0; i < lv.A.n; i++) {
        int p = lv.parent[i];
        if (p >= 0) fine[i] += coarse[p];
    }
}

static void lam_vcycle(std::vector<LamAMGLevel>& levels, int idx,
                        float* x, const float* rhs) {
    auto& lv = levels[idx];
    int n = lv.A.n;

    if (idx == static_cast<int>(levels.size()) - 1) {
        lam_jacobi(lv.A, rhs, x, lv.tmp.data(), 50);
        return;
    }

    lam_jacobi(lv.A, rhs, x, lv.tmp.data(), 2); // pre-smooth

    // Residual: res = rhs - A*x
    lv.A.spmv(x, lv.res.data());
    for (int i = 0; i < n; i++) lv.res[i] = rhs[i] - lv.res[i];

    // Restrict
    auto& coarse = levels[idx + 1];
    lam_restrict(lv, lv.res.data(), coarse.rhs.data());
    std::memset(coarse.x.data(), 0, coarse.A.n * sizeof(float));

    lam_vcycle(levels, idx + 1, coarse.x.data(), coarse.rhs.data());

    // Prolongate
    lam_prolongate(lv, coarse.x.data(), x);

    lam_jacobi(lv.A, rhs, x, lv.tmp.data(), 2); // post-smooth
}

// ════════════════════════════════════════════════════════════════════════
// PCG with AMG V-cycle preconditioner
// ════════════════════════════════════════════════════════════════════════

static int lam_pcg(LamCSR& A, std::vector<LamAMGLevel>& levels,
                    const float* b, float* x, int max_iter,
                    float* r, float* z, float* p, float* Ap) {
    int n = A.n;
    if (n == 0) return 0;

    // r = b (x starts at 0)
    std::memcpy(r, b, n * sizeof(float));

    // z = precond(r)
    std::memset(z, 0, n * sizeof(float));
    if (!levels.empty()) {
        std::memset(levels[0].x.data(), 0, n * sizeof(float));
        lam_vcycle(levels, 0, z, r);
    } else {
        for (int i = 0; i < n; i++)
            z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;
    }

    std::memcpy(p, z, n * sizeof(float));
    float rz = lam_dot(r, z, n);
    if (rz < 1e-30f) return 0;

    for (int iter = 0; iter < max_iter; iter++) {
        A.spmv(p, Ap);
        float pAp = lam_dot(p, Ap, n);
        if (std::abs(pAp) < 1e-30f) break;

        float alpha = rz / pAp;
        lam_axpy(alpha, p, x, n);      // x += alpha*p
        lam_axpy(-alpha, Ap, r, n);    // r -= alpha*Ap

        float rnorm = lam_dot(r, r, n);
        if (rnorm < 1e-20f) return iter + 1;

        std::memset(z, 0, n * sizeof(float));
        if (!levels.empty()) {
            std::memset(levels[0].x.data(), 0, n * sizeof(float));
            lam_vcycle(levels, 0, z, r);
        } else {
            for (int i = 0; i < n; i++)
                z[i] = (A.diag[i] > 1e-30f) ? r[i] / A.diag[i] : 0.0f;
        }

        float rz_new = lam_dot(r, z, n);
        float beta = (std::abs(rz) > 1e-30f) ? rz_new / rz : 0.0f;
        for (int i = 0; i < n; i++) p[i] = z[i] + beta * p[i];
        rz = rz_new;
    }
    return max_iter;
}

// ════════════════════════════════════════════════════════════════════════
// Cached state
// ════════════════════════════════════════════════════════════════════════

static struct {
    uint32_t topo_ver = UINT32_MAX;
    LamCSR sys;
    std::vector<LamAMGLevel> hier;
    std::vector<int> bond_compact;
    std::vector<uint32_t> active_bonds;
    int n_active = 0;
    int grid_dim = 0;
    // PCG scratch
    std::vector<float> sol, rhs_buf, r, z, p, Ap;
} s_lam;

// ════════════════════════════════════════════════════════════════════════
// MGPBD solver substep (lambda-space PCG + AMG)
// ════════════════════════════════════════════════════════════════════════

void solver_pcg_geomg_substep(SolverState& state, BondSystem& bonds,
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
    bool need_rebuild = (bonds.topology_version != s_lam.topo_ver);

    if (need_rebuild) {
        s_lam.topo_ver = bonds.topology_version;

        // Compute grid_dim
        s_lam.grid_dim = 1;
        int total = static_cast<int>(state.count);
        while (s_lam.grid_dim * s_lam.grid_dim * s_lam.grid_dim < total)
            s_lam.grid_dim++;

        // Build lambda-space system
        build_lambda_system(s_lam.sys, bonds, state, inv_dt2,
                            s_lam.bond_compact, s_lam.n_active);

        // Build active bonds list
        s_lam.active_bonds.clear();
        s_lam.active_bonds.reserve(s_lam.n_active);
        for (uint32_t b = 0; b < bonds.count; b++)
            if (!bonds.broken[b]) s_lam.active_bonds.push_back(b);

        // Build AMG hierarchy
        build_lam_hierarchy(s_lam.hier, s_lam.sys, bonds,
                            s_lam.active_bonds, s_lam.grid_dim);

        // Allocate scratch
        int n = s_lam.n_active;
        s_lam.sol.resize(n); s_lam.rhs_buf.resize(n);
        s_lam.r.resize(n); s_lam.z.resize(n);
        s_lam.p.resize(n); s_lam.Ap.resize(n);
    }

    int n = s_lam.n_active;
    if (n == 0) goto velocity_update;

    // ── 3. BUILD RHS: -C (constraint violations at predicted positions) ──
    {
        float* rhs = s_lam.rhs_buf.data();
        for (int ci = 0; ci < n; ci++) {
            uint32_t b = s_lam.active_bonds[ci];
            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            float C = dist - bonds.rest_distance[b];
            rhs[ci] = -C; // RHS = -C
        }
    }

    // ── 4. PCG SOLVE: (G + Ã)λ = -C ──
    {
        std::memset(s_lam.sol.data(), 0, n * sizeof(float));
        lam_pcg(s_lam.sys, s_lam.hier,
                s_lam.rhs_buf.data(), s_lam.sol.data(), num_iterations,
                s_lam.r.data(), s_lam.z.data(),
                s_lam.p.data(), s_lam.Ap.data());
    }

    // ── 5. APPLY CORRECTIONS: Δx_i = w_i · sum(n·λ) ──
    {
        const float* lam = s_lam.sol.data();
        for (int ci = 0; ci < n; ci++) {
            uint32_t b = s_lam.active_bonds[ci];
            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];

            // Recompute unit direction from current positions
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

    // ── 6. FORCE RECOVERY ──
    // lambda from PCG → force, identical to GS XPBD
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) { bonds.force[b] = 0; bonds.lambda[b] = 0; continue; }
        int ci = s_lam.bond_compact[b];
        if (ci >= 0) {
            bonds.lambda[b] = s_lam.sol[ci];
            bonds.force[b] = std::abs(s_lam.sol[ci]) * inv_dt2;
        } else {
            bonds.lambda[b] = 0; bonds.force[b] = 0;
        }
    }

velocity_update:
    // ── 7. VELOCITY UPDATE ──
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
        state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
        state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
    }
}
