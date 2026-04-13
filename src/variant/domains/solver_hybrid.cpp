// Algorithm 10: Hybrid Rigid-Deforming Decomposition with Rotation DOFs
// Reference: docs/solver-algorithms.md, Algorithm 10
// Reference: Catto 2005 "Iterative Dynamics with Temporal Coherence"
//
// Classifies cells into:
//   - Deforming band: cells near crack tips, high-strain bonds (full per-cell DOFs)
//   - Rigid clusters: connected components of low-strain cells (6 DOF each)
//
// Rigid clusters have translation + rotation (quaternion).
// Interface bonds between band and cluster use rigid-body effective mass:
//   w_rigid = 1/M + (r x n)^T * I_inv * (r x n)
//
// Fallback: if band_cells / active_cells > 0.8, just run baseline solver.

#include "variant/domains/solver_variants.h"
#include "variant/domains/solver_csr.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>
#include <vector>

// ── 3x3 matrix for inertia tensor ──

struct Mat3 {
    float m[3][3] = {};

    static Mat3 zero() { return {}; }

    static Mat3 identity() {
        Mat3 r;
        r.m[0][0] = r.m[1][1] = r.m[2][2] = 1.0f;
        return r;
    }

    float& at(int row, int col) { return m[row][col]; }
    float at(int row, int col) const { return m[row][col]; }
};

static Mat3 mat3_add(const Mat3& a, const Mat3& b) {
    Mat3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r.m[i][j] = a.m[i][j] + b.m[i][j];
    return r;
}

static Mat3 mat3_scale(const Mat3& a, float s) {
    Mat3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r.m[i][j] = a.m[i][j] * s;
    return r;
}

// mat * vec
static void mat3_mul_vec(const Mat3& m, float x, float y, float z,
                         float& ox, float& oy, float& oz) {
    ox = m.m[0][0]*x + m.m[0][1]*y + m.m[0][2]*z;
    oy = m.m[1][0]*x + m.m[1][1]*y + m.m[1][2]*z;
    oz = m.m[2][0]*x + m.m[2][1]*y + m.m[2][2]*z;
}

// Invert a symmetric 3x3 matrix (Cramer's rule)
static bool mat3_invert_symmetric(const Mat3& a, Mat3& inv) {
    float det = a.m[0][0] * (a.m[1][1]*a.m[2][2] - a.m[1][2]*a.m[2][1])
              - a.m[0][1] * (a.m[1][0]*a.m[2][2] - a.m[1][2]*a.m[2][0])
              + a.m[0][2] * (a.m[1][0]*a.m[2][1] - a.m[1][1]*a.m[2][0]);
    if (std::abs(det) < 1e-20f) return false;
    float inv_det = 1.0f / det;
    inv.m[0][0] = (a.m[1][1]*a.m[2][2] - a.m[1][2]*a.m[2][1]) * inv_det;
    inv.m[0][1] = (a.m[0][2]*a.m[2][1] - a.m[0][1]*a.m[2][2]) * inv_det;
    inv.m[0][2] = (a.m[0][1]*a.m[1][2] - a.m[0][2]*a.m[1][1]) * inv_det;
    inv.m[1][0] = inv.m[0][1];
    inv.m[1][1] = (a.m[0][0]*a.m[2][2] - a.m[0][2]*a.m[2][0]) * inv_det;
    inv.m[1][2] = (a.m[0][2]*a.m[1][0] - a.m[0][0]*a.m[1][2]) * inv_det;
    inv.m[2][0] = inv.m[0][2];
    inv.m[2][1] = inv.m[1][2];
    inv.m[2][2] = (a.m[0][0]*a.m[1][1] - a.m[0][1]*a.m[1][0]) * inv_det;
    return true;
}

// ── Cross product ──
static void cross(float ax, float ay, float az, float bx, float by, float bz,
                  float& ox, float& oy, float& oz) {
    ox = ay*bz - az*by;
    oy = az*bx - ax*bz;
    oz = ax*by - ay*bx;
}

// ── Quaternion helpers ──

struct HybridQuat { float w, x, y, z; };

static HybridQuat hybrid_quat_identity() { return {1, 0, 0, 0}; }

