#include <doctest/doctest.h>
#include "pool.h"

struct TestItem {
    int value = 0;
};

TEST_CASE("Pool init") {
    Pool<TestItem, 4> pool;
    pool.init();
    CHECK(pool.full());
    CHECK_FALSE(pool.empty());
    CHECK(pool.available() == 4);
    CHECK(pool.allocated() == 0);
}

TEST_CASE("Pool alloc and free") {
    Pool<TestItem, 4> pool;
    pool.init();

    TestItem* a = pool.alloc();
    REQUIRE(a != nullptr);
    a->value = 42;
    CHECK(pool.allocated() == 1);
    CHECK(pool.available() == 3);

    pool.free(a);
    CHECK(pool.allocated() == 0);
    CHECK(pool.available() == 4);
}

TEST_CASE("Pool reuse after free") {
    Pool<TestItem, 4> pool;
    pool.init();

    TestItem* a = pool.alloc();
    pool.free(a);
    TestItem* b = pool.alloc();
    // LIFO: should get same slot back
    CHECK(b == a);
}

TEST_CASE("Pool exhaust") {
    Pool<TestItem, 4> pool;
    pool.init();

    TestItem* items[4];
    for (int i = 0; i < 4; ++i) {
        items[i] = pool.alloc();
        REQUIRE(items[i] != nullptr);
    }
    CHECK(pool.empty());
    CHECK(pool.allocated() == 4);

    // Next alloc should fail
    TestItem* overflow = pool.alloc();
    CHECK(overflow == nullptr);

    // Free all
    for (int i = 0; i < 4; ++i) {
        pool.free(items[i]);
    }
    CHECK(pool.full());
}

TEST_CASE("Pool all items distinct") {
    Pool<TestItem, 8> pool;
    pool.init();

    TestItem* items[8];
    for (int i = 0; i < 8; ++i) {
        items[i] = pool.alloc();
        items[i]->value = i;
    }

    // All pointers should be distinct
    for (int i = 0; i < 8; ++i) {
        for (int j = i + 1; j < 8; ++j) {
            CHECK(items[i] != items[j]);
        }
    }

    // All values should be intact
    for (int i = 0; i < 8; ++i) {
        CHECK(items[i]->value == i);
    }

    for (int i = 0; i < 8; ++i) pool.free(items[i]);
}
