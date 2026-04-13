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

// ── Reconstruct affine velocity A_dot from cell velocity field ──
// Least-squares fit: A_dot = N * M^(-1) where
//   N[row][col] = Σ m_i * dv_row[i] * r_col[i]  (velocity-offset correlation)
//   M[j][k]     = Σ m_i * r_j[i] * r_k[i]       (offset-offset correlation)
// This extracts rotation + shear velocity from the per-cell velocity field.
static void reconstruct_A_dot(AffineBody& body, const SolverState& state) {
    float N[9] = {}, M[9] = {};
    for (size_t ci = 0; ci < body.cell_indices.size(); ci++) {
        uint32_t idx = body.cell_indices[ci];
        float m = (state.inv_mass[idx] > 0) ? 1.0f / state.inv_mass[idx] : 0;
        float rx = body.rest_rx[ci], ry = body.rest_ry[ci], rz = body.rest_rz[ci];
        float dvx = state.vx[idx] - body.vx;
        float dvy = state.vy[idx] - body.vy;
        float dvz = state.vz[idx] - body.vz;
        N[0]+=m*dvx*rx; N[1]+=m*dvx*ry; N[2]+=m*dvx*rz;
        N[3]+=m*dvy*rx; N[4]+=m*dvy*ry; N[5]+=m*dvy*rz;
        N[6]+=m*dvz*rx; N[7]+=m*dvz*ry; N[8]+=m*dvz*rz;
        M[0]+=m*rx*rx; M[1]+=m*rx*ry; M[2]+=m*rx*rz;
        M[3]+=m*ry*rx; M[4]+=m*ry*ry; M[5]+=m*ry*rz;
        M[6]+=m*rz*rx; M[7]+=m*rz*ry; M[8]+=m*rz*rz;
    }
    float min_M = body.total_mass * 0.05f * 0.05f / 6.0f;
    M[0] = std::max(M[0], min_M); M[4] = std::max(M[4], min_M); M[8] = std::max(M[8], min_M);
    float M_inv[9];
    if (!invert_symmetric_3x3(M, M_inv)) {
        std::memset(body.A_dot, 0, sizeof(body.A_dot));
        return;
    }
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            body.A_dot[r*3+c] = N[r*3]*M_inv[c] + N[r*3+1]*M_inv[3+c] + N[r*3+2]*M_inv[6+c];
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

    // Start at identity transform (A_dot reconstructed after rest offsets + velocity)
    mat3_identity(body.A);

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

    // Compute mass-weighted average velocity (linear COM velocity)
    float sum_mvx = 0, sum_mvy = 0, sum_mvz = 0;
    for (uint32_t idx : cells) {
        float m = (state.inv_mass[idx] > 0) ? 1.0f / state.inv_mass[idx] : 0;
        sum_mvx += m * state.vx[idx];
        sum_mvy += m * state.vy[idx];
        sum_mvz += m * state.vz[idx];
    }
    body.vx = sum_mvx / total; body.vy = sum_mvy / total; body.vz = sum_mvz / total;

    // Reconstruct affine velocity from cell velocity field
    reconstruct_A_dot(body, state);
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
    // Translation: clamped to prevent teleportation from extreme impulses
    float trans = (1.0f / b.total_mass) * delta_lambda;
    constexpr float MAX_TRANS_PER_CORRECTION = 0.05f; // 1 cell size
    if (trans > MAX_TRANS_PER_CORRECTION) trans = MAX_TRANS_PER_CORRECTION;
    if (trans < -MAX_TRANS_PER_CORRECTION) trans = -MAX_TRANS_PER_CORRECTION;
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

    // Clamp angular correction to prevent matrix corruption from extreme impulses.
    // Large impacts can produce delta_lambda that would rotate the body by several
    // full revolutions per iteration, destroying the affine matrix.
    constexpr float MAX_DW = 0.1f; // ~5.7 degrees per correction
    float dw_mag = std::sqrt(dw_x*dw_x + dw_y*dw_y + dw_z*dw_z);
    if (dw_mag > MAX_DW) {
        float scale = MAX_DW / dw_mag;
        dw_x *= scale; dw_y *= scale; dw_z *= scale;
    }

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

// ── Interface coupling: pending dissolutions ──
// Cells marked for dissolution move from ABD body to band on next rebuild.
// This enables crack propagation into ABD regions: the band grows one layer
// per substep as interface forces exceed the dissolution threshold.
static std::vector<uint32_t> s_abd_pending_dissolve;
static bool s_abd_needs_dissolve = false;

// ── ABD test mode ──
// When testing ABD, the fallback and velocity seeding mask the real behavior.
// These flags let tests force ABD to actually run as ABD.
static bool s_abd_test_no_fallback = false;
static bool s_abd_test_no_vel_seeding = false;

// ── ABD state management (for testing) ──

void abd_set_test_mode(bool disable_fallback, bool disable_velocity_seeding) {
    s_abd_test_no_fallback = disable_fallback;
    s_abd_test_no_vel_seeding = disable_velocity_seeding;
}

void abd_reset_state() {
    s_abd_topology_ver = UINT32_MAX;
    s_abd_bodies.clear();
    s_abd_cell_body.clear();
    s_abd_cell_local.clear();
    s_abd_in_band.clear();
    s_abd_fallback = false;
    s_abd_pending_dissolve.clear();
    s_abd_needs_dissolve = false;
}

ABDDiagnostics get_abd_diagnostics() {
    ABDDiagnostics d;
    d.body_count = static_cast<uint32_t>(s_abd_bodies.size());
    d.fallback_active = s_abd_fallback;
    d.pending_dissolve_count = static_cast<uint32_t>(s_abd_pending_dissolve.size());
    d.band_cell_count = 0;
    d.total_abd_cells = 0;
    for (const auto& b : s_abd_bodies) {
        d.total_abd_cells += static_cast<uint32_t>(b.cell_indices.size());
    }
    for (size_t i = 0; i < s_abd_in_band.size(); i++) {
        if (s_abd_in_band[i]) d.band_cell_count++;
    }
    return d;
}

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

    // Rebuild when topology changes, new simulation starts, OR cells dissolved.
    // Detect new simulation by checking if state.count changed (different grid dim)
    // or if topology_version went backwards (new sim starts at low version).
    bool need_rebuild = (bonds.topology_version != s_abd_topology_ver) ||
                        s_abd_cell_body.size() != state.count ||
                        bonds.topology_version < s_abd_topology_ver ||
                        s_abd_needs_dissolve;

    if (s_abd_fallback && !s_abd_test_no_fallback && !need_rebuild) {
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
            // Mass-weighted velocity + affine velocity reconstruction
            float sum_mvx = 0, sum_mvy = 0, sum_mvz = 0;
            for (size_t ci = 0; ci < b.cell_indices.size(); ci++) {
                uint32_t idx = b.cell_indices[ci];
                float m_cell = (state.inv_mass[idx] > 0) ? 1.0f / state.inv_mass[idx] : 0;
                sum_mvx += m_cell * state.vx[idx];
                sum_mvy += m_cell * state.vy[idx];
                sum_mvz += m_cell * state.vz[idx];
            }
            if (b.total_mass > 0) {
                b.vx = sum_mvx / b.total_mass;
                b.vy = sum_mvy / b.total_mass;
                b.vz = sum_mvz / b.total_mass;
            }
            reconstruct_A_dot(b, state);
        }
        goto do_substep; // skip rebuild, jump to solve
    }

    {
    s_abd_topology_ver = bonds.topology_version;
    s_abd_fallback = false;

    // ── 1. Identify crack band ──
    bool dissolution_rebuild = s_abd_needs_dissolve;
    std::vector<bool> in_band(state.count, false);

    if (dissolution_rebuild) {
        // For dissolution rebuilds: start from previous band + dissolved cells.
        // Don't re-seed from stress/velocity — the previous band was correct,
        // and post-solve stress values would seed the entire active region.
        if (s_abd_in_band.size() == in_band.size()) {
            in_band = s_abd_in_band;
        }
        for (uint32_t idx : s_abd_pending_dissolve) {
            if (idx < in_band.size()) in_band[idx] = true;
        }
        s_abd_pending_dissolve.clear();
        s_abd_needs_dissolve = false;
    } else {
        // Fresh classification: seed from broken bonds, high-stress bonds,
        // and high-strain-energy bonds (catches loading before first solve).
        constexpr float BAND_SEED_FRAC = 0.1f; // seed at 10% of fracture energy
        for (uint32_t b = 0; b < bonds.count; b++) {
            bool seed = bonds.broken[b] ||
                (bonds.yield_force[b] > 0 && bonds.force[b] > 0.5f * bonds.yield_force[b]);

            // Also check position-based strain energy — catches first-substep loading
            // from applied forces (velocity has already been integrated into positions
            // by the simulation's apply_force mechanism, even before the solver predict).
            if (!seed && !s_abd_test_no_vel_seeding) {
                uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
                float dx = state.px[ia] - state.px[ib];
                float dy = state.py[ia] - state.py[ib];
                float dz = state.pz[ia] - state.pz[ib];
                float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
                float C_val = dist - bonds.rest_distance[b];
                float k_bond = (bonds.compliance[b] > 1e-30f) ? 1.0f / bonds.compliance[b] : 0.0f;
                float E_bond = 0.5f * k_bond * C_val * C_val;
                float yf = bonds.yield_force[b];
                if (yf > 0.0f && k_bond > 0.0f) {
                    float G_crit = (yf * yf) / (2.0f * k_bond);
                    if (E_bond > BAND_SEED_FRAC * G_crit) seed = true;
                }
            }

            if (seed) {
                in_band[bonds.cell_a[b]] = true;
                in_band[bonds.cell_b[b]] = true;
            }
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
    // Expand by 2 hops (only on initial classification, not dissolution rebuilds)
    // Dissolution rebuilds already have the correct band boundary from the
    // previous classification + dissolved cells. Expanding would grow the band
    // excessively, triggering the >80% fallback.
    int hop_count = dissolution_rebuild ? 0 : 2;
    for (int hop = 0; hop < hop_count; hop++) {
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
    // (unless test mode disables fallback to force ABD path)
    if (!s_abd_test_no_fallback &&
        static_cast<float>(band_count) > 0.8f * static_cast<float>(state.active_count)) {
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
    // recover_bond_forces reads accumulated bonds.lambda and derives bonds.force.
    // bonds.lambda is preserved (not overwritten), so interface bond forces
    // from ABD constraint projection are correctly reflected. No save/restore needed.
    recover_bond_forces(state, bonds, inv_dt2);

    // ── 6b. Interface coupling: energy-based dissolution ──
    // Scan ALL bonds touching ABD body cells. If bond strain energy reaches
    // a fraction of the fracture threshold, dissolve that cell into the band.
    //
    // Previous approach used bonds.force (from accumulated lambda), but large
    // ABD bodies have high inertia → low lambda at interface → dissolution
    // never triggered. Using position-based energy (same as BRITTLE fracture)
    // makes dissolution independent of body mass.
    //
    // E_bond = 0.5 * k * C^2, dissolve when E_bond > DISSOLUTION_FRAC * G_crit
    // where G_crit = yield_force^2 / (2 * k) (derived from F_yield = sqrt(2*G0*E*cs^3))
    {
        constexpr float DISSOLUTION_FRAC = 0.3f; // dissolve at 30% of fracture energy
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;

            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
            bool a_abd = (ia < cell_body.size() && cell_body[ia] >= 0);
            bool b_abd = (ib < cell_body.size() && cell_body[ib] >= 0);
            bool a_band = (ia < in_band.size() && in_band[ia]);
            bool b_band = (ib < in_band.size() && in_band[ib]);

            // Only check bonds at ABD-band interface or within ABD bodies
            if (!a_abd && !b_abd) continue;

            // Compute bond strain energy from current positions
            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist = std::sqrt(dx*dx + dy*dy + dz*dz);
            float C = dist - bonds.rest_distance[b];
            float k_bond = (bonds.compliance[b] > 1e-30f) ? 1.0f / bonds.compliance[b] : 0.0f;
            float E_bond = 0.5f * k_bond * C * C;

            // Fracture energy threshold: G_crit = yield_force^2 / (2 * k)
            // This gives us the same energy threshold as BRITTLE fracture
            // without needing access to material G0 or cell_size directly.
            float yf = bonds.yield_force[b];
            if (yf <= 0.0f) continue;
            float G_crit = (yf * yf) / (2.0f * k_bond);
            if (G_crit <= 0.0f) continue;

            if (E_bond < DISSOLUTION_FRAC * G_crit) continue;

            // Dissolve the ABD cell(s) into the band
            if (a_abd && (b_band || b_abd)) {
                s_abd_pending_dissolve.push_back(ia);
            }
            if (b_abd && (a_band || a_abd)) {
                s_abd_pending_dissolve.push_back(ib);
            }
        }
        if (!s_abd_pending_dissolve.empty()) {
            s_abd_needs_dissolve = true;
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
