#include "test_helpers.h"
#include <random>

TEST_CASE("Vec3 addition") {
    Vec3 a = {1.0f, 2.0f, 3.0f};
    Vec3 b = {4.0f, 5.0f, 6.0f};
    Vec3 r = a + b;
    CHECK_VEC3_APPROX(r, (Vec3{5.0f, 7.0f, 9.0f}));
}

TEST_CASE("Vec3 subtraction") {
    Vec3 a = {5.0f, 7.0f, 9.0f};
    Vec3 b = {1.0f, 2.0f, 3.0f};
    Vec3 r = a - b;
    CHECK_VEC3_APPROX(r, (Vec3{4.0f, 5.0f, 6.0f}));
}

TEST_CASE("Vec3 scalar multiply") {
    Vec3 a = {1.0f, 2.0f, 3.0f};
    Vec3 r = a * 2.0f;
    CHECK_VEC3_APPROX(r, (Vec3{2.0f, 4.0f, 6.0f}));
}

TEST_CASE("Vec3 dot product") {
    Vec3 a = {1.0f, 0.0f, 0.0f};
    Vec3 b = {0.0f, 1.0f, 0.0f};
    CHECK_APPROX(dot(a, b), 0.0f);
    CHECK_APPROX(dot(a, a), 1.0f);
}

TEST_CASE("Vec3 cross product") {
    Vec3 x = {1.0f, 0.0f, 0.0f};
    Vec3 y = {0.0f, 1.0f, 0.0f};
    Vec3 z = cross(x, y);
    CHECK_VEC3_APPROX(z, (Vec3{0.0f, 0.0f, 1.0f}));
}

TEST_CASE("Vec3 length") {
    Vec3 v = {3.0f, 4.0f, 0.0f};
    CHECK_APPROX(len(v), 5.0f);
}

TEST_CASE("Vec3 normalize") {
    Vec3 v = {3.0f, 4.0f, 0.0f};
    Vec3 n = norm(v);
    CHECK_APPROX(len(n), 1.0f);
}

TEST_CASE("Vec3 normalize zero") {
    Vec3 v = {0.0f, 0.0f, 0.0f};
    Vec3 n = norm(v);
    CHECK_VEC3_APPROX(n, (Vec3{0.0f, 0.0f, 0.0f}));
}

TEST_CASE("Quat identity rotation") {
    Quat q = quat_identity();
    Vec3 v = {1.0f, 2.0f, 3.0f};
    Vec3 r = quat_rotate(q, v);
    CHECK_VEC3_APPROX(r, v);
}

TEST_CASE("Quat 90 degree rotation") {
    // Rotate (1,0,0) 90 degrees around Y axis -> (0,0,-1)
    Quat q = quat_from_axis_angle({0.0f, 1.0f, 0.0f}, 3.14159265f / 2.0f);
    Vec3 r = quat_rotate(q, {1.0f, 0.0f, 0.0f});
    CHECK_VEC3_APPROX(r, (Vec3{0.0f, 0.0f, -1.0f}));
}

TEST_CASE("Quat normalize") {
    Quat q = {2.0f, 0.0f, 0.0f, 0.0f};
    Quat n = quat_norm(q);
    float qlen = std::sqrt(n.w * n.w + n.x * n.x + n.y * n.y + n.z * n.z);
    CHECK_APPROX(qlen, 1.0f);
}

TEST_CASE("AABB contains") {
    AABB box = {{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 10.0f}};
    CHECK(aabb_contains(box, {5.0f, 5.0f, 5.0f}));
    CHECK_FALSE(aabb_contains(box, {-1.0f, 5.0f, 5.0f}));
}

// Property-based tests: 10,000 random inputs
TEST_CASE("Property: normalize produces unit length") {
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(-100.0f, 100.0f);

    int failures = 0;
    for (int i = 0; i < 10000; ++i) {
        Vec3 v = {dist(rng), dist(rng), dist(rng)};
        if (len(v) < 0.0001f) continue; // skip near-zero
        Vec3 n = norm(v);
        if (std::abs(len(n) - 1.0f) > TEST_EPSILON) {
            FAIL_CHECK("normalize failed for input " << i << ": (" << v.x << "," << v.y << "," << v.z << ")");
            if (++failures > 3) break;
        }
    }
}

TEST_CASE("Property: cross product perpendicular to inputs") {
    std::mt19937 rng(123);
    std::uniform_real_distribution<float> dist(-10.0f, 10.0f);

    for (int i = 0; i < 10000; ++i) {
        Vec3 a = {dist(rng), dist(rng), dist(rng)};
        Vec3 b = {dist(rng), dist(rng), dist(rng)};
        if (len(a) < 0.001f || len(b) < 0.001f) continue;
        Vec3 c = cross(a, b);
        float dot_a = std::abs(dot(a, c));
        float dot_b = std::abs(dot(b, c));
        // Scale epsilon by magnitude
        float scale = len(a) * len(b);
        CHECK(dot_a < TEST_EPSILON * scale * 10.0f);
        CHECK(dot_b < TEST_EPSILON * scale * 10.0f);
    }
}

TEST_CASE("Property: rotation preserves length") {
    std::mt19937 rng(77);
    std::uniform_real_distribution<float> dist(-10.0f, 10.0f);
    std::uniform_real_distribution<float> angle_dist(0.0f, 6.28318f);

    for (int i = 0; i < 10000; ++i) {
        Vec3 v = {dist(rng), dist(rng), dist(rng)};
        Vec3 axis = norm({dist(rng), dist(rng), dist(rng)});
        if (len(axis) < 0.5f) continue;
        float angle = angle_dist(rng);
        Quat q = quat_from_axis_angle(axis, angle);
        Vec3 r = quat_rotate(q, v);
        CHECK_APPROX(len(r), len(v));
    }
}
