#include "mfd/simulation.h"
#include "mfd/damage.h"
#include "mfd/materials.h"
#include <algorithm>
#include <cmath>
#include <thread>

// Helper: sync float damage array from grid cells
static void sync_damage_from_grid(std::vector<float>& cell_damage, const VoxelGrid& grid) {
    uint32_t total = static_cast<uint32_t>(grid.dim * grid.dim * grid.dim);
    cell_damage.resize(total);
    for (uint32_t i = 0; i < total; i++) {
        cell_damage[i] = static_cast<float>(grid.cells[i].damage);
    }
}

// Helper: write float damage back to grid cells
static void sync_damage_to_grid(const std::vector<float>& cell_damage, VoxelGrid& grid) {
    uint32_t total = static_cast<uint32_t>(grid.dim * grid.dim * grid.dim);
    for (uint32_t i = 0; i < total; i++) {
        grid.cells[i].damage = damage_to_uint8(cell_damage[i]);
    }
}

void Simulation::init(const SimConfig& cfg) {
    config = cfg;
    grid.init(cfg.grid_dim, cfg.cell_size);
    bonds.clear();
    solver_state.init(0);
    entities.clear();
    contact_cache.clear();
    events.clear();
    active_forces.clear();
    next_force_id = 1;
    zone.reset();
    needs_connectivity_scan = false;
    solver_dispatch = nullptr;
    next_entity_id = 1;
    uint32_t total = static_cast<uint32_t>(cfg.grid_dim * cfg.grid_dim * cfg.grid_dim);
    cell_damage.assign(total, 0.0f);
    // Always create parallel solver — test like you ship.
    // 0 = auto (hardware_concurrency), >0 = explicit count.
    int threads = cfg.num_solver_threads;
    if (threads <= 0) threads = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
    solver_workers = std::make_unique<SolverWorkers>();
    solver_workers->init(threads);
}

void Simulation::rebuild_bonds() {
    generate_bonds(bonds, grid, zone.get());
    init_solver_from_grid(solver_state, grid, zone.get());
    bonds.invalidate_lambdas(); // topology changed — warmstart must restart from zero
    needs_connectivity_scan = true;
}

void Simulation::activate_zone(int cx, int cy, int cz, int radius) {
    zone = std::make_unique<InteractionZone>(
        InteractionZone::from_center(cx, cy, cz, radius, config.grid_dim));
    rebuild_bonds();
}

void Simulation::expand_zone(int cx, int cy, int cz, int radius) {
    auto new_zone = InteractionZone::from_center(cx, cy, cz, radius, config.grid_dim);
    if (zone) {
        // Merge: take the union of old and new zone bounds
        zone->min_x = std::min(zone->min_x, new_zone.min_x);
        zone->min_y = std::min(zone->min_y, new_zone.min_y);
        zone->min_z = std::min(zone->min_z, new_zone.min_z);
        zone->max_x = std::max(zone->max_x, new_zone.max_x);
        zone->max_y = std::max(zone->max_y, new_zone.max_y);
        zone->max_z = std::max(zone->max_z, new_zone.max_z);
    } else {
        zone = std::make_unique<InteractionZone>(new_zone);
    }
    rebuild_bonds();
}

uint32_t Simulation::add_force(uint32_t cell_idx, Vec3 force, int duration_ticks) {
    uint32_t id = next_force_id++;
    active_forces.push_back({force, cell_idx, id, duration_ticks});
    return id;
}

void Simulation::remove_force(uint32_t source_id) {
    active_forces.erase(
        std::remove_if(active_forces.begin(), active_forces.end(),
            [source_id](const ActiveForce& f) { return f.source_id == source_id; }),
        active_forces.end());
}

