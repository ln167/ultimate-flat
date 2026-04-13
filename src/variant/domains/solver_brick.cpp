// Algorithms 2+3+4: Packed Brick Domain + Lattice-Native Bonds + Hot/Cold Split
// Reference: docs/solver-algorithms.md, Algorithms 2, 3, 4
//
// Key ideas:
// - 8x8x8 dense bricks with contiguous position arrays (2KB per axis)
// - Interior bonds use implicit indices (ia, ia+stride) -- no index arrays
// - Hot bond data (lambda, compliance, broken) separated from cold (yield, force)
// - Only bricks overlapping the active zone are allocated
//
// This is the primary DOD architectural move identified by the engineering review.

#include "variant/domains/solver_variants.h"
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/solver_parallel.h"
#include <cmath>
#include <cstring>
#include <vector>

// ── Brick data structures (Algorithm 2) ──

static constexpr int BRICK_DIM = 8;
static constexpr int BRICK_CELLS = BRICK_DIM * BRICK_DIM * BRICK_DIM; // 512

struct SolverBrick {
    float px[BRICK_CELLS], py[BRICK_CELLS], pz[BRICK_CELLS];
    float prev_px[BRICK_CELLS], prev_py[BRICK_CELLS], prev_pz[BRICK_CELLS];
    float vx[BRICK_CELLS], vy[BRICK_CELLS], vz[BRICK_CELLS];
    float inv_mass[BRICK_CELLS];
    uint64_t occupancy[8]; // 512-bit mask: 1 = active cell

    int origin_x, origin_y, origin_z; // global grid coords of local (0,0,0)

    bool is_occupied(int local_idx) const {
        return (occupancy[local_idx / 64] >> (local_idx % 64)) & 1;
    }
    void set_occupied(int local_idx) {
        occupancy[local_idx / 64] |= (1ULL << (local_idx % 64));
    }
};

// ── Hot/Cold bond split (Algorithm 4) ──

struct AxisBondsHot {
    float lambda[BRICK_CELLS];
    float compliance[BRICK_CELLS];
    uint8_t broken[BRICK_CELLS]; // 9 bytes per bond, 4.5KB per axis
};

struct AxisBondsCold {
    float yield_force[BRICK_CELLS];
    float force[BRICK_CELLS];    // 8 bytes per bond, 4KB per axis
};

struct BrickBonds {
    AxisBondsHot hot[3];  // +x, +y, +z
    AxisBondsCold cold[3];
};

// ── Brick allocation from global grid ──

struct BrickDomain {
    std::vector<SolverBrick> bricks;
    std::vector<BrickBonds> brick_bonds;
    int bricks_x = 0, bricks_y = 0, bricks_z = 0;

    int brick_index(int bx, int by, int bz) const {
        return bx + by * bricks_x + bz * bricks_x * bricks_y;
    }
};

