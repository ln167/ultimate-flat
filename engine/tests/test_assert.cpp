#define ENGINE_ASSERT_TEST_MODE
#include "engine_assert.h"
#include <doctest/doctest.h>

TEST_CASE("ENGINE_ASSERT fires on false") {
    CHECK_THROWS_AS(ENGINE_ASSERT(false), engine_assert_error);
}

TEST_CASE("ENGINE_ASSERT passes on true") {
    CHECK_NOTHROW(ENGINE_ASSERT(true));
}

TEST_CASE("ENGINE_ASSERT expression is stringified") {
    try {
        ENGINE_ASSERT(1 == 2);
        FAIL("should have thrown");
    } catch (const engine_assert_error& e) {
        // Verify the expression is in the error message
        std::string msg = e.what();
        CHECK(msg.find("1 == 2") != std::string::npos);
    }
}

TEST_CASE("ENGINE_VERIFY always evaluates") {
    int x = 0;
    CHECK_THROWS_AS(ENGINE_VERIFY(((x = 42), false)), engine_assert_error);
    CHECK(x == 42); // expression was evaluated even though it failed
}

TEST_CASE("ENGINE_VERIFY passes on true") {
    int x = 0;
    CHECK_NOTHROW(ENGINE_VERIFY(((x = 42), true)));
    CHECK(x == 42);
}
