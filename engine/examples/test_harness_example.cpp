// Minimal "game" that exercises the engine test pipeline without any real game code.
// Proves: TestReport, JSON output, frame timing, named counters, script commands.
//
// Usage:
//   test_harness_example --test example_test.txt --test-output results/
//   test_harness_example                          (runs 100 frames, prints report)

#include "engine_assert.h"
#include "game_math.h"
#include "log.h"
#include "test_report.h"
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// Simple script commands for this example
struct ExampleCommand {
    enum Type { NONE, WAIT, LOG, SET_COUNTER, QUIT };
    Type type = NONE;
    int frames = 0;
    std::string counter_name;
    double counter_value = 0.0;
};

static std::vector<ExampleCommand> load_script(const char* path) {
    std::vector<ExampleCommand> cmds;
    std::ifstream file(path);
    if (!file.is_open()) {
        LOG_ERROR("Failed to open test script: {}", path);
        return cmds;
    }

    std::string line;
    while (std::getline(file, line)) {
        size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos || line[start] == '#') continue;

        std::istringstream iss(line);
        std::string cmd;
        iss >> cmd;

        ExampleCommand c;
        if (cmd == "wait") {
            c.type = ExampleCommand::WAIT;
            iss >> c.frames;
        } else if (cmd == "log") {
            c.type = ExampleCommand::LOG;
        } else if (cmd == "set") {
            c.type = ExampleCommand::SET_COUNTER;
            iss >> c.counter_name >> c.counter_value;
        } else if (cmd == "quit") {
            c.type = ExampleCommand::QUIT;
        }

        if (c.type != ExampleCommand::NONE)
            cmds.push_back(c);
    }
    return cmds;
}

int main(int argc, char* argv[]) {
    // Parse args
    const char* script_path = nullptr;
    const char* output_dir = nullptr;
    const char* log_file = nullptr;
    int default_frames = 100;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--test") == 0 && i + 1 < argc) script_path = argv[++i];
        else if (strcmp(argv[i], "--test-output") == 0 && i + 1 < argc) output_dir = argv[++i];
        else if (strcmp(argv[i], "--log-file") == 0 && i + 1 < argc) log_file = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) default_frames = atoi(argv[++i]);
    }

    log_init(log_file);
    LOG_INFO("test_harness_example starting");

    // Load script if provided
    std::vector<ExampleCommand> commands;
    if (script_path) {
        commands = load_script(script_path);
        LOG_INFO("Loaded {} commands from {}", commands.size(), script_path);
    }

    TestReport report;
    report.reset();

    bool running = true;
    size_t cmd_index = 0;
    int wait_frames = 0;

    auto simulate_frame = [](float target_ms) {
        // Simulate a frame that takes approximately target_ms
        auto start = std::chrono::high_resolution_clock::now();
        auto target = std::chrono::microseconds((int)(target_ms * 1000));
        while (std::chrono::high_resolution_clock::now() - start < target) {
            // busy wait (simulates real work)
        }
    };

    int frame = 0;
    while (running) {
        auto frame_start = std::chrono::high_resolution_clock::now();

        // Simulate update (8ms) + render (8ms) = ~16ms frame
        float update_ms = 8.0f + (frame % 5) * 0.1f; // slight variation
        float render_ms = 7.5f + (frame % 3) * 0.2f;
        simulate_frame(update_ms + render_ms);

        auto frame_end = std::chrono::high_resolution_clock::now();
        float frame_ms = std::chrono::duration<float, std::milli>(frame_end - frame_start).count();

        FrameSample sample;
        sample.frame_ms = frame_ms;
        sample.update_ms = update_ms;
        sample.render_ms = render_ms;
        sample.custom_int[0] = frame;
        report.record_frame(sample);

        // Process script commands
        if (!commands.empty()) {
            if (wait_frames > 0) {
                wait_frames--;
            } else if (cmd_index < commands.size()) {
                auto& cmd = commands[cmd_index++];
                switch (cmd.type) {
                case ExampleCommand::WAIT:
                    wait_frames = cmd.frames - 1;
                    break;
                case ExampleCommand::LOG:
                    LOG_INFO("Frame {}: avg={:.2f}ms p99={:.2f}ms",
                             frame, report.frame_stats.avg(), report.frame_stats.p99());
                    break;
                case ExampleCommand::SET_COUNTER:
                    report.add_counter(cmd.counter_name.c_str(), cmd.counter_value);
                    LOG_INFO("Counter '{}' += {:.2f}", cmd.counter_name, cmd.counter_value);
                    break;
                case ExampleCommand::QUIT:
                    running = false;
                    break;
                default:
                    break;
                }
            } else {
                // All commands processed
                running = false;
            }
        } else {
            // No script: run for default_frames
            if (frame >= default_frames) running = false;
        }

        frame++;
    }

    // Print summary
    LOG_INFO("========================================");
    LOG_INFO("TEST REPORT");
    LOG_INFO("========================================");
    LOG_INFO("Frames: {}", report.frame_stats.total_frames);
    LOG_INFO("Avg:    {:.2f} ms ({:.1f} FPS)", report.frame_stats.avg(),
             1000.0f / report.frame_stats.avg());
    LOG_INFO("P99:    {:.2f} ms", report.frame_stats.p99());
    LOG_INFO("Min:    {:.2f} ms", report.frame_stats.min_frame_ms);
    LOG_INFO("Max:    {:.2f} ms", report.frame_stats.max_frame_ms);
    LOG_INFO("Hitches: {} (>20ms), {} severe (>50ms)",
             report.frame_stats.hitches, report.frame_stats.severe_hitches);

    for (const auto& c : report.counters) {
        LOG_INFO("Counter '{}': count={}, avg={:.3f}", c.name, c.count, c.avg());
    }
    LOG_INFO("========================================");

    // Write JSON report
    if (output_dir) {
        std::string json_path = std::string(output_dir) + "/report.json";
        report.write_json(json_path.c_str(), script_path);
        LOG_INFO("JSON report written to {}", json_path);
    }

    return 0;
}