static void build_bricks_from_solver(BrickDomain& domain,
                                     const SolverState& state,
                                     const BondSystem& bonds,
                                     int grid_dim) {
    // Determine brick grid extent
    domain.bricks_x = (grid_dim + BRICK_DIM - 1) / BRICK_DIM;
    domain.bricks_y = (grid_dim + BRICK_DIM - 1) / BRICK_DIM;
    domain.bricks_z = (grid_dim + BRICK_DIM - 1) / BRICK_DIM;
    int total_bricks = domain.bricks_x * domain.bricks_y * domain.bricks_z;

    domain.bricks.resize(total_bricks);
    domain.brick_bonds.resize(total_bricks);

    // Zero all bricks
    for (int bi = 0; bi < total_bricks; bi++) {
        auto& b = domain.bricks[bi];
        std::memset(b.px, 0, sizeof(b.px));
        std::memset(b.py, 0, sizeof(b.py));
        std::memset(b.pz, 0, sizeof(b.pz));
        std::memset(b.prev_px, 0, sizeof(b.prev_px));
        std::memset(b.prev_py, 0, sizeof(b.prev_py));
        std::memset(b.prev_pz, 0, sizeof(b.prev_pz));
        std::memset(b.vx, 0, sizeof(b.vx));
        std::memset(b.vy, 0, sizeof(b.vy));
        std::memset(b.vz, 0, sizeof(b.vz));
        std::memset(b.inv_mass, 0, sizeof(b.inv_mass));
        std::memset(b.occupancy, 0, sizeof(b.occupancy));
    }

    // Zero all brick bonds
    for (int bi = 0; bi < total_bricks; bi++) {
        auto& bb = domain.brick_bonds[bi];
        for (int axis = 0; axis < 3; axis++) {
            std::memset(&bb.hot[axis], 0, sizeof(AxisBondsHot));
            std::memset(&bb.cold[axis], 0, sizeof(AxisBondsCold));
        }
    }

    // Set brick origins
    for (int bz = 0; bz < domain.bricks_z; bz++) {
        for (int by = 0; by < domain.bricks_y; by++) {
            for (int bx = 0; bx < domain.bricks_x; bx++) {
                int bi = domain.brick_index(bx, by, bz);
                domain.bricks[bi].origin_x = bx * BRICK_DIM;
                domain.bricks[bi].origin_y = by * BRICK_DIM;
                domain.bricks[bi].origin_z = bz * BRICK_DIM;
            }
        }
    }

    // Copy state from global arrays into bricks
    for (int gz = 0; gz < grid_dim; gz++) {
        for (int gy = 0; gy < grid_dim; gy++) {
            for (int gx = 0; gx < grid_dim; gx++) {
                uint32_t idx = static_cast<uint32_t>(gx + gy * grid_dim + gz * grid_dim * grid_dim);
                if (idx >= state.count) continue;

                int bx = gx / BRICK_DIM, by = gy / BRICK_DIM, bz = gz / BRICK_DIM;
                int lx = gx % BRICK_DIM, ly = gy % BRICK_DIM, lz = gz % BRICK_DIM;
                int local_idx = lx + ly * BRICK_DIM + lz * BRICK_DIM * BRICK_DIM;
                int bi = domain.brick_index(bx, by, bz);

                auto& brick = domain.bricks[bi];
                brick.px[local_idx] = state.px[idx];
                brick.py[local_idx] = state.py[idx];
                brick.pz[local_idx] = state.pz[idx];
                brick.prev_px[local_idx] = state.prev_px[idx];
                brick.prev_py[local_idx] = state.prev_py[idx];
                brick.prev_pz[local_idx] = state.prev_pz[idx];
                brick.vx[local_idx] = state.vx[idx];
                brick.vy[local_idx] = state.vy[idx];
                brick.vz[local_idx] = state.vz[idx];
                brick.inv_mass[local_idx] = state.inv_mass[idx];
                if (state.inv_mass[idx] > 0.0f) {
                    brick.set_occupied(local_idx);
                }
            }
        }
    }

    // Mark static anchor cells referenced by intact bonds as occupied.
    // Static cells (inv_mass=0) have valid positions and must participate in
    // the XPBD solve as immovable endpoints.
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        auto mark_occupied = [&](uint32_t idx) {
            int gx = idx % grid_dim, gy = (idx / grid_dim) % grid_dim, gz = idx / (grid_dim * grid_dim);
            int bx = gx / BRICK_DIM, by = gy / BRICK_DIM, bz = gz / BRICK_DIM;
            int lx = gx % BRICK_DIM, ly = gy % BRICK_DIM, lz = gz % BRICK_DIM;
            int local_idx = lx + ly * BRICK_DIM + lz * BRICK_DIM * BRICK_DIM;
            int bi = domain.brick_index(bx, by, bz);
            domain.bricks[bi].set_occupied(local_idx);
        };
        mark_occupied(bonds.cell_a[b]);
        mark_occupied(bonds.cell_b[b]);
    }

    // Build lattice-native bonds from global bond data
    // Map global bonds to per-brick axis bonds
    for (uint32_t b = 0; b < bonds.count; b++) {
        uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
        int ax = ia % grid_dim, ay = (ia / grid_dim) % grid_dim, az = ia / (grid_dim * grid_dim);
        int bx_val = ib % grid_dim, by_val = (ib / grid_dim) % grid_dim, bz_val = ib / (grid_dim * grid_dim);

        // Determine axis: which coordinate differs?
        int dx = bx_val - ax, dy = by_val - ay, dz = bz_val - az;
        int axis = -1;
        if (dx == 1 && dy == 0 && dz == 0) axis = 0;      // +x
        else if (dx == 0 && dy == 1 && dz == 0) axis = 1;  // +y
        else if (dx == 0 && dy == 0 && dz == 1) axis = 2;  // +z
        else continue; // negative direction or diagonal -- skip (handled by reverse)

        // Map cell_a to brick + local index
        int brick_x = ax / BRICK_DIM, brick_y = ay / BRICK_DIM, brick_z = az / BRICK_DIM;
        int lx = ax % BRICK_DIM, ly = ay % BRICK_DIM, lz = az % BRICK_DIM;
        int local_idx = lx + ly * BRICK_DIM + lz * BRICK_DIM * BRICK_DIM;
        int bi = domain.brick_index(brick_x, brick_y, brick_z);

        auto& bb = domain.brick_bonds[bi];
        bb.hot[axis].compliance[local_idx] = bonds.compliance[b];
        bb.hot[axis].broken[local_idx] = bonds.broken[b];
        bb.cold[axis].yield_force[local_idx] = bonds.yield_force[b];
        bb.cold[axis].force[local_idx] = bonds.force[b];
    }
}