static HybridQuat hybrid_quat_normalize(HybridQuat q) {
    float len = std::sqrt(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    if (len < 1e-10f) return hybrid_quat_identity();
    float inv = 1.0f / len;
    return {q.w*inv, q.x*inv, q.y*inv, q.z*inv};
}

// Rotate vector by quaternion: q * v * q^-1
static void hybrid_quat_rotate(const HybridQuat& q, float vx, float vy, float vz,
                         float& ox, float& oy, float& oz) {
    // Using the formula: rotated = v + 2*q.w*(q.xyz x v) + 2*(q.xyz x (q.xyz x v))
    float tx, ty, tz;
    cross(q.x, q.y, q.z, vx, vy, vz, tx, ty, tz);
    tx *= 2.0f; ty *= 2.0f; tz *= 2.0f;
    float tx2, ty2, tz2;
    cross(q.x, q.y, q.z, tx, ty, tz, tx2, ty2, tz2);
    ox = vx + q.w * tx + tx2;
    oy = vy + q.w * ty + ty2;
    oz = vz + q.w * tz + tz2;
}

// Integrate angular velocity into quaternion: q += 0.5 * omega * q * dt
static HybridQuat hybrid_quat_integrate(HybridQuat q, float wx, float wy, float wz, float dt) {
    float half_dt = 0.5f * dt;
    HybridQuat dq;
    dq.w = -half_dt * (q.x*wx + q.y*wy + q.z*wz);
    dq.x =  half_dt * (q.w*wx + q.y*wz - q.z*wy);
    dq.y =  half_dt * (q.w*wy + q.z*wx - q.x*wz);
    dq.z =  half_dt * (q.w*wz + q.x*wy - q.y*wx);
    HybridQuat r = {q.w + dq.w, q.x + dq.x, q.y + dq.y, q.z + dq.z};
    return hybrid_quat_normalize(r);
}

// ── Rigid cluster with rotation ──

struct RigidCluster {
    std::vector<uint32_t> cell_indices;

    // Rest configuration
    float com_rest_x = 0.0f, com_rest_y = 0.0f, com_rest_z = 0.0f;
    float total_mass = 0.0f;
    Mat3 inertia_rest;
    Mat3 inertia_inv;

    // Current state (6 DOF)
    float tx = 0.0f, ty = 0.0f, tz = 0.0f;   // translation (COM position)
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;   // linear velocity
    HybridQuat rotation = {1, 0, 0, 0};             // orientation
    float wx = 0.0f, wy = 0.0f, wz = 0.0f;   // angular velocity

    // Rest offsets from COM (precomputed)
    std::vector<float> rest_rx, rest_ry, rest_rz;
};

// ── Build damage band ──

static void build_damage_band(const SolverState& state, const BondSystem& bonds,
                               int hop_distance, std::vector<bool>& in_band) {
    in_band.assign(state.count, false);

    // Seed 1: broken or high-stress bonds (existing criterion)
    for (uint32_t b = 0; b < bonds.count; b++) {
        bool is_damaged = bonds.broken[b] ||
            (bonds.yield_force[b] > 0.0f && bonds.force[b] > 0.5f * bonds.yield_force[b]);
        if (is_damaged) {
            in_band[bonds.cell_a[b]] = true;
            in_band[bonds.cell_b[b]] = true;
        }
    }

    // Seed 2: bonds with strain energy above 10% of fracture threshold.
    // Without this, a pristine block becomes one rigid cluster, C≈0 for all
    // intra-cluster bonds, and fracture can never initiate. Using energy-based
    // seeding instead of velocity threshold avoids over-capturing the entire block.
    constexpr float BAND_SEED_FRAC = 0.1f;
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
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
            if (E_bond > BAND_SEED_FRAC * G_crit) {
                in_band[ia] = true;
                in_band[ib] = true;
            }
        }
    }

    for (int hop = 0; hop < hop_distance; hop++) {
        std::vector<bool> new_band = in_band;
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;
            if (in_band[bonds.cell_a[b]] && !in_band[bonds.cell_b[b]])
                new_band[bonds.cell_b[b]] = true;
            if (in_band[bonds.cell_b[b]] && !in_band[bonds.cell_a[b]])
                new_band[bonds.cell_a[b]] = true;
        }
        in_band = std::move(new_band);
    }
}

