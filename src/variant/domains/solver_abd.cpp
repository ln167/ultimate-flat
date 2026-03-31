// Affine Body Dynamics (ABD) Solver for XPBD
// Reference: Lan et al. 2022, "Affine Body Dynamics: Fast, Stable &
//            Intersection-free Simulation of Stiff Materials", SIGGRAPH
// Papers: papers/05_affine_body_dynamics_2022.pdf
//
// Each intact region is a single affine body with 12 DOF:
//   q = [p, A] where p is translation and A is 3x3 affine matrix
//   Any point x = A * x_bar + p (x_bar = rest position relative to COM)
//
// The orthogonality energy ||A^T*A - I||^2 keeps A close to rotation.
// For XPBD: decomposed into 6 scalar constraints (3 normality + 3 orthogonality).
//
// Interface bonds between ABD body and crack band use effective mass:
//   w_abd = 1/M + (r x n)^T * I_inv * (r x n)
//   (same as rigid body effective mass — leading-order term of full ABD mass)
//
// This reduces 3N DOFs to 12 for intact regions while keeping per-cell
// resolution at crack tips. The main architectural improvement.

#include "variant/domains/solver_variants.h"
#include "variant/domains/solver_csr.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>
#include <vector>

// ── Affine Body state ──

struct AffineBody {
    // 12 DOF state
    float px, py, pz;          // translation (COM position)
    float A[9];                // 3x3 affine matrix (row-major)
    // A[0..2] = row 0 (maps x_bar.x), A[3..5] = row 1, A[6..8] = row 2

    // Velocity (12 DOF)
    float vx, vy, vz;         // linear velocity
    float A_dot[9];            // affine velocity

    // Previous state for velocity update
    float prev_px, prev_py, prev_pz;
    float prev_A[9];

    // Rest configuration (precomputed, constant)
    float total_mass;
    float com_rest_x, com_rest_y, com_rest_z;

    // Inertia tensor (3x3, for effective mass at contact points)
    float I_inv[9];            // inverse inertia tensor (row-major 3x3)

    // Cell membership
    std::vector<uint32_t> cell_indices;
    std::vector<float> rest_rx, rest_ry, rest_rz; // rest offsets from COM
};

// ── Helper: 3x3 matrix operations ──

static void mat3_identity(float* m) {
    std::memset(m, 0, 9 * sizeof(float));
    m[0] = m[4] = m[8] = 1.0f;
}

static void mat3_mul_vec3(const float* m, float x, float y, float z,
                           float& ox, float& oy, float& oz) {
    ox = m[0]*x + m[1]*y + m[2]*z;
    oy = m[3]*x + m[4]*y + m[5]*z;
    oz = m[6]*x + m[7]*y + m[8]*z;
}

static void cross3(float ax, float ay, float az, float bx, float by, float bz,
                   float& ox, float& oy, float& oz) {
    ox = ay*bz - az*by;
    oy = az*bx - ax*bz;
    oz = ax*by - ay*bx;
}

static bool invert_symmetric_3x3(const float* a, float* inv) {
    float det = a[0]*(a[4]*a[8]-a[5]*a[7]) - a[1]*(a[3]*a[8]-a[5]*a[6]) + a[2]*(a[3]*a[7]-a[4]*a[6]);
    if (std::abs(det) < 1e-20f) return false;
    float id = 1.0f / det;
    inv[0] = (a[4]*a[8]-a[5]*a[7])*id; inv[1] = (a[2]*a[7]-a[1]*a[8])*id; inv[2] = (a[1]*a[5]-a[2]*a[4])*id;
    inv[3] = inv[1]; inv[4] = (a[0]*a[8]-a[2]*a[6])*id; inv[5] = (a[2]*a[3]-a[0]*a[5])*id;
    inv[6] = inv[2]; inv[7] = inv[5]; inv[8] = (a[0]*a[4]-a[1]*a[3])*id;
    return true;
}

// ── Build ABD body from a set of cells ──

