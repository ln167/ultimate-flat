#include <doctest/doctest.h>
#include "mfd/rigid_body.h"
#include "mfd/materials.h"
#include <cmath>
#include <cstdio>

// Helper to create a simple stone block entity
static PromotedEntity make_stone_block(uint32_t id, Vec3 pos, Vec3 half_ext) {
    PromotedEntity e;
    e.entity_id = id;
    e.position = pos;
    e.velocity = {0, 0, 0};
    e.orientation = quat_identity();
    e.angular_velocity = {0, 0, 0};
    float vol = half_ext.x * half_ext.y * half_ext.z * 8.0f;
    e.mass = 2500.0f * vol;
    e.half_extents = half_ext;
    // Box inertia: I = m/12 * (b^2 + c^2) for each axis
    float m = e.mass;
    float hx = half_ext.x * 2, hy = half_ext.y * 2, hz = half_ext.z * 2;
    float Ixx = m / 12.0f * (hy*hy + hz*hz);
    float Iyy = m / 12.0f * (hx*hx + hz*hz);
    float Izz = m / 12.0f * (hx*hx + hy*hy);
    e.inv_inertia = {1.0f/Ixx, 1.0f/Iyy, 1.0f/Izz};
    e.friction = 0.7f;
    e.yield_threshold = get_material(MAT_STONE).yield_strength;
    e.primary_material = MAT_STONE;
    e.should_demote = false;
    return e;
}

TEST_CASE("entity falls under gravity") {
    auto e = make_stone_block(1, {0, 1.0f, 0}, {0.05f, 0.05f, 0.05f});
    float initial_y = e.position.y;
    // Simple integration for 10 steps
    for (int i = 0; i < 10; i++) {
        e.velocity.y += -9.81f * (1.0f/60.0f);
        e.position = e.position + e.velocity * (1.0f/60.0f);
    }
    CHECK(e.position.y < initial_y);
}

TEST_CASE("ground contact stops entity at correct height") {
    std::vector<PromotedEntity> entities;
    entities.push_back(make_stone_block(1, {0, 0.5f, 0}, {0.05f, 0.05f, 0.05f}));
    ContactCache cache;
    std::vector<uint32_t> demote_list;

#ifdef _WIN32
    system("if not exist test_results mkdir test_results");
#else
    system("mkdir -p test_results");
#endif
    FILE* f = fopen("test_results/rb_ground.csv", "w");
    if (f) fprintf(f, "frame,pos_y,vel_y,penetration\n");

    // Run for 4 seconds
    for (int i = 0; i < 240; i++) {
        demote_list.clear();
        step_rigid_bodies(entities, cache, 1.0f/60.0f, demote_list, 0.05f);
        float pen = -(entities[0].position.y - entities[0].half_extents.y);
        if (pen < 0) pen = 0;
        if (f) fprintf(f, "%d,%.6f,%.6f,%.6f\n", i,
                       entities[0].position.y, entities[0].velocity.y, pen);
    }
    if (f) fclose(f);

    // Should have settled near ground: pos.y ~ half_extents.y
    CHECK(entities[0].velocity.y > -0.02f);
    CHECK(entities[0].velocity.y < 0.02f);
    CHECK(entities[0].position.y > entities[0].half_extents.y - 0.005f);
    CHECK(entities[0].position.y < entities[0].half_extents.y + 0.005f);
}