// ── Find rigid clusters with inertia tensor computation ──

static std::vector<RigidCluster> find_rigid_clusters(const SolverState& state,
                                                      const BondSystem& bonds,
                                                      const std::vector<bool>& in_band) {
    CSRAdjacency csr;
    build_csr_adjacency(csr, bonds, state.count);

    std::vector<bool> visited(state.count, false);
    std::vector<RigidCluster> clusters;

    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t seed = state.active_cells[a];
        if (in_band[seed] || visited[seed]) continue;

        RigidCluster cluster;
        std::vector<uint32_t> frontier;
        frontier.push_back(seed);
        visited[seed] = true;

        size_t front = 0;
        while (front < frontier.size()) {
            uint32_t curr = frontier[front++];
            cluster.cell_indices.push_back(curr);

            uint32_t n_start = csr.offsets[curr];
            uint32_t n_end = csr.offsets[curr + 1];
            for (uint32_t n = n_start; n < n_end; n++) {
                uint32_t other = csr.neighbors[n];
                if (!visited[other] && !in_band[other] && state.inv_mass[other] > 0.0f) {
                    visited[other] = true;
                    frontier.push_back(other);
                }
            }
        }

        // Compute COM and total mass
        float mx = 0.0f, my = 0.0f, mz = 0.0f, total_m = 0.0f;
        for (uint32_t idx : cluster.cell_indices) {
            float m = (state.inv_mass[idx] > 0.0f) ? (1.0f / state.inv_mass[idx]) : 0.0f;
            mx += state.px[idx] * m;
            my += state.py[idx] * m;
            mz += state.pz[idx] * m;
            total_m += m;
        }
        if (total_m <= 0.0f) continue;

        cluster.com_rest_x = mx / total_m;
        cluster.com_rest_y = my / total_m;
        cluster.com_rest_z = mz / total_m;
        cluster.total_mass = total_m;
        cluster.tx = cluster.com_rest_x;
        cluster.ty = cluster.com_rest_y;
        cluster.tz = cluster.com_rest_z;

        // Compute rest offsets and inertia tensor
        cluster.rest_rx.resize(cluster.cell_indices.size());
        cluster.rest_ry.resize(cluster.cell_indices.size());
        cluster.rest_rz.resize(cluster.cell_indices.size());
        cluster.inertia_rest = Mat3::zero();

        for (size_t ci = 0; ci < cluster.cell_indices.size(); ci++) {
            uint32_t idx = cluster.cell_indices[ci];
            float m = (state.inv_mass[idx] > 0.0f) ? (1.0f / state.inv_mass[idx]) : 0.0f;

            float rx = state.px[idx] - cluster.com_rest_x;
            float ry = state.py[idx] - cluster.com_rest_y;
            float rz = state.pz[idx] - cluster.com_rest_z;
            cluster.rest_rx[ci] = rx;
            cluster.rest_ry[ci] = ry;
            cluster.rest_rz[ci] = rz;

            // Inertia tensor: I += m * (r^T*r * I_3 - r * r^T)
            float r2 = rx*rx + ry*ry + rz*rz;
            cluster.inertia_rest.m[0][0] += m * (r2 - rx*rx);
            cluster.inertia_rest.m[0][1] += m * (    - rx*ry);
            cluster.inertia_rest.m[0][2] += m * (    - rx*rz);
            cluster.inertia_rest.m[1][0] += m * (    - ry*rx);
            cluster.inertia_rest.m[1][1] += m * (r2 - ry*ry);
            cluster.inertia_rest.m[1][2] += m * (    - ry*rz);
            cluster.inertia_rest.m[2][0] += m * (    - rz*rx);
            cluster.inertia_rest.m[2][1] += m * (    - rz*ry);
            cluster.inertia_rest.m[2][2] += m * (r2 - rz*rz);
        }

        // Invert inertia tensor
        if (!mat3_invert_symmetric(cluster.inertia_rest, cluster.inertia_inv)) {
            cluster.inertia_inv = Mat3::identity(); // fallback for degenerate clusters
        }

        // Compute mass-weighted average velocity (linear)
        float sum_mvx = 0.0f, sum_mvy = 0.0f, sum_mvz = 0.0f;
        for (uint32_t idx : cluster.cell_indices) {
            float m = (state.inv_mass[idx] > 0.0f) ? (1.0f / state.inv_mass[idx]) : 0.0f;
            sum_mvx += m * state.vx[idx];
            sum_mvy += m * state.vy[idx];
            sum_mvz += m * state.vz[idx];
        }
        cluster.vx = sum_mvx / total_m;
        cluster.vy = sum_mvy / total_m;
        cluster.vz = sum_mvz / total_m;

        // Compute angular velocity from cell velocity field.
        // L = Σ m_i * (r_i × (v_i - v_com))
        // ω = I^(-1) * L
        float Lx = 0.0f, Ly = 0.0f, Lz = 0.0f;
        for (size_t ci = 0; ci < cluster.cell_indices.size(); ci++) {
            uint32_t idx = cluster.cell_indices[ci];
            float m = (state.inv_mass[idx] > 0.0f) ? (1.0f / state.inv_mass[idx]) : 0.0f;
            float rx = cluster.rest_rx[ci];
            float ry = cluster.rest_ry[ci];
            float rz = cluster.rest_rz[ci];
            float rel_vx = state.vx[idx] - cluster.vx;
            float rel_vy = state.vy[idx] - cluster.vy;
            float rel_vz = state.vz[idx] - cluster.vz;
            // L += m * (r × v_rel)
            float cx, cy, cz;
            cross(rx, ry, rz, rel_vx, rel_vy, rel_vz, cx, cy, cz);
            Lx += m * cx;
            Ly += m * cy;
            Lz += m * cz;
        }
        mat3_mul_vec(cluster.inertia_inv, Lx, Ly, Lz,
                     cluster.wx, cluster.wy, cluster.wz);

        cluster.rotation = hybrid_quat_identity();

        clusters.push_back(std::move(cluster));
    }

    return clusters;
}