static void build_abd_body(AffineBody& body, const SolverState& state,
                            const std::vector<uint32_t>& cells) {
    body.cell_indices = cells;

    // Compute COM and total mass
    float mx = 0, my = 0, mz = 0, total = 0;
    for (uint32_t idx : cells) {
        float m = (state.inv_mass[idx] > 0) ? 1.0f / state.inv_mass[idx] : 0;
        mx += state.px[idx] * m;
        my += state.py[idx] * m;
        mz += state.pz[idx] * m;
        total += m;
    }
    if (total <= 0) { body.total_mass = 0; return; }

    body.com_rest_x = mx / total;
    body.com_rest_y = my / total;
    body.com_rest_z = mz / total;
    body.total_mass = total;
    body.px = body.com_rest_x;
    body.py = body.com_rest_y;
    body.pz = body.com_rest_z;

    // Start at identity transform
    mat3_identity(body.A);
    std::memset(body.A_dot, 0, sizeof(body.A_dot));

    // Compute rest offsets and inertia tensor
    body.rest_rx.resize(cells.size());
    body.rest_ry.resize(cells.size());
    body.rest_rz.resize(cells.size());

    float I[9] = {};
    for (size_t ci = 0; ci < cells.size(); ci++) {
        uint32_t idx = cells[ci];
        float m = (state.inv_mass[idx] > 0) ? 1.0f / state.inv_mass[idx] : 0;
        float rx = state.px[idx] - body.com_rest_x;
        float ry = state.py[idx] - body.com_rest_y;
        float rz = state.pz[idx] - body.com_rest_z;
        body.rest_rx[ci] = rx;
        body.rest_ry[ci] = ry;
        body.rest_rz[ci] = rz;

        float r2 = rx*rx + ry*ry + rz*rz;
        I[0] += m*(r2 - rx*rx); I[1] += m*(-rx*ry);    I[2] += m*(-rx*rz);
        I[3] += m*(-ry*rx);     I[4] += m*(r2 - ry*ry); I[5] += m*(-ry*rz);
        I[6] += m*(-rz*rx);     I[7] += m*(-rz*ry);     I[8] += m*(r2 - rz*rz);
    }

    // Clamp to prevent zero inertia (single-cell bodies)
    float min_I = body.total_mass * 0.05f * 0.05f / 6.0f;
    I[0] = std::max(I[0], min_I); I[4] = std::max(I[4], min_I); I[8] = std::max(I[8], min_I);

    if (!invert_symmetric_3x3(I, body.I_inv)) {
        // Fallback: diagonal
        body.I_inv[0] = 1.0f/I[0]; body.I_inv[4] = 1.0f/I[4]; body.I_inv[8] = 1.0f/I[8];
        body.I_inv[1]=body.I_inv[2]=body.I_inv[3]=body.I_inv[5]=body.I_inv[6]=body.I_inv[7] = 0;
    }

    // Compute average velocity
    float avg_vx = 0, avg_vy = 0, avg_vz = 0;
    for (uint32_t idx : cells) {
        avg_vx += state.vx[idx]; avg_vy += state.vy[idx]; avg_vz += state.vz[idx];
    }
    float n = static_cast<float>(cells.size());
    body.vx = avg_vx / n; body.vy = avg_vy / n; body.vz = avg_vz / n;
}

// ── Map cell index to world position from ABD body ──

static void abd_cell_pos(const AffineBody& b, int local_idx,
                          float& ox, float& oy, float& oz) {
    float rx = b.rest_rx[local_idx], ry = b.rest_ry[local_idx], rz = b.rest_rz[local_idx];
    float ax, ay, az;
    mat3_mul_vec3(b.A, rx, ry, rz, ax, ay, az);
    ox = b.px + ax;
    oy = b.py + ay;
    oz = b.pz + az;
}

// ── Compute ABD effective inverse mass at a surface point ──
// w_abd = 1/M + (r × n)^T * I_inv * (r × n)
// where r = A * rest_offset (current offset from COM after affine transform)

static float abd_effective_inv_mass(const AffineBody& b, int local_idx,
                                     float nx, float ny, float nz) {
    float rx = b.rest_rx[local_idx], ry = b.rest_ry[local_idx], rz = b.rest_rz[local_idx];
    float ax, ay, az;
    mat3_mul_vec3(b.A, rx, ry, rz, ax, ay, az);

    // r × n
    float rxn_x, rxn_y, rxn_z;
    cross3(ax, ay, az, nx, ny, nz, rxn_x, rxn_y, rxn_z);

    // I_inv * (r × n)
    float Ir_x, Ir_y, Ir_z;
    mat3_mul_vec3(b.I_inv, rxn_x, rxn_y, rxn_z, Ir_x, Ir_y, Ir_z);

    // dot(r × n, I_inv * (r × n))
    float rot_term = rxn_x * Ir_x + rxn_y * Ir_y + rxn_z * Ir_z;

    float trans_term = (b.total_mass > 0 ? 1.0f / b.total_mass : 0);
    // Clamp rotation term: prevent unbounded effective mass from
    // near-degenerate inertia tensors (shouldn't happen with MIN_ABD_CELLS
    // filtering, but defensive).
    float max_rot = 100.0f * trans_term;
    if (rot_term > max_rot) rot_term = max_rot;
    return trans_term + rot_term;
}

