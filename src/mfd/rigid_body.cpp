#include "mfd/rigid_body.h"
#include "mfd/contact.h"
#include "mfd/materials.h"
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------
static constexpr float GRAVITY       = -9.81f;
static constexpr int   SOLVER_ITERS  = 10;
static constexpr float BAUMGARTE     = 0.2f;   // penetration correction factor
static constexpr float SLOP          = 0.0005f; // allowed penetration before correction
static constexpr int   NUM_SUBSTEPS  = 4;       // substeps per step for stacking stability
static constexpr float LINEAR_DAMP   = 0.99f;   // per-step velocity damping
static constexpr float ANGULAR_DAMP  = 0.98f;
static constexpr float SLEEP_VEL_SQ  = 0.001f;  // squared velocity threshold for near-rest damping
static constexpr float RESTITUTION   = 0.05f;   // very low restitution for stacking stability

// ---------------------------------------------------------------------------
// Helper: compute inverse mass and inverse inertia contribution at contact
// K = 1/mA + 1/mB + (rA x n)^T * IA_inv * (rA x n) + (rB x n)^T * IB_inv * (rB x n)
// For diagonal inertia:  I_inv * v = {inv_Ixx * v.x, inv_Iyy * v.y, inv_Izz * v.z}
// ---------------------------------------------------------------------------
static Vec3 inv_inertia_mul(Vec3 inv_I, Vec3 v) {
    return {inv_I.x * v.x, inv_I.y * v.y, inv_I.z * v.z};
}

static float compute_effective_mass(
    float inv_mass_a, Vec3 inv_I_a, Vec3 rA, Vec3 n,
    float inv_mass_b, Vec3 inv_I_b, Vec3 rB
) {
    float term = inv_mass_a + inv_mass_b;
    Vec3 rAxN = cross(rA, n);
    Vec3 rBxN = cross(rB, n);
    term += dot(rAxN, inv_inertia_mul(inv_I_a, rAxN));
    term += dot(rBxN, inv_inertia_mul(inv_I_b, rBxN));
    return (term > 1e-10f) ? (1.0f / term) : 0.0f;
}

// ---------------------------------------------------------------------------
// Build tangent basis from normal
// ---------------------------------------------------------------------------
static void build_tangent_basis(Vec3 n, Vec3& t1, Vec3& t2) {
    if (std::fabs(n.y) < 0.9f) {
        t1 = norm(cross(n, Vec3{0, 1, 0}));
    } else {
        t1 = norm(cross(n, Vec3{1, 0, 0}));
    }
    t2 = cross(n, t1);
}

// ---------------------------------------------------------------------------
// Integration: semi-implicit Euler
// ---------------------------------------------------------------------------
static void integrate(std::vector<PromotedEntity>& entities, float dt) {
    for (auto& e : entities) {
        if (e.mass <= 0.0f) continue;

        // Apply gravity to velocity
        e.velocity.y += GRAVITY * dt;

        // Semi-implicit Euler: update position with new velocity
        e.position = e.position + e.velocity * dt;

        // Angular: integrate orientation via angular velocity
        float ang_speed = len(e.angular_velocity);
        if (ang_speed > 1e-6f) {
            Vec3 axis = e.angular_velocity * (1.0f / ang_speed);
            Quat dq = quat_from_axis_angle(axis, ang_speed * dt);
            e.orientation = quat_norm(quat_mul(dq, e.orientation));
        }
    }
}

// ---------------------------------------------------------------------------
// AABB helpers
// ---------------------------------------------------------------------------
struct SimpleAABB { Vec3 mn, mx; };

static SimpleAABB entity_aabb(const PromotedEntity& e) {
    // For prototype: axis-aligned bounding box from half_extents (ignoring rotation)
    return {
        e.position - e.half_extents,
        e.position + e.half_extents
    };
}