// ── Write brick state back to global arrays ──

static void writeback_bricks(const BrickDomain& domain,
                             SolverState& state,
                             BondSystem& bonds,
                             int grid_dim) {
    for (size_t bi = 0; bi < domain.bricks.size(); bi++) {
        const auto& brick = domain.bricks[bi];
        for (int local_idx = 0; local_idx < BRICK_CELLS; local_idx++) {
            if (!brick.is_occupied(local_idx)) continue;
            if (brick.inv_mass[local_idx] <= 0.0f) continue; // static anchor: unchanged

            int lx = local_idx % BRICK_DIM;
            int ly = (local_idx / BRICK_DIM) % BRICK_DIM;
            int lz = local_idx / (BRICK_DIM * BRICK_DIM);
            int gx = brick.origin_x + lx;
            int gy = brick.origin_y + ly;
            int gz = brick.origin_z + lz;
            if (gx >= grid_dim || gy >= grid_dim || gz >= grid_dim) continue;

            uint32_t idx = static_cast<uint32_t>(gx + gy * grid_dim + gz * grid_dim * grid_dim);
            state.px[idx] = brick.px[local_idx];
            state.py[idx] = brick.py[local_idx];
            state.pz[idx] = brick.pz[local_idx];
            state.prev_px[idx] = brick.prev_px[local_idx];
            state.prev_py[idx] = brick.prev_py[local_idx];
            state.prev_pz[idx] = brick.prev_pz[local_idx];
            state.vx[idx] = brick.vx[local_idx];
            state.vy[idx] = brick.vy[local_idx];
            state.vz[idx] = brick.vz[local_idx];
        }
    }

    // Write back bond forces/broken/lambda for INTERIOR bonds only.
    // Boundary bonds (endpoints in different bricks) were solved into the global
    // bonds.lambda[b] array directly and must NOT be overwritten from brick-local
    // arrays (which were zeroed at reset and never updated for boundary bonds).
    for (uint32_t b = 0; b < bonds.count; b++) {
        uint32_t ia = bonds.cell_a[b];
        int ax = ia % grid_dim, ay = (ia / grid_dim) % grid_dim, az = ia / (grid_dim * grid_dim);
        uint32_t ib = bonds.cell_b[b];
        int bx_val = ib % grid_dim, by_val = (ib / grid_dim) % grid_dim, bz_val = ib / (grid_dim * grid_dim);

        int dx = bx_val - ax, dy = by_val - ay, dz = bz_val - az;
        int axis = -1;
        if (dx == 1 && dy == 0 && dz == 0) axis = 0;
        else if (dx == 0 && dy == 1 && dz == 0) axis = 1;
        else if (dx == 0 && dy == 0 && dz == 1) axis = 2;
        else continue;

        // Skip boundary bonds -- their lambda/force live in the global arrays already.
        // Force recovery for boundary bonds happens in step 4 below.
        if (ax / BRICK_DIM != bx_val / BRICK_DIM ||
            ay / BRICK_DIM != by_val / BRICK_DIM ||
            az / BRICK_DIM != bz_val / BRICK_DIM) {
            continue;
        }

        int brick_x = ax / BRICK_DIM, brick_y = ay / BRICK_DIM, brick_z = az / BRICK_DIM;
        int lx = ax % BRICK_DIM, ly = ay % BRICK_DIM, lz = az % BRICK_DIM;
        int local_idx = lx + ly * BRICK_DIM + lz * BRICK_DIM * BRICK_DIM;
        int bi_idx = domain.brick_index(brick_x, brick_y, brick_z);
        if (bi_idx < 0 || bi_idx >= static_cast<int>(domain.brick_bonds.size())) continue;

        bonds.force[b] = domain.brick_bonds[bi_idx].cold[axis].force[local_idx];
        bonds.broken[b] = domain.brick_bonds[bi_idx].hot[axis].broken[local_idx];
        bonds.lambda[b] = domain.brick_bonds[bi_idx].hot[axis].lambda[local_idx];
    }
}