// ── Map cell -> cluster index ──

static void build_cluster_map(const std::vector<RigidCluster>& clusters,
                               uint32_t cell_count,
                               std::vector<int>& cluster_of,
                               std::vector<int>& cell_local_idx) {
    cluster_of.assign(cell_count, -1);
    cell_local_idx.assign(cell_count, -1);
    for (int c = 0; c < static_cast<int>(clusters.size()); c++) {
        for (int ci = 0; ci < static_cast<int>(clusters[c].cell_indices.size()); ci++) {
            uint32_t idx = clusters[c].cell_indices[ci];
            cluster_of[idx] = c;
            cell_local_idx[idx] = ci;
        }
    }
}

// ── Update cell positions from cluster state ──

static void sync_cluster_to_cells(const std::vector<RigidCluster>& clusters,
                                   SolverState& state) {
    for (int c = 0; c < static_cast<int>(clusters.size()); c++) {
        const auto& cl = clusters[c];
        for (int ci = 0; ci < static_cast<int>(cl.cell_indices.size()); ci++) {
            uint32_t idx = cl.cell_indices[ci];
            // Position = COM + rotation * rest_offset
            float rotated_x, rotated_y, rotated_z;
            hybrid_quat_rotate(cl.rotation, cl.rest_rx[ci], cl.rest_ry[ci], cl.rest_rz[ci],
                        rotated_x, rotated_y, rotated_z);
            state.px[idx] = cl.tx + rotated_x;
            state.py[idx] = cl.ty + rotated_y;
            state.pz[idx] = cl.tz + rotated_z;
        }
    }
}

// ── Hybrid solver substep ──

