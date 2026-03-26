#pragma once
#include <doctest/doctest.h>
#include "game_math.h"
#include <cmath>

constexpr float TEST_EPSILON = 0.001f;

#define CHECK_APPROX(a, b) CHECK(std::abs((a) - (b)) < TEST_EPSILON)

#define CHECK_VEC3_APPROX(a, b)                                                                    \
    do {                                                                                           \
        CHECK(std::abs((a).x - (b).x) < TEST_EPSILON);                                            \
        CHECK(std::abs((a).y - (b).y) < TEST_EPSILON);                                            \
        CHECK(std::abs((a).z - (b).z) < TEST_EPSILON);                                            \
    } while (0)