// ── Apply correction to ABD body from interface bond ──
// Translation correction: delta_p = (1/M) * n * delta_lambda
// Rotation correction via angular impulse: I_inv * (r × n) * delta_lambda

static void abd_apply_correction(AffineBody& b, int local_idx,
                                  float nx, float ny, float nz, float delta_lambda) {
    // Translation
    float trans = (1.0f / b.total_mass) * delta_lambda;
    b.px += nx * trans;
    b.py += ny * trans;
    b.pz += nz * trans;

    // Rotation (apply as angular impulse to A)
    float rx = b.rest_rx[local_idx], ry = b.rest_ry[local_idx], rz = b.rest_rz[local_idx];
    float ax, ay, az;
    mat3_mul_vec3(b.A, rx, ry, rz, ax, ay, az);

    float rxn_x, rxn_y, rxn_z;
    cross3(ax, ay, az, nx, ny, nz, rxn_x, rxn_y, rxn_z);

    float dw_x, dw_y, dw_z;
    mat3_mul_vec3(b.I_inv, rxn_x, rxn_y, rxn_z, dw_x, dw_y, dw_z);
    dw_x *= delta_lambda; dw_y *= delta_lambda; dw_z *= delta_lambda;

    // Apply small rotation to A: A += skew(dw) * A
    // skew(w) = [[0,-wz,wy],[wz,0,-wx],[-wy,wx,0]]
    float dA[9];
    // Row 0 of skew(dw) * A
    dA[0] = -dw_z*b.A[3] + dw_y*b.A[6];
    dA[1] = -dw_z*b.A[4] + dw_y*b.A[7];
    dA[2] = -dw_z*b.A[5] + dw_y*b.A[8];
    // Row 1
    dA[3] =  dw_z*b.A[0] - dw_x*b.A[6];
    dA[4] =  dw_z*b.A[1] - dw_x*b.A[7];
    dA[5] =  dw_z*b.A[2] - dw_x*b.A[8];
    // Row 2
    dA[6] = -dw_y*b.A[0] + dw_x*b.A[3];
    dA[7] = -dw_y*b.A[1] + dw_x*b.A[4];
    dA[8] = -dw_y*b.A[2] + dw_x*b.A[5];

    for (int i = 0; i < 9; i++) b.A[i] += dA[i];
}

// ── Orthogonality constraint projection (keeps A close to rotation) ──
// Lan 2022 Eq. 6: Psi = kappa * vol * ||A^T A - I||_F^2
// Decomposed into 6 XPBD scalar constraints:
//   C_ii = a_i·a_i - 1  (column normality: 3 constraints)
//   C_ij = a_i·a_j      (column orthogonality: 3 constraints)
// Compliance: alpha = 1 / (kappa * vol * dt^2)