void solver_hybrid_substep(SolverState& state, BondSystem& bonds,
                           float dt, int num_iterations,
                           SolverWorkers* workers, bool use_simd) {
    (void)workers;
    (void)use_simd;

    float inv_dt2 = 1.0f / (dt * dt);

    // Fallback: if no bonds or no active cells, just run baseline
    if (bonds.count == 0 || state.active_count == 0) {
        solver_substep(state, bonds, dt, num_iterations, workers, use_simd);
        return;
    }

    // Build damage band (2 hops from crack tips)
    std::vector<bool> in_band;
    build_damage_band(state, bonds, 2, in_band);

    // Count band cells
    uint32_t band_count = 0;
    for (uint32_t a = 0; a < state.active_count; a++) {
        if (in_band[state.active_cells[a]]) band_count++;
    }

    // Fallback: if >80% of cells are in band, rigid decomposition not useful
    if (static_cast<float>(band_count) / static_cast<float>(state.active_count) > 0.8f) {
        solver_substep(state, bonds, dt, num_iterations, workers, use_simd);
        return;
    }

    // Find rigid clusters (with inertia tensors and rotation DOFs)
    auto clusters = find_rigid_clusters(state, bonds, in_band);
    std::vector<int> cluster_of, cell_local_idx;
    build_cluster_map(clusters, state.count, cluster_of, cell_local_idx);

    // 1. PREDICT: band cells get full per-cell prediction
    float neg_g_dt = -9.81f * dt;
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        state.prev_px[i] = state.px[i];
        state.prev_py[i] = state.py[i];
        state.prev_pz[i] = state.pz[i];

        if (in_band[i]) {
            state.vy[i] += neg_g_dt;
            state.px[i] += state.vx[i] * dt;
            state.py[i] += state.vy[i] * dt;
            state.pz[i] += state.vz[i] * dt;
        }
    }

    // Predict rigid clusters (6 DOF: translation + rotation)
    for (auto& c : clusters) {
        c.vy += -9.81f * dt; // gravity
        c.tx += c.vx * dt;
        c.ty += c.vy * dt;
        c.tz += c.vz * dt;
        // Integrate angular velocity into rotation quaternion
        c.rotation = hybrid_quat_integrate(c.rotation, c.wx, c.wy, c.wz, dt);
    }

    // Sync cluster positions to cells
    sync_cluster_to_cells(clusters, state);

    // 2. Reset lambdas
    if (bonds.count > 0) {
        std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
    }

    // 3. SOLVE: iterate bonds with rigid-body effective mass
    for (int iter = 0; iter < num_iterations; iter++) {
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;

            uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
            float dx = state.px[ia] - state.px[ib];
            float dy = state.py[ia] - state.py[ib];
            float dz = state.pz[ia] - state.pz[ib];
            float dist_sq = dx*dx + dy*dy + dz*dz;
            float dist = std::sqrt(dist_sq);
            if (dist < 1e-7f) continue;

            float inv_dist = 1.0f / dist;
            float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
            float C = dist - bonds.rest_distance[b];
            float alpha_tilde = bonds.compliance[b] * inv_dt2;

            // Determine effective inverse mass for each endpoint
            int ca = cluster_of[ia], cb = cluster_of[ib];
            float w_a, w_b;

            if (ca < 0) {
                w_a = state.inv_mass[ia]; // band cell: standard XPBD
            } else {
                // Rigid cluster: w_rigid = 1/M + (r x n)^T * I_inv * (r x n)
                const auto& cl = clusters[ca];
                int li = cell_local_idx[ia];
                float rx, ry, rz;
                hybrid_quat_rotate(cl.rotation, cl.rest_rx[li], cl.rest_ry[li], cl.rest_rz[li],
                            rx, ry, rz);
                float rxn_x, rxn_y, rxn_z;
                cross(rx, ry, rz, nx, ny, nz, rxn_x, rxn_y, rxn_z);
                float Irxn_x, Irxn_y, Irxn_z;
                mat3_mul_vec(cl.inertia_inv, rxn_x, rxn_y, rxn_z, Irxn_x, Irxn_y, Irxn_z);
                float rot_term = rxn_x * Irxn_x + rxn_y * Irxn_y + rxn_z * Irxn_z;
                w_a = (cl.total_mass > 0.0f ? 1.0f / cl.total_mass : 0.0f) + rot_term;
            }

            if (cb < 0) {
                w_b = state.inv_mass[ib];
            } else {
                const auto& cl = clusters[cb];
                int li = cell_local_idx[ib];
                float rx, ry, rz;
                hybrid_quat_rotate(cl.rotation, cl.rest_rx[li], cl.rest_ry[li], cl.rest_rz[li],
                            rx, ry, rz);
                float rxn_x, rxn_y, rxn_z;
                cross(rx, ry, rz, nx, ny, nz, rxn_x, rxn_y, rxn_z);
                float Irxn_x, Irxn_y, Irxn_z;
                mat3_mul_vec(cl.inertia_inv, rxn_x, rxn_y, rxn_z, Irxn_x, Irxn_y, Irxn_z);
                float rot_term = rxn_x * Irxn_x + rxn_y * Irxn_y + rxn_z * Irxn_z;
                w_b = (cl.total_mass > 0.0f ? 1.0f / cl.total_mass : 0.0f) + rot_term;
            }

            float denom = w_a + w_b + alpha_tilde;
            if (denom < 1e-10f) continue;

            float delta_lambda = -(C + alpha_tilde * bonds.lambda[b]) / denom;
            bonds.lambda[b] += delta_lambda;

            // Apply corrections
            if (ca < 0) {
                float corr = w_a * delta_lambda;
                state.px[ia] += nx * corr;
                state.py[ia] += ny * corr;
                state.pz[ia] += nz * corr;
            } else {
                auto& cl = clusters[ca];
                // Translation correction: delta_t = (1/M) * n * delta_lambda
                float trans_corr = (1.0f / cl.total_mass) * delta_lambda;
                cl.tx += nx * trans_corr;
                cl.ty += ny * trans_corr;
                cl.tz += nz * trans_corr;

                // Rotation correction: delta_omega = I_inv * (r x n) * delta_lambda
                int li = cell_local_idx[ia];
                float rx, ry, rz;
                hybrid_quat_rotate(cl.rotation, cl.rest_rx[li], cl.rest_ry[li], cl.rest_rz[li],
                            rx, ry, rz);
                float rxn_x, rxn_y, rxn_z;
                cross(rx, ry, rz, nx, ny, nz, rxn_x, rxn_y, rxn_z);
                float dw_x, dw_y, dw_z;
                mat3_mul_vec(cl.inertia_inv, rxn_x, rxn_y, rxn_z, dw_x, dw_y, dw_z);
                // Apply as small rotation
                cl.rotation = hybrid_quat_integrate(cl.rotation, dw_x * delta_lambda,
                                             dw_y * delta_lambda, dw_z * delta_lambda, 1.0f);
            }

            if (cb < 0) {
                float corr = w_b * delta_lambda;
                state.px[ib] -= nx * corr;
                state.py[ib] -= ny * corr;
                state.pz[ib] -= nz * corr;
            } else {
                auto& cl = clusters[cb];
                float trans_corr = (1.0f / cl.total_mass) * delta_lambda;
                cl.tx -= nx * trans_corr;
                cl.ty -= ny * trans_corr;
                cl.tz -= nz * trans_corr;

                int li = cell_local_idx[ib];
                float rx, ry, rz;
                hybrid_quat_rotate(cl.rotation, cl.rest_rx[li], cl.rest_ry[li], cl.rest_rz[li],
                            rx, ry, rz);
                float rxn_x, rxn_y, rxn_z;
                cross(rx, ry, rz, nx, ny, nz, rxn_x, rxn_y, rxn_z);
                float dw_x, dw_y, dw_z;
                mat3_mul_vec(cl.inertia_inv, rxn_x, rxn_y, rxn_z, dw_x, dw_y, dw_z);
                cl.rotation = hybrid_quat_integrate(cl.rotation, -dw_x * delta_lambda,
                                             -dw_y * delta_lambda, -dw_z * delta_lambda, 1.0f);
            }
        }

        // Sync cluster positions to cells after each iteration
        sync_cluster_to_cells(clusters, state);
    }

    // 4. Force recovery: solver-independent constitutive relation
    recover_bond_forces(state, bonds, inv_dt2);

    // 5. Velocity update
    float inv_dt = 1.0f / dt;
    for (uint32_t a = 0; a < state.active_count; a++) {
        uint32_t i = state.active_cells[a];
        state.vx[i] = (state.px[i] - state.prev_px[i]) * inv_dt;
        state.vy[i] = (state.py[i] - state.prev_py[i]) * inv_dt;
        state.vz[i] = (state.pz[i] - state.prev_pz[i]) * inv_dt;
    }
}
