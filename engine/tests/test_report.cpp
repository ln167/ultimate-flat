#include <doctest/doctest.h>
#include "test_report.h"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

TEST_CASE("RunningStats basic") {
    RunningStats stats;
    stats.reset();

    stats.record(10.0f);
    stats.record(15.0f);
    stats.record(20.0f);

    CHECK(stats.total_frames == 3);
    CHECK(stats.min_frame_ms == doctest::Approx(10.0f));
    CHECK(stats.max_frame_ms == doctest::Approx(20.0f));
    CHECK(stats.avg() == doctest::Approx(15.0f));
}

TEST_CASE("RunningStats hitches") {
    RunningStats stats;
    stats.reset();
    stats.hitch_threshold_ms = 20.0f;
    stats.severe_threshold_ms = 50.0f;

    stats.record(10.0f);
    stats.record(25.0f); // hitch
    stats.record(60.0f); // severe hitch (also counts as hitch)

    CHECK(stats.hitches == 2);
    CHECK(stats.severe_hitches == 1);
}

TEST_CASE("RunningStats P99 approximation") {
    RunningStats stats;
    stats.reset();

    // 90 frames at 10ms, 9 frames at 20ms, 1 frame at 50ms
    for (int i = 0; i < 90; ++i) stats.record(10.0f);
    for (int i = 0; i < 9; ++i) stats.record(20.0f);
    stats.record(50.0f);

    float p99 = stats.p99();
    // P99 = 99th percentile of 100 frames = 99th sorted value
    // The 99th value is 20ms (one of the 9 frames at 20ms)
    // The 100th is 50ms. P99 should land in the 20ms bin.
    CHECK(p99 >= 19.0f);
    CHECK(p99 <= 21.0f);
}

TEST_CASE("TestReport record_frame") {
    TestReport report;
    report.reset();

    for (int i = 0; i < 100; ++i) {
        FrameSample s;
        s.frame_ms = 16.0f + (i % 3) * 0.1f;
        s.update_ms = 10.0f;
        s.render_ms = 6.0f;
        report.record_frame(s);
    }

    CHECK(report.frame_stats.total_frames == 100);
    CHECK(report.frame_log.size() == 100);
}

TEST_CASE("TestReport ring buffer caps at MAX_SAMPLES") {
    TestReport report;
    report.reset();

    for (size_t i = 0; i < TestReport::MAX_SAMPLES + 500; ++i) {
        FrameSample s;
        s.frame_ms = 16.0f;
        report.record_frame(s);
    }

    CHECK(report.frame_log.size() == TestReport::MAX_SAMPLES);
    // But running stats cover all frames
    CHECK(report.frame_stats.total_frames == (int) (TestReport::MAX_SAMPLES + 500));
}

TEST_CASE("TestReport named counters") {
    TestReport report;
    report.reset();

    report.add_counter("dig_time_ms", 1.0);
    report.add_counter("dig_time_ms", 2.0);
    report.add_counter("dig_time_ms", 3.0);
    report.add_counter("raycast_us", 5.0);

    const NamedCounter* dig = report.get_counter("dig_time_ms");
    REQUIRE(dig != nullptr);
    CHECK(dig->count == 3);
    CHECK(dig->total == doctest::Approx(6.0));
    CHECK(dig->avg() == doctest::Approx(2.0));

    const NamedCounter* ray = report.get_counter("raycast_us");
    REQUIRE(ray != nullptr);
    CHECK(ray->count == 1);

    CHECK(report.get_counter("nonexistent") == nullptr);
}

TEST_CASE("TestReport write_json") {
    TestReport report;
    report.reset();

    for (int i = 0; i < 10; ++i) {
        FrameSample s;
        s.frame_ms = 16.0f;
        s.update_ms = 10.0f;
        s.render_ms = 6.0f;
        s.custom_int[0] = i;
        report.record_frame(s);
    }
    report.add_counter("test_counter", 42.0);

    const char* path = "test_report_output.json";
    report.write_json(path, "test_script.txt");

    // Verify file exists and contains expected content
    std::ifstream f(path);
    REQUIRE(f.is_open());
    std::stringstream ss;
    ss << f.rdbuf();
    std::string json = ss.str();

    CHECK(json.find("\"version\": 1") != std::string::npos);
    CHECK(json.find("\"total_frames\": 10") != std::string::npos);
    CHECK(json.find("\"test_counter\"") != std::string::npos);
    CHECK(json.find("\"script\": \"test_script.txt\"") != std::string::npos);
    CHECK(json.find("\"git_hash\"") != std::string::npos);

    // Cleanup
    std::remove(path);
}