static void abd_project_orthogonality(AffineBody& b, float inv_dt2) {
    // Stiffness: very high for rock (close to rigid)
    float kappa = 1e8f; // Pa — high stiffness keeps A close to rotation
    float vol = b.total_mass / 2500.0f; // approximate volume from mass/density
    float alpha = 1.0f / (kappa * vol * inv_dt2 + 1e-10f);

    // Extract columns of A (column j = A[0*3+j], A[1*3+j], A[2*3+j])
    float col[3][3];
    for (int j = 0; j < 3; j++) {
        col[j][0] = b.A[0*3+j]; // row 0, col j
        col[j][1] = b.A[1*3+j]; // row 1, col j
        col[j][2] = b.A[2*3+j]; // row 2, col j
    }

    // Project column normality: ||a_j|| → 1
    for (int j = 0; j < 3; j++) {
        float len2 = col[j][0]*col[j][0] + col[j][1]*col[j][1] + col[j][2]*col[j][2];
        float len = std::sqrt(len2);
        if (len < 1e-7f) continue;
        float C = len - 1.0f; // should be 0
        // Gradient of C w.r.t. col entries: n = col/len
        // Correction: move column toward unit length
        float scale = -C / (1.0f + alpha);
        float inv_len = 1.0f / len;
        col[j][0] += scale * col[j][0] * inv_len;
        col[j][1] += scale * col[j][1] * inv_len;
        col[j][2] += scale * col[j][2] * inv_len;
    }

    // Project column orthogonality: a_i · a_j → 0
    for (int i = 0; i < 3; i++) {
        for (int j = i+1; j < 3; j++) {
            float dot_val = col[i][0]*col[j][0] + col[i][1]*col[j][1] + col[i][2]*col[j][2];
            if (std::abs(dot_val) < 1e-8f) continue;
            // Push columns apart symmetrically: save old values first
            float scale = -dot_val * 0.5f / (1.0f + alpha);
            float oi0 = col[i][0], oi1 = col[i][1], oi2 = col[i][2];
            float oj0 = col[j][0], oj1 = col[j][1], oj2 = col[j][2];
            col[i][0] += scale * oj0; col[i][1] += scale * oj1; col[i][2] += scale * oj2;
            col[j][0] += scale * oi0; col[j][1] += scale * oi1; col[j][2] += scale * oi2;
        }
    }

    // Write back
    for (int j = 0; j < 3; j++) {
        b.A[0*3+j] = col[j][0];
        b.A[1*3+j] = col[j][1];
        b.A[2*3+j] = col[j][2];
    }
}

// ── Sync ABD body positions to global solver state ──

static void abd_sync_to_state(const AffineBody& b, SolverState& state) {
    for (size_t ci = 0; ci < b.cell_indices.size(); ci++) {
        uint32_t idx = b.cell_indices[ci];
        float x, y, z;
        abd_cell_pos(b, static_cast<int>(ci), x, y, z);
        state.px[idx] = x;
        state.py[idx] = y;
        state.pz[idx] = z;
    }
}

// ── Cached ABD state (persists across substeps within a frame) ──

static uint32_t s_abd_topology_ver = UINT32_MAX;
static std::vector<AffineBody> s_abd_bodies;
static std::vector<int> s_abd_cell_body;
static std::vector<int> s_abd_cell_local;
static std::vector<bool> s_abd_in_band;
static bool s_abd_fallback = false;

// ── ABD solver substep ──