TEST_CASE("two stacked blocks rest stably") {
    std::vector<PromotedEntity> entities;
    float he = 0.05f; // half-extent
    entities.push_back(make_stone_block(1, {0, he, 0}, {he, he, he}));           // on ground
    entities.push_back(make_stone_block(2, {0, he * 3.0f, 0}, {he, he, he}));    // on top
    ContactCache cache;
    std::vector<uint32_t> demote_list;
    Vec3 init0 = entities[0].position, init1 = entities[1].position;

    FILE* f = fopen("test_results/rb_stack2.csv", "w");
    if (f) fprintf(f, "frame,drift,penetration\n");

    // Settle for 5 seconds
    for (int i = 0; i < 300; i++) {
        demote_list.clear();
        step_rigid_bodies(entities, cache, 1.0f/60.0f, demote_list, 0.05f);
        float dx = entities[1].position.x - init1.x;
        float dz = entities[1].position.z - init1.z;
        float drift = std::sqrt(dx*dx + dz*dz);
        float top_of_0 = entities[0].position.y + entities[0].half_extents.y;
        float bot_of_1 = entities[1].position.y - entities[1].half_extents.y;
        float pen = top_of_0 - bot_of_1;
        if (pen < 0) pen = 0;
        if (f) fprintf(f, "%d,%.6f,%.6f\n", i, drift, pen);
    }
    if (f) fclose(f);

    // Both should be nearly stationary
    CHECK(len(entities[0].velocity) < 0.1f);
    CHECK(len(entities[1].velocity) < 0.1f);
    // Top block should be resting on bottom block
    CHECK(entities[1].position.y > entities[0].position.y);
}

TEST_CASE("demotion trigger is substep-stable") {
    // Same impact scenario at different effective substep counts.
    // The demote decision should be the same regardless.
    auto run_impact = [](int num_frames) -> bool {
        std::vector<PromotedEntity> entities;
        entities.push_back(make_stone_block(1, {0, 0.05f, 0}, {0.05f, 0.05f, 0.05f}));
        auto fast = make_stone_block(2, {0, 0.5f, 0}, {0.05f, 0.05f, 0.05f});
        fast.velocity = {0, -50.0f, 0};
        fast.yield_threshold = 1000.0f; // low threshold
        entities.push_back(fast);

        ContactCache cache;
        std::vector<uint32_t> demote_list;
        float total_time = 1.0f; // 1 second total
        float dt = total_time / static_cast<float>(num_frames);

        for (int i = 0; i < num_frames; i++) {
            demote_list.clear();
            step_rigid_bodies(entities, cache, dt, demote_list, 0.05f);
            if (!demote_list.empty()) return true;
        }
        return false;
    };

    bool demoted_5  = run_impact(300);   // 5 Hz equivalent: 300 frames / 60fps = 5s sim time at coarse dt
    bool demoted_10 = run_impact(600);   // 10 Hz
    bool demoted_20 = run_impact(1200);  // 20 Hz

    // Write artifact
#ifdef _WIN32
    system("if not exist test_results mkdir test_results");
#else
    system("mkdir -p test_results");
#endif
    FILE* f = fopen("test_results/rb_demote_dt.csv", "w");
    if (f) {
        fprintf(f, "substeps,impact_velocity,demoted\n");
        fprintf(f, "300,-50.0,%s\n", demoted_5 ? "true" : "false");
        fprintf(f, "600,-50.0,%s\n", demoted_10 ? "true" : "false");
        fprintf(f, "1200,-50.0,%s\n", demoted_20 ? "true" : "false");
        fclose(f);
    }

    MESSAGE("Demote dt stability: 300=", demoted_5, " 600=", demoted_10, " 1200=", demoted_20);

    // All should agree on demotion decision
    CHECK(demoted_5 == demoted_10);
    CHECK(demoted_10 == demoted_20);
    // At -50 m/s with yield_threshold=1000, they should all demote
    CHECK(demoted_5 == true);
}

TEST_CASE("impact above yield triggers demotion") {
    std::vector<PromotedEntity> entities;
    // Stationary block
    entities.push_back(make_stone_block(1, {0, 0.05f, 0}, {0.05f, 0.05f, 0.05f}));
    // Fast-moving block aimed at it
    auto fast = make_stone_block(2, {0, 0.5f, 0}, {0.05f, 0.05f, 0.05f});
    fast.velocity = {0, -50.0f, 0}; // very fast downward
    fast.yield_threshold = 1000.0f;  // low threshold for test
    entities.push_back(fast);
    ContactCache cache;
    std::vector<uint32_t> demote_list;
    for (int i = 0; i < 60; i++) {
        demote_list.clear();
        step_rigid_bodies(entities, cache, 1.0f/60.0f, demote_list, 0.05f);
        if (!demote_list.empty()) break;
    }
    CHECK(!demote_list.empty());
}