static bool aabb_overlap(SimpleAABB a, SimpleAABB b) {
    if (a.mx.x < b.mn.x || a.mn.x > b.mx.x) return false;
    if (a.mx.y < b.mn.y || a.mn.y > b.mx.y) return false;
    if (a.mx.z < b.mn.z || a.mn.z > b.mx.z) return false;
    return true;
}

// ---------------------------------------------------------------------------
// Generate ground contact manifold for entity at index `idx`
// Ground is at y=0, normal = (0,1,0)
// Contact points = 4 bottom corners of AABB
// ---------------------------------------------------------------------------
static bool generate_ground_contacts(const PromotedEntity& e, size_t idx, ContactManifold& m) {
    float bottom_y = e.position.y - e.half_extents.y;
    float pen = -bottom_y; // positive when below ground

    if (pen < -0.01f) return false; // well above ground, no contact

    m.entity_a = idx;
    m.entity_b = SIZE_MAX; // ground
    m.friction = e.friction * 0.8f; // combined friction
    m.restitution = RESTITUTION;
    m.point_count = 4;

    Vec3 he = e.half_extents;
    Vec3 p = e.position;

    // 4 bottom corners of the AABB
    Vec3 corners[4] = {
        {p.x - he.x, p.y - he.y, p.z - he.z},
        {p.x + he.x, p.y - he.y, p.z - he.z},
        {p.x - he.x, p.y - he.y, p.z + he.z},
        {p.x + he.x, p.y - he.y, p.z + he.z},
    };

    for (int i = 0; i < 4; i++) {
        m.points[i].position = corners[i];
        m.points[i].normal = {0, 1, 0};
        m.points[i].penetration = -corners[i].y; // how far below y=0
        if (m.points[i].penetration < 0) m.points[i].penetration = 0;
        m.points[i].normal_impulse = 0;
        m.points[i].tangent_impulse_1 = 0;
        m.points[i].tangent_impulse_2 = 0;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Generate entity-entity AABB contact manifold
// Find minimum penetration axis, generate contact points on overlapping face
// ---------------------------------------------------------------------------
static bool generate_entity_contacts(
    const PromotedEntity& a, size_t ia,
    const PromotedEntity& b, size_t ib,
    ContactManifold& m
) {
    SimpleAABB ba = entity_aabb(a);
    SimpleAABB bb = entity_aabb(b);

    if (!aabb_overlap(ba, bb)) return false;

    // Compute overlap on each axis
    float overlap_x = std::min(ba.mx.x, bb.mx.x) - std::max(ba.mn.x, bb.mn.x);
    float overlap_y = std::min(ba.mx.y, bb.mx.y) - std::max(ba.mn.y, bb.mn.y);
    float overlap_z = std::min(ba.mx.z, bb.mx.z) - std::max(ba.mn.z, bb.mn.z);

    if (overlap_x <= 0 || overlap_y <= 0 || overlap_z <= 0) return false;

    // Find minimum penetration axis
    Vec3 normal = {0, 0, 0};
    float pen = 0;

    if (overlap_x <= overlap_y && overlap_x <= overlap_z) {
        pen = overlap_x;
        normal = (a.position.x < b.position.x) ? Vec3{-1, 0, 0} : Vec3{1, 0, 0};
    } else if (overlap_y <= overlap_x && overlap_y <= overlap_z) {
        pen = overlap_y;
        normal = (a.position.y < b.position.y) ? Vec3{0, -1, 0} : Vec3{0, 1, 0};
    } else {
        pen = overlap_z;
        normal = (a.position.z < b.position.z) ? Vec3{0, 0, -1} : Vec3{0, 0, 1};
    }

    // Ensure normal points from B toward A
    Vec3 a_to_b = b.position - a.position;
    if (dot(normal, a_to_b) > 0) {
        normal = normal * -1.0f;
    }

    m.entity_a = ia;
    m.entity_b = ib;
    m.friction = std::min(a.friction, b.friction);
    m.restitution = RESTITUTION;

    // Generate contact points on the overlapping face
    // Clamp to overlap region
    float cx_min = std::max(ba.mn.x, bb.mn.x);
    float cx_max = std::min(ba.mx.x, bb.mx.x);
    float cy_min = std::max(ba.mn.y, bb.mn.y);
    float cy_max = std::min(ba.mx.y, bb.mx.y);
    float cz_min = std::max(ba.mn.z, bb.mn.z);
    float cz_max = std::min(ba.mx.z, bb.mx.z);

    // Place contact points at the corners of the overlap region on the contact face
    // Depending on which axis is the contact normal
    float abs_nx = std::fabs(normal.x);
    float abs_ny = std::fabs(normal.y);
    float abs_nz = std::fabs(normal.z);

    Vec3 cp[4];
    int npts = 4;

    if (abs_ny >= abs_nx && abs_ny >= abs_nz) {
        // Y-axis is contact normal: generate 4 corners on XZ plane
        float contact_y = (normal.y > 0) ? cy_min : cy_max;
        cp[0] = {cx_min, contact_y, cz_min};
        cp[1] = {cx_max, contact_y, cz_min};
        cp[2] = {cx_min, contact_y, cz_max};
        cp[3] = {cx_max, contact_y, cz_max};
    } else if (abs_nx >= abs_ny && abs_nx >= abs_nz) {
        // X-axis: generate 4 corners on YZ plane
        float contact_x = (normal.x > 0) ? cx_min : cx_max;
        cp[0] = {contact_x, cy_min, cz_min};
        cp[1] = {contact_x, cy_max, cz_min};
        cp[2] = {contact_x, cy_min, cz_max};
        cp[3] = {contact_x, cy_max, cz_max};
    } else {
        // Z-axis: generate 4 corners on XY plane
        float contact_z = (normal.z > 0) ? cz_min : cz_max;
        cp[0] = {cx_min, cy_min, contact_z};
        cp[1] = {cx_max, cy_min, contact_z};
        cp[2] = {cx_min, cy_max, contact_z};
        cp[3] = {cx_max, cy_max, contact_z};
    }

    m.point_count = npts;
    for (int i = 0; i < npts; i++) {
        m.points[i].position = cp[i];
        m.points[i].normal = normal;
        m.points[i].penetration = pen;
        m.points[i].normal_impulse = 0;
        m.points[i].tangent_impulse_1 = 0;
        m.points[i].tangent_impulse_2 = 0;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Warm-start: copy accumulated impulses from old cache to new manifold
// Uses nearest-point matching
// ---------------------------------------------------------------------------
static void warm_start_manifold(ContactManifold& m, const ContactCache& old_cache) {
    int old_idx = old_cache.find(m.entity_a, m.entity_b);
    if (old_idx < 0) return;

    const ContactManifold& old_m = old_cache.manifolds[old_idx];

    for (int i = 0; i < m.point_count; i++) {
        float best_dist_sq = 0.01f; // max matching distance squared
        int best_j = -1;
        for (int j = 0; j < old_m.point_count; j++) {
            Vec3 d = m.points[i].position - old_m.points[j].position;
            float dsq = dot(d, d);
            if (dsq < best_dist_sq) {
                best_dist_sq = dsq;
                best_j = j;
            }
        }
        if (best_j >= 0) {
            m.points[i].normal_impulse = old_m.points[best_j].normal_impulse;
            m.points[i].tangent_impulse_1 = old_m.points[best_j].tangent_impulse_1;
            m.points[i].tangent_impulse_2 = old_m.points[best_j].tangent_impulse_2;
        }
    }
}

// ---------------------------------------------------------------------------
// Apply impulse to entity: linear + angular from contact offset
// ---------------------------------------------------------------------------
static void apply_impulse(PromotedEntity& e, Vec3 impulse, Vec3 contact_pos) {
    float inv_m = 1.0f / e.mass;
    e.velocity = e.velocity + impulse * inv_m;

    Vec3 r = contact_pos - e.position;
    Vec3 torque_impulse = cross(r, impulse);
    e.angular_velocity = e.angular_velocity + inv_inertia_mul(e.inv_inertia, torque_impulse);
}

// ---------------------------------------------------------------------------
// Solve one contact point (normal + friction)
// Returns the normal impulse magnitude applied this iteration
// ---------------------------------------------------------------------------
static float solve_contact_point(
    ContactPoint& cp,
    PromotedEntity& a,
    float inv_mass_a, Vec3 inv_I_a,
    PromotedEntity* b, // null for ground
    float inv_mass_b, Vec3 inv_I_b,
    float friction,
    float dt
) {
    Vec3 rA = cp.position - a.position;
    Vec3 rB = b ? (cp.position - b->position) : Vec3{0, 0, 0};

    // Relative velocity at contact point: vA + wA x rA - (vB + wB x rB)
    Vec3 vel_a = a.velocity + cross(a.angular_velocity, rA);
    Vec3 vel_b = b ? (b->velocity + cross(b->angular_velocity, rB)) : Vec3{0, 0, 0};
    Vec3 rel_vel = vel_a - vel_b;

    Vec3 n = cp.normal;

    // Normal impulse
    float vn = dot(rel_vel, n);

    // Baumgarte stabilization: add bias to push objects apart
    float bias = 0.0f;
    if (cp.penetration > SLOP) {
        bias = (BAUMGARTE / dt) * (cp.penetration - SLOP);
    }

    float eff_mass_n = compute_effective_mass(inv_mass_a, inv_I_a, rA, n,
                                              inv_mass_b, inv_I_b, rB);
    float lambda_n = eff_mass_n * (-(vn) + bias);

    // Accumulated clamping
    float old_impulse = cp.normal_impulse;
    cp.normal_impulse = std::max(0.0f, old_impulse + lambda_n);
    lambda_n = cp.normal_impulse - old_impulse;

    // Apply normal impulse
    Vec3 impulse_n = n * lambda_n;
    apply_impulse(a, impulse_n, cp.position);
    if (b) apply_impulse(*b, impulse_n * -1.0f, cp.position);

    // --- Friction ---
    // Recompute relative velocity after normal impulse
    vel_a = a.velocity + cross(a.angular_velocity, rA);
    vel_b = b ? (b->velocity + cross(b->angular_velocity, rB)) : Vec3{0, 0, 0};
    rel_vel = vel_a - vel_b;

    Vec3 t1, t2;
    build_tangent_basis(n, t1, t2);

    float max_friction = friction * cp.normal_impulse;

    // Tangent 1
    {
        float vt = dot(rel_vel, t1);
        float eff_mass_t = compute_effective_mass(inv_mass_a, inv_I_a, rA, t1,
                                                  inv_mass_b, inv_I_b, rB);
        float lambda_t = eff_mass_t * (-vt);
        float old_t = cp.tangent_impulse_1;
        cp.tangent_impulse_1 = std::max(-max_friction, std::min(max_friction, old_t + lambda_t));
        lambda_t = cp.tangent_impulse_1 - old_t;

        Vec3 impulse_t = t1 * lambda_t;
        apply_impulse(a, impulse_t, cp.position);
        if (b) apply_impulse(*b, impulse_t * -1.0f, cp.position);
    }

    // Tangent 2
    {
        float vt = dot(rel_vel, t2);
        float eff_mass_t = compute_effective_mass(inv_mass_a, inv_I_a, rA, t2,
                                                  inv_mass_b, inv_I_b, rB);
        float lambda_t = eff_mass_t * (-vt);
        float old_t = cp.tangent_impulse_2;
        cp.tangent_impulse_2 = std::max(-max_friction, std::min(max_friction, old_t + lambda_t));
        lambda_t = cp.tangent_impulse_2 - old_t;

        Vec3 impulse_t = t2 * lambda_t;
        apply_impulse(a, impulse_t, cp.position);
        if (b) apply_impulse(*b, impulse_t * -1.0f, cp.position);
    }

    return lambda_n;
}

// ---------------------------------------------------------------------------
// Positional correction: push entities apart to resolve remaining penetration
// Applied after velocity solve to prevent drift
// ---------------------------------------------------------------------------
static void positional_correction(
    ContactManifold& m,
    std::vector<PromotedEntity>& entities
) {
    for (int i = 0; i < m.point_count; i++) {
        ContactPoint& cp = m.points[i];
        if (cp.penetration <= SLOP) continue;

        float correction = (cp.penetration - SLOP) * 0.4f; // correction fraction

        PromotedEntity& a = entities[m.entity_a];
        float inv_mass_a = 1.0f / a.mass;
        float inv_mass_b = 0.0f;
        if (m.entity_b != SIZE_MAX) {
            inv_mass_b = 1.0f / entities[m.entity_b].mass;
        }
        float total_inv = inv_mass_a + inv_mass_b;
        if (total_inv < 1e-10f) continue;

        Vec3 offset = cp.normal * (correction / total_inv / (float)m.point_count);

        a.position = a.position + offset * inv_mass_a;
        if (m.entity_b != SIZE_MAX) {
            entities[m.entity_b].position = entities[m.entity_b].position - offset * inv_mass_b;
        }
    }
}

// ---------------------------------------------------------------------------
// Main step function
// ---------------------------------------------------------------------------
void step_rigid_bodies(
    std::vector<PromotedEntity>& entities,
    ContactCache& cache,
    float dt,
    std::vector<uint32_t>& demote_list,
    float cell_size
) {
    if (dt <= 0.0f || entities.empty()) return;

    float sub_dt = dt / static_cast<float>(NUM_SUBSTEPS);

    float peak_impulse_per_entity_dt[256] = {};
    size_t num_tracked = std::min(entities.size(), (size_t)256);

    for (int substep = 0; substep < NUM_SUBSTEPS; substep++) {
        // Save old cache for warm starting
        ContactCache old_cache = cache;
        cache.clear();

        // 1. Integrate (semi-implicit Euler: gravity -> velocity -> position)
        integrate(entities, sub_dt);

        // 2. Detect collisions and generate contact manifolds

        // 2a. Ground contacts (y=0 plane)
        for (size_t i = 0; i < entities.size(); i++) {
            ContactManifold m;
            if (generate_ground_contacts(entities[i], i, m)) {
                warm_start_manifold(m, old_cache);
                int idx = cache.add();
                if (idx >= 0) cache.manifolds[idx] = m;
            }
        }

        // 2b. Entity-entity contacts
        for (size_t i = 0; i < entities.size(); i++) {
            for (size_t j = i + 1; j < entities.size(); j++) {
                ContactManifold m;
                if (generate_entity_contacts(entities[i], i, entities[j], j, m)) {
                    warm_start_manifold(m, old_cache);
                    int idx = cache.add();
                    if (idx >= 0) cache.manifolds[idx] = m;
                }
            }
        }

        // 3. Apply warm-start impulses
        for (int mi = 0; mi < cache.count; mi++) {
            ContactManifold& m = cache.manifolds[mi];
            PromotedEntity& a = entities[m.entity_a];
            PromotedEntity* b_ptr = (m.entity_b != SIZE_MAX) ? &entities[m.entity_b] : nullptr;

            for (int pi = 0; pi < m.point_count; pi++) {
                ContactPoint& cp = m.points[pi];
                Vec3 n = cp.normal;
                Vec3 t1, t2;
                build_tangent_basis(n, t1, t2);

                Vec3 impulse = n * cp.normal_impulse + t1 * cp.tangent_impulse_1 + t2 * cp.tangent_impulse_2;
                if (len_sq(impulse) > 1e-10f) {
                    apply_impulse(a, impulse, cp.position);
                    if (b_ptr) apply_impulse(*b_ptr, impulse * -1.0f, cp.position);
                }
            }
        }

        // 4. Sequential impulse solver iterations
        for (int iter = 0; iter < SOLVER_ITERS; iter++) {
            for (int mi = 0; mi < cache.count; mi++) {
                ContactManifold& m = cache.manifolds[mi];
                PromotedEntity& a = entities[m.entity_a];
                float inv_mass_a = 1.0f / a.mass;
                Vec3 inv_I_a = a.inv_inertia;

                PromotedEntity* b_ptr = (m.entity_b != SIZE_MAX) ? &entities[m.entity_b] : nullptr;
                float inv_mass_b = b_ptr ? (1.0f / b_ptr->mass) : 0.0f;
                Vec3 inv_I_b = b_ptr ? b_ptr->inv_inertia : Vec3{0, 0, 0};

                for (int pi = 0; pi < m.point_count; pi++) {
                    solve_contact_point(
                        m.points[pi], a, inv_mass_a, inv_I_a,
                        b_ptr, inv_mass_b, inv_I_b,
                        m.friction, sub_dt
                    );

                    // Track peak impulse force for demotion (accumulate across substeps)
                    float force = std::fabs(m.points[pi].normal_impulse) / sub_dt;
                    if (m.entity_a < num_tracked) {
                        peak_impulse_per_entity_dt[m.entity_a] =
                            std::max(peak_impulse_per_entity_dt[m.entity_a], force);
                    }
                    if (m.entity_b != SIZE_MAX && m.entity_b < num_tracked) {
                        peak_impulse_per_entity_dt[m.entity_b] =
                            std::max(peak_impulse_per_entity_dt[m.entity_b], force);
                    }
                }
            }
        }

        // 5. Positional correction
        for (int mi = 0; mi < cache.count; mi++) {
            positional_correction(cache.manifolds[mi], entities);
        }

        // 6. Clamp entities above ground (safety net)
        for (auto& e : entities) {
            float min_y = e.half_extents.y;
            if (e.position.y < min_y) {
                e.position.y = min_y;
                if (e.velocity.y < 0) e.velocity.y = 0;
            }
        }
    } // end substep loop

    // 7. Damping (once per full step)
    // Damp horizontal velocity for settling. NEVER damp vertical — gravity handles that.
    // Damp angular always (prevents infinite spinning).
    for (auto& e : entities) {
        float hspeed_sq = e.velocity.x * e.velocity.x + e.velocity.z * e.velocity.z;

        // Horizontal damping: light in flight, heavy at rest
        float h_damp;
        if (hspeed_sq > 1.0f) {
            h_damp = 0.998f;       // ballistic — almost no drag
        } else if (hspeed_sq > 0.01f) {
            h_damp = 0.98f;        // settling — moderate drag
        } else {
            h_damp = 0.90f;        // near-rest — stop sliding
        }
        e.velocity.x *= h_damp;
        e.velocity.z *= h_damp;
        // Y velocity: no damping. Gravity + ground contacts handle it.

        // Angular damping
        float ang_sq = len_sq(e.angular_velocity);
        float ang_damp = (ang_sq > 1.0f) ? 0.995f : (ang_sq > 0.01f) ? 0.95f : 0.80f;
        e.angular_velocity = e.angular_velocity * ang_damp;
    }

    // 8. Demotion check: contact_pressure_estimate = peak_force / cell_size^2 > yield_threshold
    float cell_area = cell_size * cell_size;
    for (size_t i = 0; i < entities.size() && i < num_tracked; i++) {
        if (peak_impulse_per_entity_dt[i] > 0.0f) {
            float pressure = peak_impulse_per_entity_dt[i] / cell_area;
            if (pressure > entities[i].yield_threshold) {
                entities[i].should_demote = true;
                demote_list.push_back(entities[i].entity_id);
            }
        }
    }
}