void Simulation::step(float dt) {
    if (dt <= 0.0f) return;

    float substep_dt = dt / static_cast<float>(config.num_substeps);

    for (int sub = 0; sub < config.num_substeps; sub++) {
        // -------------------------------------------------------------------
        // 0. Apply sustained forces (wedges, weight, clamps)
        // -------------------------------------------------------------------
        for (auto& af : active_forces) {
            if (af.cell_index < solver_state.count && solver_state.inv_mass[af.cell_index] > 0.0f) {
                float im = solver_state.inv_mass[af.cell_index];
                solver_state.vx[af.cell_index] += af.force.x * im * substep_dt;
                solver_state.vy[af.cell_index] += af.force.y * im * substep_dt;
                solver_state.vz[af.cell_index] += af.force.z * im * substep_dt;
            }
        }
        // Tick down and remove expired forces
        active_forces.erase(
            std::remove_if(active_forces.begin(), active_forces.end(),
                [](ActiveForce& f) { return f.remaining_ticks > 0 && --f.remaining_ticks == 0; }),
            active_forces.end());

        // -------------------------------------------------------------------
        // 1. Solver substep: predict + solve constraints + velocity update
        //    [DISPATCH: solver_substep] -- variant injection point
        // -------------------------------------------------------------------
        if (solver_dispatch)
            solver_dispatch(solver_state, bonds, substep_dt,
                            config.num_iterations, solver_workers.get(),
                            config.use_simd);
        else
            solver_substep(solver_state, bonds, substep_dt, config.num_iterations,
                           solver_workers.get(), config.use_simd);

        // -------------------------------------------------------------------
        // 2. Damage / fracture from bond forces
        //    Yield mode determines behavior:
        //    BRITTLE:     force > yield -> instant break, no damage ramp (rock, glass)
        //    DIRECTIONAL: damage accumulates, grain-dependent (wood)
        //    PLASTIC:     future: rest distance changes (mud/clay via MPM)
        //    DUCTILE:     future: plastic deform then break (metal)
        //
        // -------------------------------------------------------------------
        bool any_broken = false;

        for (uint32_t b = 0; b < bonds.count; b++) {
            if (bonds.broken[b]) continue;

            float bond_force = bonds.force[b];
            float bond_yield = bonds.yield_force[b];

            uint32_t ia = bonds.cell_a[b];
            uint32_t ib = bonds.cell_b[b];

            // Convert linear index back to xyz for grid access
            int dim = grid.dim;
            int ax = ia % dim;
            int ay = (ia / dim) % dim;
            int az = ia / (dim * dim);
            int bx = ib % dim;
            int by = (ib / dim) % dim;
            int bz = ib / (dim * dim);

            const MaterialDef& mat_a = get_material(static_cast<MaterialId>(grid.cells[ia].material_id));
            const MaterialDef& mat_b = get_material(static_cast<MaterialId>(grid.cells[ib].material_id));

            // Use the more brittle material's yield mode (weakest link)
            YieldMode mode = mat_a.yield_mode;
            if (mat_b.yield_mode == YieldMode::BRITTLE || mat_a.yield_mode == YieldMode::BRITTLE)
                mode = YieldMode::BRITTLE;

            bool should_break = false;

            if (mode == YieldMode::BRITTLE) {
                // BRITTLE: no damage accumulation. Binary: intact or broken.
                // Force > yield -> instant break. The cascade propagates because
                // breaking this bond redistributes stress to neighbors, which may
                // then also exceed yield in subsequent substeps.
                if (bond_force > bond_yield && bond_yield > 0.0f) {
                    should_break = true;
                }
            } else {
                // DIRECTIONAL / DUCTILE: gradual damage accumulation
                // (Original behavior — kept for wood, metal, etc.)
                cell_damage[ia] = accumulate_damage_f(cell_damage[ia], bond_force, bond_yield, substep_dt);
                cell_damage[ib] = accumulate_damage_f(cell_damage[ib], bond_force, bond_yield, substep_dt);

                grid.cells[ia].damage = damage_to_uint8(cell_damage[ia]);
                grid.cells[ib].damage = damage_to_uint8(cell_damage[ib]);

                float eff_yield_a = effective_bond_yield_f(cell_damage[ia], mat_a, config.cell_size);
                float eff_yield_b = effective_bond_yield_f(cell_damage[ib], mat_b, config.cell_size);
                bonds.yield_force[b] = std::min(eff_yield_a, eff_yield_b);

                if (bond_force > bonds.yield_force[b] && bonds.yield_force[b] > 0.0f) {
                    should_break = true;
                }
            }

            // -----------------------------------------------------------
            // 3. Break bond if yield exceeded
            // -----------------------------------------------------------
            if (should_break) {
                bonds.broken[b] = 1;
                any_broken = true;

                // Emit fracture event
                Vec3 pos_a = grid.cell_center(ax, ay, az);
                Vec3 pos_b = grid.cell_center(bx, by, bz);
                Vec3 mid = (pos_a + pos_b) * 0.5f;
                events.push({
                    EventType::BOND_FRACTURE,
                    static_cast<MaterialId>(grid.cells[ia].material_id),
                    static_cast<MaterialId>(grid.cells[ib].material_id),
                    mid,
                    bond_force
                });
            }
        }

        // -------------------------------------------------------------------
        // 4. Sync damage to grid (but do NOT regenerate bonds here)
        // Broken bonds must STAY broken so the connectivity scan can detect
        // detached regions. Bonds are only regenerated when topology actually
        // changes (cells added/removed via chisel, promotion, or demotion).
        // -------------------------------------------------------------------
        if (any_broken) {
            sync_damage_to_grid(cell_damage, grid);
            bonds.topology_version++; // fracture changed bond topology — warmstart invalidation signal
        }

        // -------------------------------------------------------------------
        // 5. Connectivity scan -> find detached regions
        //    Only scan when bonds broke this substep OR when topology changed
        //    externally (chisel/rebuild). Skip if no bonds exist.
        //    When zone is set, only scan zone cells.
        // -------------------------------------------------------------------
        std::vector<Region> detached;
        if ((any_broken || needs_connectivity_scan) && bonds.count > 0) {
            detached = find_detached_regions(grid, bonds, zone.get());
            needs_connectivity_scan = false;
        }

        // -------------------------------------------------------------------
        // 6. Promote detached regions immediately
        // -------------------------------------------------------------------
        bool topology_changed = false;
        for (auto& region : detached) {
            PromotedEntity ent = promote_region(grid, region, next_entity_id++);

            // Transfer velocity from solver state to the entity
            Vec3 avg_vel = {0, 0, 0};
            int vel_count = 0;
            for (auto& [cx, cy, cz] : region.cells) {
                uint32_t idx = static_cast<uint32_t>(grid.index(cx, cy, cz));
                if (idx < solver_state.count && solver_state.inv_mass[idx] > 0.0f) {
                    avg_vel = avg_vel + solver_state.get_vel(idx);
                    vel_count++;
                }
            }
            if (vel_count > 0) {
                ent.velocity = avg_vel * (1.0f / static_cast<float>(vel_count));
                // Cap fragment velocity to physically reasonable range.
                // The solver needs high forces to break bonds, but real rock fragments
                // from a sledgehammer move at 5-15 m/s, not 90.
                constexpr float MAX_FRAGMENT_SPEED = 15.0f; // m/s
                float speed = len(ent.velocity);
                if (speed > MAX_FRAGMENT_SPEED) {
                    ent.velocity = ent.velocity * (MAX_FRAGMENT_SPEED / speed);
                }
            }

            entities.push_back(std::move(ent));
            topology_changed = true;
        }

        if (topology_changed) {
            // Rebuild bonds and solver after promotion cleared cells
            sync_damage_from_grid(cell_damage, grid);
            generate_bonds(bonds, grid, zone.get());
            init_solver_from_grid(solver_state, grid, zone.get());
        }

        // -------------------------------------------------------------------
        // 7. Step rigid bodies
        // -------------------------------------------------------------------
        std::vector<uint32_t> demote_list;
        step_rigid_bodies(entities, contact_cache, substep_dt, demote_list, config.cell_size);

        // -------------------------------------------------------------------
        // 8. Execute demotions from demote_list
        // -------------------------------------------------------------------
        bool any_demoted = false;
        if (!demote_list.empty()) {
            for (uint32_t eid : demote_list) {
                for (size_t i = 0; i < entities.size(); i++) {
                    if (entities[i].entity_id == eid) {
                        DemoteResult result = demote_entity(grid, entities[i]);
                        if (result.success) {
                            // Emit demotion event
                            events.push({
                                EventType::ENTITY_GROUND_HIT,
                                entities[i].primary_material,
                                MAT_AIR,
                                entities[i].position,
                                static_cast<float>(result.cells_placed)
                            });
                            entities[i] = std::move(entities.back());
                            entities.pop_back();
                            any_demoted = true;
                            break;
                        }
                    }
                }
            }
        }

        // -------------------------------------------------------------------
        // 9. Rebuild bonds if demotions happened
        // -------------------------------------------------------------------
        if (any_demoted) {
            sync_damage_from_grid(cell_damage, grid);
            generate_bonds(bonds, grid, zone.get());
            init_solver_from_grid(solver_state, grid, zone.get());
        }

    }

    // Write final float damage values back to grid cells
    sync_damage_to_grid(cell_damage, grid);
}