// ── Lattice-native interior bond solve (Algorithm 3) ──
// Solves bonds along one axis within a single brick.
// No index arrays needed -- neighbor = local_idx + stride.

static void solve_brick_axis(SolverBrick& brick, AxisBondsHot& hot,
                             float inv_dt2, float rest_dist,
                             int axis, int stride) {
    // Boundary check: which local coordinate must be < 7?
    // axis 0 (+x): lx < 7, axis 1 (+y): ly < 7, axis 2 (+z): lz < 7
    for (int local_idx = 0; local_idx < BRICK_CELLS; local_idx++) {
        // Skip boundary cells (neighbor is in adjacent brick)
        int coord;
        if (axis == 0) coord = local_idx % BRICK_DIM;
        else if (axis == 1) coord = (local_idx / BRICK_DIM) % BRICK_DIM;
        else coord = local_idx / (BRICK_DIM * BRICK_DIM);

        if (coord >= BRICK_DIM - 1) continue;
        if (!brick.is_occupied(local_idx)) continue;
        if (hot.broken[local_idx]) continue;

        int neighbor_idx = local_idx + stride;
        if (!brick.is_occupied(neighbor_idx)) continue;

        int ia = local_idx, ib = neighbor_idx;
        float dx = brick.px[ia] - brick.px[ib];
        float dy = brick.py[ia] - brick.py[ib];
        float dz = brick.pz[ia] - brick.pz[ib];
        float dist_sq = dx*dx + dy*dy + dz*dz;

        float dist = std::sqrt(dist_sq);
        float safe_dist = dist + 1e-20f;
        float inv_dist = 1.0f / safe_dist;
        float dist_mask = (dist > 1e-7f) ? 1.0f : 0.0f;
        inv_dist *= dist_mask;

        float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
        float C = dist - rest_dist;
        float w_a = brick.inv_mass[ia], w_b = brick.inv_mass[ib];
        float alpha_tilde = hot.compliance[local_idx] * inv_dt2;
        float denom = w_a + w_b + alpha_tilde;
        float safe_denom = denom + 1e-20f;
        float denom_mask = (denom > 1e-10f) ? 1.0f : 0.0f;

        float delta_lambda = -(C + alpha_tilde * hot.lambda[local_idx]) / safe_denom;
        delta_lambda *= dist_mask * denom_mask;

        hot.lambda[local_idx] += delta_lambda;
        float corr_a = w_a * delta_lambda;
        float corr_b = w_b * delta_lambda;
        brick.px[ia] += nx * corr_a;
        brick.py[ia] += ny * corr_a;
        brick.pz[ia] += nz * corr_a;
        brick.px[ib] -= nx * corr_b;
        brick.py[ib] -= ny * corr_b;
        brick.pz[ib] -= nz * corr_b;
    }
}

