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
    entities.clear();
    contact_cache.clear();
    events.clear();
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
    generate_bonds(bonds, grid);
    init_solver_from_grid(solver_state, grid);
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
        // -------------------------------------------------------------------
        solver_substep(solver_state, bonds, substep_dt, config.num_iterations,
                       solver_workers.get(), config.use_simd);

        // -------------------------------------------------------------------
        // 2. Damage accumulation from bond forces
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

            // Accumulate damage using float precision
            cell_damage[ia] = accumulate_damage_f(cell_damage[ia], bond_force, bond_yield, substep_dt);
            cell_damage[ib] = accumulate_damage_f(cell_damage[ib], bond_force, bond_yield, substep_dt);

            // Write back to cells for yield computation
            grid.cells[ia].damage = damage_to_uint8(cell_damage[ia]);
            grid.cells[ib].damage = damage_to_uint8(cell_damage[ib]);

            // Update effective yield force based on new damage
            const MaterialDef& mat_a = get_material(static_cast<MaterialId>(grid.cells[ia].material_id));
            const MaterialDef& mat_b = get_material(static_cast<MaterialId>(grid.cells[ib].material_id));
            float eff_yield_a = effective_bond_yield_f(cell_damage[ia], mat_a, config.cell_size);
            float eff_yield_b = effective_bond_yield_f(cell_damage[ib], mat_b, config.cell_size);
            bonds.yield_force[b] = std::min(eff_yield_a, eff_yield_b);

            // -----------------------------------------------------------
            // 3. Check bonds for yield exceeded -> mark broken
            // -----------------------------------------------------------
            if (bond_force > bonds.yield_force[b] && bonds.yield_force[b] > 0.0f) {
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
        }

        // -------------------------------------------------------------------
        // 5. Connectivity scan -> find detached regions
        // -------------------------------------------------------------------
        auto detached = find_detached_regions(grid, bonds);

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
            }

            entities.push_back(std::move(ent));
            topology_changed = true;
        }

        if (topology_changed) {
            // Rebuild bonds and solver after promotion cleared cells
            sync_damage_from_grid(cell_damage, grid);
            generate_bonds(bonds, grid);
            init_solver_from_grid(solver_state, grid);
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
            generate_bonds(bonds, grid);
            init_solver_from_grid(solver_state, grid);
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
