#include <doctest/doctest.h>
#include "mfd/solver.h"
#include "mfd/bonds.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"
#include <cmath>
#include <cstdio>
#include <string>

TEST_CASE("single bond XPBD correction moves cells toward rest distance") {
    // Two stone cells at rest distance 0.05m, displaced to 0.06m apart
    SolverState state;
    state.init(2);
    state.set_pos(0, {0.0f, 0.0f, 0.0f});
    state.set_pos(1, {0.06f, 0.0f, 0.0f}); // 0.01m past rest
    state.prev_px[0] = state.px[0]; state.prev_py[0] = state.py[0]; state.prev_pz[0] = state.pz[0];
    state.prev_px[1] = state.px[1]; state.prev_py[1] = state.py[1]; state.prev_pz[1] = state.pz[1];
    float cell_vol = 0.05f * 0.05f * 0.05f;
    state.inv_mass[0] = 1.0f / (2500.0f * cell_vol);
    state.inv_mass[1] = 1.0f / (2500.0f * cell_vol);

    BondSystem bonds;
    bonds.compliance.push_back(derive_compliance(MAT_STONE, MAT_STONE, 0.05f));
    bonds.force.push_back(0.0f);
    bonds.lambda.push_back(0.0f);
    bonds.rest_distance.push_back(0.05f);
    bonds.yield_force.push_back(derive_yield(MAT_STONE, MAT_STONE, 0.05f));
    bonds.broken.push_back(0);
    bonds.cell_a.push_back(0);
    bonds.cell_b.push_back(1);
    bonds.count = 1;


    float dt = 1.0f / 600.0f; // 10 substeps at 60Hz
    solver_substep(state, bonds, dt);

    Vec3 p0 = state.get_pos(0);
    Vec3 p1 = state.get_pos(1);
    float new_dist = len(p1 - p0);
    CHECK(new_dist < 0.06f);  // gap shrunk
    CHECK(new_dist > 0.049f); // didn't overshoot
}

TEST_CASE("force recovery matches analytic gravity load") {
    // Single stone cell resting on a fixed cell
    // Gravity force = mass * g = density * cell_size^3 * 9.81
    float cell_size = 0.05f;
    float cell_vol = cell_size * cell_size * cell_size;
    float mass = 2500.0f * cell_vol;
    float expected_force = mass * 9.81f; // ~0.307 N

    SolverState state;
    state.init(2);
    state.set_pos(0, {0.0f, 0.0f, 0.0f});      // fixed (ground)
    state.set_pos(1, {0.0f, cell_size, 0.0f});  // floating cell above
    state.prev_px[0] = state.px[0]; state.prev_py[0] = state.py[0]; state.prev_pz[0] = state.pz[0];
    state.prev_px[1] = state.px[1]; state.prev_py[1] = state.py[1]; state.prev_pz[1] = state.pz[1];
    state.inv_mass[0] = 0.0f; // fixed
    state.inv_mass[1] = 1.0f / mass;

    BondSystem bonds;
    bonds.compliance.push_back(derive_compliance(MAT_STONE, MAT_STONE, cell_size));
    bonds.force.push_back(0.0f);
    bonds.lambda.push_back(0.0f);
    bonds.rest_distance.push_back(cell_size);
    bonds.yield_force.push_back(derive_yield(MAT_STONE, MAT_STONE, cell_size));
    bonds.broken.push_back(0);
    bonds.cell_a.push_back(0);
    bonds.cell_b.push_back(1);
    bonds.count = 1;


    // Run many substeps to let force converge
    float dt = 1.0f / 600.0f;
    for (int i = 0; i < 100; i++) {
        solver_substep(state, bonds, dt);
    }
    float recovered = bonds.force[0];
    float error_pct = std::fabs(recovered - expected_force) / expected_force * 100.0f;

    {
#ifdef _WIN32
        system("if not exist test_results mkdir test_results");
#else
        system("mkdir -p test_results");
#endif
        FILE* f = fopen("test_results/solver_force_analytic.csv", "w");
        if (f) {
            fprintf(f, "applied_load_N,recovered_force_N,error_pct\n");
            fprintf(f, "%.6f,%.6f,%.2f\n", expected_force, recovered, error_pct);
            fclose(f);
        }
    }

    // Recovered force should be close to gravity
    CHECK(recovered > expected_force * 0.5f);
    CHECK(recovered < expected_force * 2.0f);
}