// ── Persistent brick domain (allocated once in prepare, reused across substeps) ──

static BrickDomain* s_brick_domain = nullptr;
static int s_brick_grid_dim = 0;

void brick_prepare(SolverState& state, BondSystem& bonds) {
    s_brick_grid_dim = 1;
    while (s_brick_grid_dim * s_brick_grid_dim * s_brick_grid_dim < static_cast<int>(state.count))
        s_brick_grid_dim++;
    if (!s_brick_domain) s_brick_domain = new BrickDomain();
    // Pre-allocate bricks for this grid size (reused across substeps)
    int bx = (s_brick_grid_dim + BRICK_DIM - 1) / BRICK_DIM;
    int by = bx, bz = bx;
    int total = bx * by * bz;
    s_brick_domain->bricks_x = bx;
    s_brick_domain->bricks_y = by;
    s_brick_domain->bricks_z = bz;
    s_brick_domain->bricks.resize(total);
    s_brick_domain->brick_bonds.resize(total);
    // Set origins once
    for (int z = 0; z < bz; z++)
        for (int y = 0; y < by; y++)
            for (int x = 0; x < bx; x++) {
                int bi = x + y * bx + z * bx * by;
                s_brick_domain->bricks[bi].origin_x = x * BRICK_DIM;
                s_brick_domain->bricks[bi].origin_y = y * BRICK_DIM;
                s_brick_domain->bricks[bi].origin_z = z * BRICK_DIM;
            }
}

void brick_cleanup(SolverState& /*state*/, BondSystem& /*bonds*/) {
    delete s_brick_domain;
    s_brick_domain = nullptr;
    s_brick_grid_dim = 0;
}

// ── Fast state copy into pre-allocated bricks (no allocation) ──

