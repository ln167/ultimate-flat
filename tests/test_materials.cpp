#include <doctest/doctest.h>
#include "mfd/materials.h"

TEST_CASE("material table has expected material count") {
    CHECK(MAT_COUNT == 7);
}

TEST_CASE("air has zero density and stiffness") {
    auto air = get_material(MAT_AIR);
    CHECK(air.density == 0.0f);
    CHECK(air.stiffness == 0.0f);
}

TEST_CASE("stone is denser and stiffer than wood") {
    auto stone = get_material(MAT_STONE);
    auto wood = get_material(MAT_WOOD);
    CHECK(stone.density > wood.density);
    CHECK(stone.stiffness > wood.stiffness);
    CHECK(stone.yield_strength > wood.yield_strength);
}

TEST_CASE("material densities are physically plausible") {
    auto stone = get_material(MAT_STONE);
    CHECK(stone.density > 2000.0f);
    CHECK(stone.density < 3000.0f);
    auto wood = get_material(MAT_WOOD);
    CHECK(wood.density > 400.0f);
    CHECK(wood.density < 800.0f);
}
