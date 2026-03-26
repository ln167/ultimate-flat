#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

// Thread pool for parallel XPBD solver.
// Uses mutex + condition_variable for dispatch (reliable, no spin-lock issues).
// Slightly higher latency than spin-wait but guaranteed correct on all platforms.
struct SolverWorkers {
    using WorkFn = void(*)(void* context, uint32_t start, uint32_t end);

    ~SolverWorkers() { shutdown(); }
    void init(int num_threads);
    void shutdown();
    int thread_count() const { return num_threads_; }

    // Dispatch fn(context, start, end) across all threads for range [0, count).
    // Blocks until all threads finish. Main thread also processes its chunk.
    void dispatch(WorkFn fn, void* context, uint32_t count);

private:
    void worker_loop(int thread_id);

    // Work description (protected by mutex)
    WorkFn work_fn_ = nullptr;
    void* work_ctx_ = nullptr;
    uint32_t work_count_ = 0;
    uint32_t work_gen_ = 0;  // incremented each dispatch

    std::mutex mtx_;
    std::condition_variable cv_work_;   // workers wait on this for new work
    std::condition_variable cv_done_;   // main waits on this for completion

    int done_count_ = 0;
    bool quit_ = false;
    int num_threads_ = 1;
    std::vector<std::thread> threads_;
};