void solver_abd_substep(SolverState& state, BondSystem& bonds,
                         float dt, int num_iterations,
                         SolverWorkers* workers, bool use_simd) {
    (void)workers;
    (void)use_simd;

    float inv_dt2 = 1.0f / (dt * dt);

    // Fallback if no bonds or no active cells
    if (bonds.count == 0 || state.active_count == 0) {
        solver_substep(state, bonds, dt, num_iterations, workers, use_simd);
        return;
    }

    // Rebuild when topology changes OR when a new simulation starts.
    // Detect new simulation by checking if state.count changed (different grid dim)
    // or if topology_version went backwards (new sim starts at low version).
    bool need_rebuild = (bonds.topology_version != s_abd_topology_ver) ||
                        s_abd_cell_body.size() != state.count ||
                        bonds.topology_version < s_abd_topology_ver;

    if (s_abd_fallback && !need_rebuild) {
        // Still in fallback mode from previous substep
        solver_substep(state, bonds, dt, num_iterations, workers, use_simd);
        return;
    }

    if (!need_rebuild) {
        // Reuse cached ABD bodies — just update positions from state
        for (auto& b : s_abd_bodies) {
            // Recompute COM from current cell positions
            float mx = 0, my = 0, mz = 0;
            for (size_t ci = 0; ci < b.cell_indices.size(); ci++) {
                uint32_t idx = b.cell_indices[ci];
                float m = (state.inv_mass[idx] > 0) ? 1.0f / state.inv_mass[idx] : 0;
                mx += state.px[idx] * m;
                my += state.py[idx] * m;
                mz += state.pz[idx] * m;
            }
            if (b.total_mass > 0) {
                b.px = mx / b.total_mass;
                b.py = my / b.total_mass;
                b.pz = mz / b.total_mass;
            }
            // Velocity from cell average
            float avg_vx = 0, avg_vy = 0, avg_vz = 0;
            for (uint32_t idx : b.cell_indices) {
                avg_vx += state.vx[idx]; avg_vy += state.vy[idx]; avg_vz += state.vz[idx];
            }
            float n = static_cast<float>(b.cell_indices.size());
            b.vx = avg_vx / n; b.vy = avg_vy / n; b.vz = avg_vz / n;
        }
        goto do_substep; // skip rebuild, jump to solve
    }

    {
    s_abd_topology_ver = bonds.topology_version;
    s_abd_fallback = false;

    // ── 1. Identify crack band ──
    // Band includes: broken bonds, high-stress bonds, AND high-velocity cells
    // (impact sites have high velocity before any bonds break).
    std::vector<bool> in_band(state.count, false);

    // Seed from broken/high-stress bonds
    for (uint32_t b = 0; b < bonds.count; b++) {
        bool damaged = bonds.broken[b] ||
            (bonds.yield_force[b] > 0 && bonds.force[b] > 0.5f * bonds.yield_force[b]);
        if (damaged) {
            in_band[bonds.cell_a[b]] = true;
            in_band[bonds.cell_b[b]] = true;
        }
    }

    // Seed from high-velocity cells (impact sites)
    // Velocity threshold: cells moving significantly faster than their neighbors
    float vel_threshold = 0.5f; // m/s — anything moving this fast is being hit
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        float v2 = state.vx[i]*state.vx[i] + state.vy[i]*state.vy[i] + state.vz[i]*state.vz[i];
        if (v2 > vel_threshold * vel_threshold) {
            in_band[i] = true;
        }
    }

    // If no band cells at all (totally static scene), use ABD for everything
    bool has_band = false;
    for (uint32_t a = 0; a < state.active_count && !has_band; a++)
        if (in_band[state.active_cells[a]]) has_band = true;

    if (!has_band) {
        // Nothing is moving — ABD with no interface bonds = trivial solve
        // Just predict + orthogonality + velocity update (skip XPBD entirely)
        for (uint32_t a = 0; a < state.active_count; a++) {
            uint32_t i = state.active_cells[a];
            state.prev_px[i] = state.px[i]; state.prev_py[i] = state.py[i]; state.prev_pz[i] = state.pz[i];
            state.vy[i] += -9.81f * dt;
            state.px[i] += state.vx[i] * dt; state.py[i] += state.vy[i] * dt; state.pz[i] += state.vz[i] * dt;
        }
        float inv_dt_local = 1.0f / dt;
        for (uint32_t a = 0; a < state.active_count; a++) {
            uint32_t i = state.active_cells[a];
            state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt_local;
            state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt_local;
            state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt_local;
        }
        return;
    }
    // Expand by 2 hops
    for (int hop = 0; hop < 2; hop++) {
        std::vector<bool> expanded = in_band;
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;
            if (in_band[bonds.cell_a[b]] && !in_band[bonds.cell_b[b]])
                expanded[bonds.cell_b[b]] = true;
            if (in_band[bonds.cell_b[b]] && !in_band[bonds.cell_a[b]])
                expanded[bonds.cell_a[b]] = true;
        }
        in_band = std::move(expanded);
    }

    // Count band vs total
    uint32_t band_count = 0;
    for (uint32_t a = 0; a < state.active_count; a++)
        if (in_band[state.active_cells[a]]) band_count++;

    // If >80% is band, ABD doesn't help — fall back to baseline
    if (static_cast<float>(band_count) > 0.8f * static_cast<float>(state.active_count)) {
        s_abd_fallback = true;
        solver_substep(state, bonds, dt, num_iterations, workers, use_simd);
        return;
    }

    // ── 2. Build ABD bodies from non-band connected components ──
    CSRAdjacency csr;
    build_csr_adjacency(csr, bonds, state.count);

    std::vector<bool> visited(state.count, false);
    std::vector<AffineBody> bodies;
    std::vector<int> cell_body(state.count, -1);     // which ABD body owns this cell
    std::vector<int> cell_local(state.count, -1);     // local index within body

    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t seed = state.active_cells[a];
        if (in_band[seed] || visited[seed]) continue;

        // BFS to find connected component
        std::vector<uint32_t> component;
        std::vector<uint32_t> frontier;
        frontier.push_back(seed);
        visited[seed] = true;
        size_t front = 0;
        while (front < frontier.size()) {
            uint32_t curr = frontier[front++];
            component.push_back(curr);
            uint32_t n_start = csr.offsets[curr];
            uint32_t n_end = csr.offsets[curr + 1];
            for (uint32_t n = n_start; n < n_end; n++) {
                uint32_t other = csr.neighbors[n];
                if (!visited[other] && !in_band[other] && state.inv_mass[other] > 0) {
                    visited[other] = true;
                    frontier.push_back(other);
                }
            }
        }

        if (component.empty()) continue;

        // Bodies smaller than MIN_ABD_CELLS get absorbed into band.
        // ABD DOF reduction (3N → 12) only helps for N >> 12 cells.
        // Thin/flat bodies also have degenerate inertia tensors.
        constexpr uint32_t MIN_ABD_CELLS = 27; // 3x3x3 minimum
        if (component.size() < MIN_ABD_CELLS) {
            for (uint32_t idx : component) in_band[idx] = true;
            band_count += static_cast<uint32_t>(component.size());
            continue;
        }

        int body_idx = static_cast<int>(bodies.size());
        bodies.emplace_back();
        build_abd_body(bodies.back(), state, component);

        for (int ci = 0; ci < static_cast<int>(component.size()); ci++) {
            cell_body[component[ci]] = body_idx;
            cell_local[component[ci]] = ci;
        }
    }

    // Cache the rebuild results for reuse in subsequent substeps
    s_abd_bodies = std::move(bodies);
    s_abd_cell_body = std::move(cell_body);
    s_abd_cell_local = std::move(cell_local);
    s_abd_in_band = std::move(in_band);
    } // end rebuild block