TEST_CASE("force scales linearly with displacement") {
    // Set up a cell hanging from a fixed cell at two different displacements
    // 1x displacement vs 2x displacement should produce ~2x force (within 15%)
    float cell_size = 0.05f;
    float cell_vol = cell_size * cell_size * cell_size;
    float mass = 2500.0f * cell_vol;
    float dt = 1.0f / 600.0f;

    auto run_trial = [&](float displacement) -> float {
        SolverState state;
        state.init(2);
        state.set_pos(0, {0.0f, 0.0f, 0.0f});                    // fixed
        state.set_pos(1, {0.0f, cell_size + displacement, 0.0f}); // displaced past rest
        state.prev_px[0] = state.px[0]; state.prev_py[0] = state.py[0]; state.prev_pz[0] = state.pz[0];
        state.prev_px[1] = state.px[1]; state.prev_py[1] = state.py[1]; state.prev_pz[1] = state.pz[1];
        state.inv_mass[0] = 0.0f; // fixed
        state.inv_mass[1] = 1.0f / mass;
        // Zero velocities to isolate displacement effect from gravity
        state.set_vel(0, {0, 0, 0});
        state.set_vel(1, {0, 0, 0});

        BondSystem bonds;
        bonds.compliance.push_back(derive_compliance(MAT_STONE, MAT_STONE, cell_size));
        bonds.force.push_back(0.0f);
        bonds.lambda.push_back(0.0f);
        bonds.rest_distance.push_back(cell_size);
        bonds.yield_force.push_back(derive_yield(MAT_STONE, MAT_STONE, cell_size));
        bonds.broken.push_back(0);
        bonds.cell_a.push_back(0);
        bonds.cell_b.push_back(1);
        bonds.count = 1;
    

        // Measure force after single substep to capture elastic response before convergence
        solver_substep(state, bonds, dt);
        return bonds.force[0];
    };

    float disp1 = 0.005f;  // small displacement
    float disp2 = 0.010f;  // 2x displacement
    float force1 = run_trial(disp1);
    float force2 = run_trial(disp2);

    // Write artifact
    {
#ifdef _WIN32
        system("if not exist test_results mkdir test_results");
#else
        system("mkdir -p test_results");
#endif
        FILE* f = fopen("test_results/solver_force_scaling.csv", "w");
        if (f) {
            fprintf(f, "displacement,recovered_force\n");
            fprintf(f, "%.4f,%.4f\n", disp1, force1);
            fprintf(f, "%.4f,%.4f\n", disp2, force2);
            fclose(f);
        }
    }

    MESSAGE("Force scaling: force1 = ", force1, " N at disp ", disp1);
    MESSAGE("Force scaling: force2 = ", force2, " N at disp ", disp2);

    REQUIRE(force1 > 0.0f);
    REQUIRE(force2 > 0.0f);
    float ratio = force2 / force1;
    MESSAGE("Force scaling: ratio = ", ratio, " (expected ~2.0)");
    CHECK(ratio > 1.7f);  // 2x within 15%
    CHECK(ratio < 2.3f);
}

TEST_CASE("convergence: residual decreases over substeps") {
    // Set up a small stressed system, track total residual per substep
    VoxelGrid grid;
    grid.init(4, 0.05f);
    for (int x = 1; x <= 2; x++)
        for (int y = 0; y <= 1; y++)
            for (int z = 1; z <= 2; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});

    BondSystem bonds;
    generate_bonds(bonds, grid);

    SolverState state;
    init_solver_from_grid(state, grid);
    // Pin bottom row
    for (int x = 1; x <= 2; x++)
        for (int z = 1; z <= 2; z++)
            state.inv_mass[grid.index(x, 0, z)] = 0.0f;

    // Displace top cells to create stress
    for (int x = 1; x <= 2; x++)
        for (int z = 1; z <= 2; z++) {
            uint32_t idx = grid.index(x, 1, z);
            state.py[idx] += 0.01f; // 1cm displacement
        }

    float dt = 1.0f / 600.0f;
    float prev_residual = 1e30f;
    int decreasing_count = 0;
    int total_steps = 20;

    // Write artifact
#ifdef _WIN32
    system("if not exist test_results mkdir test_results");
#else
    system("mkdir -p test_results");
#endif
    FILE* f = fopen("test_results/solver_convergence.csv", "w");
    if (f) fprintf(f, "substep,total_residual\n");

    for (int step = 0; step < total_steps; step++) {
        solver_substep(state, bonds, dt);

        // Total residual = sum of |force| across all bonds
        float total_residual = 0.0f;
        for (uint32_t b = 0; b < bonds.count; b++) {
            if (!bonds.broken[b])
                total_residual += std::fabs(bonds.force[b]);
        }

        if (f) fprintf(f, "%d,%.6f\n", step, total_residual);

        if (total_residual < prev_residual)
            decreasing_count++;
        prev_residual = total_residual;
    }

    if (f) fclose(f);

    MESSAGE("Convergence: ", decreasing_count, "/", total_steps - 1, " substeps had decreasing residual");
    // At least half of steps should show decreasing residual (monotonic trend)
    CHECK(decreasing_count >= total_steps / 2);
}

TEST_CASE("solver does not explode after 100 substeps") {
    VoxelGrid grid;
    grid.init(4, 0.05f);
    for (int x = 1; x <= 2; x++)
        for (int y = 0; y <= 1; y++)
            for (int z = 1; z <= 2; z++)
                grid.set(x, y, z, {MAT_STONE, 0, 0});

    BondSystem bonds;
    generate_bonds(bonds, grid);

    SolverState state;
    init_solver_from_grid(state, grid);
    // Pin bottom row (y=0)
    for (int x = 1; x <= 2; x++)
        for (int z = 1; z <= 2; z++)
            state.inv_mass[grid.index(x, 0, z)] = 0.0f;

    float dt = 1.0f / 600.0f;

#ifdef _WIN32
    system("if not exist test_results mkdir test_results");
#else
    system("mkdir -p test_results");
#endif
    FILE* sf = fopen("test_results/solver_stability.csv", "w");
    if (sf) fprintf(sf, "substep,max_vel,has_nan\n");

    for (int i = 0; i < 100; i++) {
        solver_substep(state, bonds, dt);
        float max_vel = 0.0f;
        bool has_nan = false;
        for (uint32_t j = 0; j < state.count; j++) {
            Vec3 v = state.get_vel(j);
            float vmag = len(v);
            if (vmag > max_vel) max_vel = vmag;
            Vec3 p = state.get_pos(j);
            if (std::isnan(p.x) || std::isnan(v.x)) has_nan = true;
        }
        if (sf) fprintf(sf, "%d,%.6f,%s\n", i, max_vel, has_nan ? "true" : "false");
    }
    if (sf) fclose(sf);

    // Check no NaN and bounded velocity
    for (uint32_t i = 0; i < state.count; i++) {
        Vec3 p = state.get_pos(i);
        Vec3 v = state.get_vel(i);
        CHECK(!std::isnan(p.x));
        CHECK(!std::isnan(v.x));
        CHECK(len(v) < 100.0f); // reasonable bound
    }
}