static void copy_state_to_bricks(BrickDomain& domain,
                                  const SolverState& state,
                                  const BondSystem& bonds,
                                  int grid_dim) {
    // Zero occupancy only (positions are overwritten, not accumulated)
    for (auto& b : domain.bricks) {
        std::memset(b.occupancy, 0, sizeof(b.occupancy));
    }

    // Helper: copy a global cell into its brick and mark occupied
    auto copy_cell_to_brick = [&](uint32_t idx) {
        int gx = idx % grid_dim;
        int gy = (idx / grid_dim) % grid_dim;
        int gz = idx / (grid_dim * grid_dim);
        int bxi = gx / BRICK_DIM, byi = gy / BRICK_DIM, bzi = gz / BRICK_DIM;
        int lx = gx % BRICK_DIM, ly = gy % BRICK_DIM, lz = gz % BRICK_DIM;
        int local_idx = lx + ly * BRICK_DIM + lz * BRICK_DIM * BRICK_DIM;
        int bi = domain.brick_index(bxi, byi, bzi);
        if (bi < 0 || bi >= static_cast<int>(domain.bricks.size())) return;

        auto& brick = domain.bricks[bi];
        if (brick.is_occupied(local_idx)) return; // already copied
        brick.px[local_idx] = state.px[idx];
        brick.py[local_idx] = state.py[idx];
        brick.pz[local_idx] = state.pz[idx];
        brick.vx[local_idx] = state.vx[idx];
        brick.vy[local_idx] = state.vy[idx];
        brick.vz[local_idx] = state.vz[idx];
        brick.inv_mass[local_idx] = state.inv_mass[idx];
        brick.set_occupied(local_idx);
    };

    // Copy dynamic cells (active_cells = inv_mass > 0)
    for (uint32_t a = 0; a < state.active_count; a++) {
        copy_cell_to_brick(state.active_cells[a]);
    }

    // Copy static anchor cells referenced by bonds.
    // Static cells (inv_mass=0) have valid positions and must participate in
    // the XPBD solve as immovable endpoints — they apply corrections to their
    // dynamic neighbors. Without this, bonds to static anchors are silently dropped.
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        copy_cell_to_brick(bonds.cell_a[b]);
        copy_cell_to_brick(bonds.cell_b[b]);
    }

    // Copy bond data into brick-local axis bond arrays
    for (auto& bb : domain.brick_bonds) {
        for (int axis = 0; axis < 3; axis++) {
            std::memset(bb.hot[axis].lambda, 0, sizeof(bb.hot[axis].lambda));
            std::memset(bb.hot[axis].broken, 0, sizeof(bb.hot[axis].broken));
        }
    }

    for (uint32_t b = 0; b < bonds.count; b++) {
        uint32_t ia = bonds.cell_a[b], ib = bonds.cell_b[b];
        int ax = ia % grid_dim, ay = (ia / grid_dim) % grid_dim, az = ia / (grid_dim * grid_dim);
        int bx_val = ib % grid_dim, by_val = (ib / grid_dim) % grid_dim, bz_val = ib / (grid_dim * grid_dim);

        int dx = bx_val - ax, dy = by_val - ay, dz = bz_val - az;
        int axis = -1;
        if (dx == 1 && dy == 0 && dz == 0) axis = 0;
        else if (dx == 0 && dy == 1 && dz == 0) axis = 1;
        else if (dx == 0 && dy == 0 && dz == 1) axis = 2;
        else continue;

        int brick_x = ax / BRICK_DIM, brick_y = ay / BRICK_DIM, brick_z = az / BRICK_DIM;
        int lx = ax % BRICK_DIM, ly = ay % BRICK_DIM, lz = az % BRICK_DIM;
        int local_idx = lx + ly * BRICK_DIM + lz * BRICK_DIM * BRICK_DIM;
        int bi = domain.brick_index(brick_x, brick_y, brick_z);
        if (bi < 0 || bi >= static_cast<int>(domain.brick_bonds.size())) continue;

        auto& bb = domain.brick_bonds[bi];
        bb.hot[axis].compliance[local_idx] = bonds.compliance[b];
        bb.hot[axis].broken[local_idx] = bonds.broken[b];
        bb.cold[axis].yield_force[local_idx] = bonds.yield_force[b];
    }
}

// ── Main brick solver substep ──