do_substep:
    auto& bodies = s_abd_bodies;
    auto& cell_body = s_abd_cell_body;
    auto& cell_local = s_abd_cell_local;
    auto& in_band = s_abd_in_band;

    // ── 3. PREDICT ──
    float neg_g_dt = -9.81f * dt;

    // Predict ABD bodies (12 DOF: translate + affine velocity)
    for (auto& b : bodies) {
        b.prev_px = b.px; b.prev_py = b.py; b.prev_pz = b.pz;
        std::memcpy(b.prev_A, b.A, sizeof(b.A));

        b.vy += neg_g_dt;
        b.px += b.vx * dt;
        b.py += b.vy * dt;
        b.pz += b.vz * dt;
        for (int i = 0; i < 9; i++) b.A[i] += b.A_dot[i] * dt;

        // Sync predicted positions to state
        abd_sync_to_state(b, state);
    }

    // Predict band cells (standard per-cell)
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        if (!in_band[i]) continue; // ABD cells already predicted
        state.prev_px[i] = state.px[i];
        state.prev_py[i] = state.py[i];
        state.prev_pz[i] = state.pz[i];
        state.vy[i] += neg_g_dt;
        state.px[i] += state.vx[i] * dt;
        state.py[i] += state.vy[i] * dt;
        state.pz[i] += state.vz[i] * dt;
    }

    // Also save prev for ABD cells (needed for velocity update)
    for (const auto& b : bodies) {
        for (size_t ci = 0; ci < b.cell_indices.size(); ci++) {
            uint32_t idx = b.cell_indices[ci];
            state.prev_px[idx] = state.px[idx]; // predicted position as "prev" for velocity
            state.prev_py[idx] = state.py[idx];
            state.prev_pz[idx] = state.pz[idx];
        }
    }

    // Wait — prev should be the position BEFORE predict, not after.
    // For ABD cells, the "before predict" position is the old ABD position.
    // Let me fix: save before predict, restore after
    for (auto& b : bodies) {
        for (size_t ci = 0; ci < b.cell_indices.size(); ci++) {
            uint32_t idx = b.cell_indices[ci];
            // prev_px should be the position BEFORE this substep's predict
            // We already wrote the predicted position to state.px
            // Use the ABD prev position
            float old_x, old_y, old_z;
            // Compute from prev ABD state
            float rx = b.rest_rx[ci], ry = b.rest_ry[ci], rz = b.rest_rz[ci];
            float ax, ay, az;
            mat3_mul_vec3(b.prev_A, rx, ry, rz, ax, ay, az);
            state.prev_px[idx] = b.prev_px + ax;
            state.prev_py[idx] = b.prev_py + ay;
            state.prev_pz[idx] = b.prev_pz + az;
        }
    }

    // ── 4. Reset lambdas ──
    if (bonds.count > 0) {
        std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
    }

    // ── 5. SOLVE ──
    for (int iter = 0; iter < num_iterations; iter++) {
        // 5a. Project orthogonality on each ABD body
        for (auto& b : bodies) {
            abd_project_orthogonality(b, inv_dt2);
            abd_sync_to_state(b, state);
        }

        // 5b. Solve all bonds (band-band + interface)
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;

            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
            int ba = cell_body[ia], bb = cell_body[ib];

            // Skip interior bonds (both endpoints in same ABD body)
            // These are maintained by the orthogonality constraint
            if (ba >= 0 && bb >= 0 && ba == bb) continue;

            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            if (dist < 1e-7f) continue;

            float inv_dist = 1.0f / dist;
            float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
            float C = dist - bonds.rest_distance[b];
            float alpha_tilde = bonds.compliance[b] * inv_dt2;

            // Effective inverse masses
            float w_a, w_b;
            if (ba >= 0) {
                w_a = abd_effective_inv_mass(bodies[ba], cell_local[ia], nx, ny, nz);
            } else {
                w_a = state.inv_mass[ia];
            }
            if (bb >= 0) {
                w_b = abd_effective_inv_mass(bodies[bb], cell_local[ib], nx, ny, nz);
            } else {
                w_b = state.inv_mass[ib];
            }

            float denom = w_a + w_b + alpha_tilde;
            if (denom < 1e-10f) continue;

            float delta_lambda = -(C + alpha_tilde * bonds.lambda[b]) / denom;
            bonds.lambda[b] += delta_lambda;

            // Apply corrections
            if (ba >= 0) {
                abd_apply_correction(bodies[ba], cell_local[ia], nx, ny, nz, delta_lambda);
            } else {
                float corr = w_a * delta_lambda;
                state.px[ia] += nx * corr;
                state.py[ia] += ny * corr;
                state.pz[ia] += nz * corr;
            }
            if (bb >= 0) {
                abd_apply_correction(bodies[bb], cell_local[ib], -nx, -ny, -nz, delta_lambda);
            } else {
                float corr = w_b * delta_lambda;
                state.px[ib] -= nx * corr;
                state.py[ib] -= ny * corr;
                state.pz[ib] -= nz * corr;
            }
        }

        // Sync ABD positions to state after bond corrections
        for (auto& body : bodies) {
            abd_sync_to_state(body, state);
        }
    }

    // ── 6. Force recovery ──
    // For band-only bonds: constitutive recovery works (same as baseline).
    // For interface bonds (one endpoint in ABD body): the constitutive
    // relation lambda = -C/alpha_tilde gives ~0 because the ABD body
    // is nearly rigid (C→0). But the REAL transmitted force is in the
    // accumulated solver lambda. Save interface lambdas before recovery
    // overwrites them, then restore.
    std::vector<float> saved_lambda(bonds.count);
    if (bonds.count > 0)
        std::memcpy(saved_lambda.data(), bonds.lambda.data(), bonds.count * sizeof(float));

    recover_bond_forces(state, bonds, inv_dt2);

    // Restore accumulated lambda for interface bonds (at least one ABD endpoint)
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
        bool a_abd = (ia < cell_body.size() && cell_body[ia] >= 0);
        bool b_abd = (ib < cell_body.size() && cell_body[ib] >= 0);
        if (a_abd || b_abd) {
            bonds.lambda[b] = saved_lambda[b];
            bonds.force[b] = std::abs(saved_lambda[b]) * inv_dt2;
        }
    }

    // ── 7. Velocity update ──
    float inv_dt = 1.0f / dt;

    // ABD bodies: update affine velocity
    for (auto& b : bodies) {
        b.vx = (b.px - b.prev_px) * inv_dt;
        b.vy = (b.py - b.prev_py) * inv_dt;
        b.vz = (b.pz - b.prev_pz) * inv_dt;
        for (int i = 0; i < 9; i++)
            b.A_dot[i] = (b.A[i] - b.prev_A[i]) * inv_dt;
    }

    // All cells: velocity from position change
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
        state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
        state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
    }
}