void Simulation::chisel(int x, int y, int z) {
    if (!grid.in_bounds(x, y, z)) return;

    VoxelCell cell = grid.get(x, y, z);
    if (!is_solid(static_cast<MaterialId>(cell.material_id))) return;

    // Emit carve event
    events.push({
        EventType::CELL_CARVED,
        static_cast<MaterialId>(cell.material_id),
        MAT_AIR,
        grid.cell_center(x, y, z),
        1.0f
    });

    // Clear the cell to air
    uint32_t idx = static_cast<uint32_t>(grid.index(x, y, z));
    grid.set(x, y, z, {MAT_AIR, 0, 0});
    if (idx < cell_damage.size()) {
        cell_damage[idx] = 0.0f;
    }

    // Rebuild bonds (prototype: full rebuild after topology change)
    rebuild_bonds();
}

void Simulation::apply_force(int x, int y, int z, Vec3 force) {
    if (!grid.in_bounds(x, y, z)) return;

    uint32_t idx = static_cast<uint32_t>(grid.index(x, y, z));
    if (idx >= solver_state.count) return;
    if (solver_state.inv_mass[idx] <= 0.0f) return;

    // F = m*a -> dv = F * inv_mass (treated as impulse for prototype)
    Vec3 v = solver_state.get_vel(idx);
    v = v + force * solver_state.inv_mass[idx];
    solver_state.set_vel(idx, v);
}
