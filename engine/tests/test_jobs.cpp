#include <doctest/doctest.h>
#include "jobs.h"
#include <atomic>
#include <thread>

static void increment_job(void* user) {
    auto* counter = static_cast<std::atomic<int>*>(user);
    counter->fetch_add(1);
}

TEST_CASE("Jobs init and shutdown") {
    Jobs jobs;
    jobs.init(2);
    CHECK(jobs.jobs_inflight() == 0);
    jobs.shutdown();
}

TEST_CASE("Jobs submit and complete") {
    Jobs jobs;
    jobs.init(2);

    std::atomic<int> counter{0};
    JobHandle h = jobs.submit(increment_job, &counter);
    CHECK(h != kInvalidJob);

    // Wait for completion
    jobs.help_until([&] { return jobs.jobs_inflight() == 0; });
    CHECK(counter.load() == 1);

    jobs.shutdown();
}

TEST_CASE("Jobs multiple submissions") {
    Jobs jobs;
    jobs.init(4);

    std::atomic<int> counter{0};
    constexpr int N = 100;

    for (int i = 0; i < N; ++i) {
        jobs.submit(increment_job, &counter);
    }

    jobs.help_until([&] { return counter.load() >= N; });
    CHECK(counter.load() == N);

    jobs.shutdown();
}

TEST_CASE("Jobs max_inflight limit") {
    Jobs jobs;
    jobs.init(1, 2); // max 2 inflight

    // Use a slow job to keep slots occupied
    static std::atomic<bool> gate{false};
    auto slow_job = [](void*) {
        while (!gate.load()) std::this_thread::yield();
    };

    gate = false;
    JobHandle h1 = jobs.submit(slow_job, nullptr);
    JobHandle h2 = jobs.submit(slow_job, nullptr);
    CHECK(h1 != kInvalidJob);
    CHECK(h2 != kInvalidJob);

    // Third should be rejected (2 inflight)
    JobHandle h3 = jobs.submit(slow_job, nullptr);
    CHECK(h3 == kInvalidJob);

    // Release the gate
    gate = true;
    jobs.help_until([&] { return jobs.jobs_inflight() == 0; });

    jobs.shutdown();
}

TEST_CASE("Jobs pop_completed") {
    Jobs jobs;
    jobs.init(2);

    std::atomic<int> counter{0};
    jobs.submit(increment_job, &counter);
    jobs.submit(increment_job, &counter);

    jobs.help_until([&] { return counter.load() >= 2; });

    JobHandle completed[4];
    int n = jobs.pop_completed(completed, 4);
    CHECK(n == 2);

    jobs.shutdown();
}

TEST_CASE("Jobs try_execute_one") {
    Jobs jobs;
    jobs.init(0); // zero worker threads — main thread only

    std::atomic<int> counter{0};
    jobs.submit(increment_job, &counter);

    CHECK(counter.load() == 0); // not executed yet
    bool ran = jobs.try_execute_one();
    CHECK(ran);
    CHECK(counter.load() == 1);

    jobs.shutdown();
}

TEST_CASE("Jobs unlimited inflight") {
    Jobs jobs;
    jobs.init(2, 0); // 0 = unlimited

    std::atomic<int> counter{0};
    for (int i = 0; i < 50; ++i) {
        JobHandle h = jobs.submit(increment_job, &counter);
        CHECK(h != kInvalidJob);
    }

    jobs.help_until([&] { return counter.load() >= 50; });
    CHECK(counter.load() == 50);

    jobs.shutdown();
}
