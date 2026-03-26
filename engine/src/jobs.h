#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

using JobFn = void (*)(void* user);

struct JobHandle {
    uint32_t id;
};
constexpr JobHandle kInvalidJob = {0xFFFFFFFF};

inline bool operator==(JobHandle a, JobHandle b) {
    return a.id == b.id;
}
inline bool operator!=(JobHandle a, JobHandle b) {
    return a.id != b.id;
}

// Minimal thread pool for v0
// No DAG/work-stealing - chunk states ARE the dependency system
struct Jobs {
    // max_inflight: hard cap on concurrent jobs (0 = unlimited)
    void init(int num_threads, int max_inflight = 0);
    void shutdown();

    // Submit a job, returns handle for tracking
    // Returns kInvalidJob if max_inflight limit reached
    JobHandle submit(JobFn fn, void* user);

    // Check if specific job is done
    bool is_done(JobHandle h) const;

    // Pop completed job IDs for main thread integration
    // Returns number of jobs popped
    int pop_completed(JobHandle* out, int max_out);

    // Pop completed job payloads (for World<Backend> template)
    // Returns payload pointers, not handles
    struct CompletedPayload {
        void* user;
    };
    uint32_t pop_completed_payloads(CompletedPayload* out, uint32_t max_out);

    // Stats for debug
    int jobs_inflight() const {
        return m_inflight.load();
    }
    int jobs_completed_total() const {
        return m_completed_total.load();
    }

    // -------------------------------------------------------------------------
    // Main Thread Helpers (reduce idle bubbles)
    // -------------------------------------------------------------------------

    // Try to execute one pending job on the calling thread.
    // Returns true if a job was executed, false if queue was empty.
    bool try_execute_one();

    // Execute jobs until predicate returns true.
    // Template to avoid std::function allocation.
    template <typename Pred> void help_until(Pred&& predicate) {
        while (!predicate()) {
            if (!try_execute_one()) {
                std::this_thread::yield();
            }
        }
    }

    // Execute jobs for up to budget_ms milliseconds.
    // Returns number of jobs executed.
    int pump_main_thread(double budget_ms);

  private:
    struct JobEntry {
        JobFn fn;
        void* user;
        uint32_t id;
    };

    struct CompletedEntry {
        JobHandle handle;
        void* user; // Payload pointer
    };

    void worker_thread();

    std::vector<std::thread> m_workers;
    std::queue<JobEntry> m_pending;
    std::vector<CompletedEntry> m_completed;

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;

    int m_max_inflight = 0; // 0 = unlimited

    // Cache line padding to prevent false sharing between threads.
    static constexpr size_t CACHE_LINE_SIZE = 64;

    alignas(CACHE_LINE_SIZE) std::atomic<uint32_t> m_next_id{1};
    alignas(CACHE_LINE_SIZE) std::atomic<int> m_inflight{0};
    alignas(CACHE_LINE_SIZE) std::atomic<int> m_completed_total{0};
    alignas(CACHE_LINE_SIZE) std::atomic<bool> m_shutdown{false};
};
