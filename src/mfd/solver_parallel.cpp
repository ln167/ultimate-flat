#include "mfd/solver_parallel.h"
#include <algorithm>

void SolverWorkers::init(int num_threads) {
    shutdown();
    num_threads_ = std::max(1, num_threads);
    if (num_threads_ <= 1) return;

    {
        std::lock_guard<std::mutex> lock(mtx_);
        quit_ = false;
        work_gen_ = 0;
        done_count_ = 0;
    }

    threads_.reserve(num_threads_ - 1);
    for (int t = 1; t < num_threads_; t++) {
        threads_.emplace_back(&SolverWorkers::worker_loop, this, t);
    }
}

void SolverWorkers::shutdown() {
    if (threads_.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        quit_ = true;
    }
    cv_work_.notify_all();
    for (auto& t : threads_) {
        if (t.joinable()) t.join();
    }
    threads_.clear();
    num_threads_ = 1;
}

void SolverWorkers::dispatch(WorkFn fn, void* context, uint32_t count) {
    if (count == 0) return;

    if (num_threads_ <= 1 || count < 32) {
        fn(context, 0, count);
        return;
    }

    uint32_t gen;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        work_fn_ = fn;
        work_ctx_ = context;
        work_count_ = count;
        work_gen_++;
        gen = work_gen_;
        done_count_ = 0;
    }
    cv_work_.notify_all();

    // Main thread processes chunk 0
    uint32_t nt = static_cast<uint32_t>(num_threads_);
    uint32_t chunk = (count + nt - 1) / nt;
    uint32_t main_end = std::min(chunk, count);
    fn(context, 0, main_end);

    // Wait for all workers to finish
    {
        std::unique_lock<std::mutex> lock(mtx_);
        cv_done_.wait(lock, [&] { return done_count_ >= num_threads_ - 1; });
    }
}

void SolverWorkers::worker_loop(int thread_id) {
    uint32_t last_gen = 0;

    while (true) {
        WorkFn fn;
        void* ctx;
        uint32_t count;

        // Wait for new work
        {
            std::unique_lock<std::mutex> lock(mtx_);
            cv_work_.wait(lock, [&] { return quit_ || work_gen_ != last_gen; });
            if (quit_) return;
            last_gen = work_gen_;
            fn = work_fn_;
            ctx = work_ctx_;
            count = work_count_;
        }

        // Process this thread's chunk
        uint32_t nt = static_cast<uint32_t>(num_threads_);
        uint32_t chunk = (count + nt - 1) / nt;
        uint32_t start = static_cast<uint32_t>(thread_id) * chunk;
        uint32_t end = std::min(start + chunk, count);
        if (start < end) {
            fn(ctx, start, end);
        }

        // Signal completion
        {
            std::lock_guard<std::mutex> lock(mtx_);
            done_count_++;
        }
        cv_done_.notify_one();
    }
}
