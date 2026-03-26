#include <doctest/doctest.h>
#include "fixed_queue.h"

TEST_CASE("FixedQueue basic push/pop") {
    FixedQueue<int, 4> q;
    CHECK(q.empty());
    CHECK(q.size() == 0);

    CHECK(q.push(10));
    CHECK(q.push(20));
    CHECK(q.size() == 2);

    int val;
    CHECK(q.pop(&val));
    CHECK(val == 10);
    CHECK(q.pop(&val));
    CHECK(val == 20);
    CHECK(q.empty());
}

TEST_CASE("FixedQueue full") {
    FixedQueue<int, 3> q;
    CHECK(q.push(1));
    CHECK(q.push(2));
    CHECK(q.push(3));
    CHECK(q.full());
    CHECK_FALSE(q.push(4)); // should fail
}

TEST_CASE("FixedQueue pop empty") {
    FixedQueue<int, 4> q;
    int val;
    CHECK_FALSE(q.pop(&val));
}

TEST_CASE("FixedQueue wrap-around power-of-2") {
    FixedQueue<int, 4> q;
    // Fill and drain to advance head/tail
    for (int round = 0; round < 3; ++round) {
        for (int i = 0; i < 4; ++i) CHECK(q.push(round * 10 + i));
        CHECK(q.full());
        int val;
        for (int i = 0; i < 4; ++i) {
            CHECK(q.pop(&val));
            CHECK(val == round * 10 + i);
        }
        CHECK(q.empty());
    }
}

TEST_CASE("FixedQueue wrap-around non-power-of-2") {
    // Catches bitwise-AND optimization bugs
    FixedQueue<int, 7> q;
    for (int round = 0; round < 5; ++round) {
        for (int i = 0; i < 7; ++i) CHECK(q.push(round * 100 + i));
        CHECK(q.full());
        int val;
        for (int i = 0; i < 7; ++i) {
            CHECK(q.pop(&val));
            CHECK(val == round * 100 + i);
        }
        CHECK(q.empty());
    }
}

TEST_CASE("FixedQueue clear") {
    FixedQueue<int, 4> q;
    q.push(1);
    q.push(2);
    q.clear();
    CHECK(q.empty());
    CHECK(q.size() == 0);
    // Should work normally after clear
    CHECK(q.push(3));
    int val;
    CHECK(q.pop(&val));
    CHECK(val == 3);
}