void solver_brick_substep(SolverState& state, BondSystem& bonds,
                          float dt, int num_iterations,
                          SolverWorkers* workers, bool use_simd) {
    (void)workers;
    (void)use_simd;

    int grid_dim = s_brick_grid_dim;
    if (grid_dim == 0) {
        grid_dim = 1;
        while (grid_dim * grid_dim * grid_dim < static_cast<int>(state.count)) grid_dim++;
    }

    float inv_dt2 = 1.0f / (dt * dt);
    float rest_dist = 0.05f;
    if (bonds.count > 0) {
        rest_dist = bonds.rest_distance[0];
    }

    // Reuse pre-allocated bricks (from brick_prepare), just copy state in
    BrickDomain local_domain;
    BrickDomain& domain = s_brick_domain ? *s_brick_domain : local_domain;
    if (!s_brick_domain) {
        // Fallback: full build if prepare wasn't called
        build_bricks_from_solver(domain, state, bonds, grid_dim);
    } else {
        // Fast path: reuse structure, just copy state
        copy_state_to_bricks(domain, state, bonds, grid_dim);
    }

    // 1. PREDICT on bricks (dynamic cells only — static anchors don't move)
    float neg_g_dt = -9.81f * dt;
    for (auto& brick : domain.bricks) {
        for (int i = 0; i < BRICK_CELLS; i++) {
            if (!brick.is_occupied(i)) continue;
            if (brick.inv_mass[i] <= 0.0f) continue; // static anchor
            brick.prev_px[i] = brick.px[i];
            brick.prev_py[i] = brick.py[i];
            brick.prev_pz[i] = brick.pz[i];
            brick.vy[i] += neg_g_dt;
            brick.px[i] += brick.vx[i] * dt;
            brick.py[i] += brick.vy[i] * dt;
            brick.pz[i] += brick.vz[i] * dt;
        }
    }

    // 2. Reset lambdas (both brick-local and global for boundary bonds)
    for (auto& bb : domain.brick_bonds) {
        for (int axis = 0; axis < 3; axis++) {
            std::memset(bb.hot[axis].lambda, 0, sizeof(bb.hot[axis].lambda));
        }
    }
    if (bonds.count > 0) {
        std::memset(bonds.lambda.data(), 0, bonds.count * sizeof(float));
    }

    // 3. SOLVE: iterate over bricks, solve interior bonds per axis
    //    Then solve cross-brick boundary bonds using global arrays.
    int strides[3] = {1, BRICK_DIM, BRICK_DIM * BRICK_DIM};
    for (int iter = 0; iter < num_iterations; iter++) {
        // Interior bonds (lattice-native, no index arrays needed)
        for (int axis = 0; axis < 3; axis++) {
            for (size_t bi = 0; bi < domain.bricks.size(); bi++) {
                solve_brick_axis(domain.bricks[bi], domain.brick_bonds[bi].hot[axis],
                                 inv_dt2, rest_dist, axis, strides[axis]);
            }
        }

        // Boundary bonds: bonds where endpoints are in different bricks.
        // These are solved using the global bond arrays with positions read
        // from bricks and written back to bricks.
        // Identified as: bonds where cell_a/BRICK_DIM != cell_b/BRICK_DIM on the bond axis.
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;
            uint32_t ia_g = bonds.cell_a[b], ib_g = bonds.cell_b[b];
            int ax = ia_g % grid_dim, ay = (ia_g / grid_dim) % grid_dim, az = ia_g / (grid_dim * grid_dim);
            int bx = ib_g % grid_dim, by = (ib_g / grid_dim) % grid_dim, bz = ib_g / (grid_dim * grid_dim);

            // Check if endpoints are in different bricks
            if (ax / BRICK_DIM == bx / BRICK_DIM &&
                ay / BRICK_DIM == by / BRICK_DIM &&
                az / BRICK_DIM == bz / BRICK_DIM) continue; // interior bond, already solved

            // Skip if out of grid bounds
            if (ax >= grid_dim || ay >= grid_dim || az >= grid_dim) continue;
            if (bx >= grid_dim || by >= grid_dim || bz >= grid_dim) continue;

            // Read positions from bricks
            auto get_brick_pos = [&](int gx, int gy, int gz, float& px, float& py, float& pz) {
                int bxi = gx / BRICK_DIM, byi = gy / BRICK_DIM, bzi = gz / BRICK_DIM;
                int li = (gx % BRICK_DIM) + (gy % BRICK_DIM) * BRICK_DIM + (gz % BRICK_DIM) * BRICK_DIM * BRICK_DIM;
                int bi_idx = domain.brick_index(bxi, byi, bzi);
                if (bi_idx < 0 || bi_idx >= static_cast<int>(domain.bricks.size())) { px = py = pz = 0; return; }
                px = domain.bricks[bi_idx].px[li];
                py = domain.bricks[bi_idx].py[li];
                pz = domain.bricks[bi_idx].pz[li];
            };
            auto get_brick_inv_mass = [&](int gx, int gy, int gz) -> float {
                int bxi = gx / BRICK_DIM, byi = gy / BRICK_DIM, bzi = gz / BRICK_DIM;
                int li = (gx % BRICK_DIM) + (gy % BRICK_DIM) * BRICK_DIM + (gz % BRICK_DIM) * BRICK_DIM * BRICK_DIM;
                int bi_idx = domain.brick_index(bxi, byi, bzi);
                if (bi_idx < 0 || bi_idx >= static_cast<int>(domain.bricks.size())) return 0.0f;
                return domain.bricks[bi_idx].inv_mass[li];
            };
            auto apply_brick_corr = [&](int gx, int gy, int gz, float cx, float cy, float cz) {
                int bxi = gx / BRICK_DIM, byi = gy / BRICK_DIM, bzi = gz / BRICK_DIM;
                int li = (gx % BRICK_DIM) + (gy % BRICK_DIM) * BRICK_DIM + (gz % BRICK_DIM) * BRICK_DIM * BRICK_DIM;
                int bi_idx = domain.brick_index(bxi, byi, bzi);
                if (bi_idx < 0 || bi_idx >= static_cast<int>(domain.bricks.size())) return;
                domain.bricks[bi_idx].px[li] += cx;
                domain.bricks[bi_idx].py[li] += cy;
                domain.bricks[bi_idx].pz[li] += cz;
            };

            float pax, pay, paz, pbx, pby, pbz;
            get_brick_pos(ax, ay, az, pax, pay, paz);
            get_brick_pos(bx, by, bz, pbx, pby, pbz);

            float dx = pax - pbx, dy = pay - pby, dz = paz - pbz;
            float dist_sq = dx*dx + dy*dy + dz*dz;
            float dist = std::sqrt(dist_sq);
            if (dist < 1e-7f) continue;
            float inv_dist = 1.0f / dist;
            float nx = dx * inv_dist, ny = dy * inv_dist, nz = dz * inv_dist;
            float C = dist - rest_dist;
            float w_a = get_brick_inv_mass(ax, ay, az);
            float w_b = get_brick_inv_mass(bx, by, bz);
            float alpha_tilde = bonds.compliance[b] * inv_dt2;
            float denom = w_a + w_b + alpha_tilde;
            if (denom < 1e-10f) continue;

            float delta_lambda = -(C + alpha_tilde * bonds.lambda[b]) / denom;
            bonds.lambda[b] += delta_lambda;
            float corr_a = w_a * delta_lambda;
            float corr_b = w_b * delta_lambda;
            apply_brick_corr(ax, ay, az, nx * corr_a, ny * corr_a, nz * corr_a);
            apply_brick_corr(bx, by, bz, -nx * corr_b, -ny * corr_b, -nz * corr_b);
        }
    }

    // 4. Force recovery from lambdas
    for (auto& bb : domain.brick_bonds) {
        for (int axis = 0; axis < 3; axis++) {
            for (int i = 0; i < BRICK_CELLS; i++) {
                bb.cold[axis].force[i] = std::abs(bb.hot[axis].lambda[i]) * inv_dt2;
            }
        }
    }

    // 5. Velocity update on bricks (dynamic cells only)
    float inv_dt = 1.0f / dt;
    for (auto& brick : domain.bricks) {
        for (int i = 0; i < BRICK_CELLS; i++) {
            if (!brick.is_occupied(i)) continue;
            if (brick.inv_mass[i] <= 0.0f) continue; // static anchor
            brick.vx[i] = (brick.px[i] - brick.prev_px[i]) * inv_dt;
            brick.vy[i] = (brick.py[i] - brick.prev_py[i]) * inv_dt;
            brick.vz[i] = (brick.pz[i] - brick.prev_pz[i]) * inv_dt;
        }
    }

    // 6. Write back to global state (interior bond lambda/force/broken from bricks)
    writeback_bricks(domain, state, bonds, grid_dim);

    // 7. Force recovery: solver-independent constitutive relation (all bonds)
    // Overwrites both intra-brick and boundary bond forces uniformly.
    recover_bond_forces(state, bonds, inv_dt2);
}
