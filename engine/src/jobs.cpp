#include "jobs.h"
#include "profiler.h"
#include <algorithm>
#include <chrono>

void Jobs::init(int num_threads, int max_inflight) {
    PROFILE_SCOPE("Jobs::init");

    m_shutdown = false;
    m_next_id = 1;
    m_inflight = 0;
    m_completed_total = 0;
    m_max_inflight = max_inflight;

    // Create worker threads
    m_workers.reserve(num_threads);
    for (int i = 0; i < num_threads; ++i) {
        m_workers.emplace_back(&Jobs::worker_thread, this);
    }
}

void Jobs::shutdown() {
    PROFILE_SCOPE("Jobs::shutdown");

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_shutdown = true;
    }
    m_cv.notify_all();

    for (auto& t : m_workers) {
        if (t.joinable()) {
            t.join();
        }
    }
    m_workers.clear();

    // Clear queues
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        while (!m_pending.empty())
            m_pending.pop();
        m_completed.clear();
    }
}

JobHandle Jobs::submit(JobFn fn, void* user) {
    PROFILE_SCOPE("Jobs::submit");

    // Check budget (0 = unlimited)
    if (m_max_inflight > 0 && m_inflight.load() >= m_max_inflight) {
        return kInvalidJob;
    }

    JobEntry entry;
    entry.fn = fn;
    entry.user = user;
    entry.id = m_next_id.fetch_add(1);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pending.push(entry);
    }

    m_inflight.fetch_add(1);
    m_cv.notify_one();

    return {entry.id};
}

bool Jobs::is_done(JobHandle h) const {
    PROFILE_SCOPE("Jobs::is_done");

    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& c : m_completed) {
        if (c.handle.id == h.id)
            return true;
    }
    return false;
}

int Jobs::pop_completed(JobHandle* out, int max_out) {
    PROFILE_SCOPE("Jobs::pop_completed");

    std::lock_guard<std::mutex> lock(m_mutex);

    int count = std::min((int) m_completed.size(), max_out);
    for (int i = 0; i < count; ++i) {
        out[i] = m_completed.back().handle;
        m_completed.pop_back();
    }
    return count;
}

uint32_t Jobs::pop_completed_payloads(CompletedPayload* out, uint32_t max_out) {
    PROFILE_SCOPE("Jobs::pop_completed_payloads");

    std::lock_guard<std::mutex> lock(m_mutex);

    uint32_t count = std::min((uint32_t) m_completed.size(), max_out);
    for (uint32_t i = 0; i < count; ++i) {
        out[i].user = m_completed.back().user;
        m_completed.pop_back();
    }
    return count;
}

void Jobs::worker_thread() {
    while (true) {
        JobEntry entry;

        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_shutdown || !m_pending.empty(); });

            if (m_shutdown && m_pending.empty()) {
                return;
            }

            entry = m_pending.front();
            m_pending.pop();
        }

        // Execute the job
        {
            PROFILE_SCOPE("JobExecution");
            entry.fn(entry.user);
        }

        // Mark completed (store both handle and payload pointer)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_completed.push_back({{entry.id}, entry.user});
        }

        m_inflight.fetch_sub(1);
        m_completed_total.fetch_add(1);
    }
}

bool Jobs::try_execute_one() {
    PROFILE_SCOPE("Jobs::try_execute_one");

    JobEntry entry;

    // Try to pop a job (non-blocking)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_pending.empty()) {
            return false;
        }
        entry = m_pending.front();
        m_pending.pop();
    }

    // Execute the job on calling thread
    {
        PROFILE_SCOPE("MainThreadJobExecution");
        entry.fn(entry.user);
    }

    // Mark completed
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_completed.push_back({{entry.id}, entry.user});
    }

    m_inflight.fetch_sub(1);
    m_completed_total.fetch_add(1);

    return true;
}

int Jobs::pump_main_thread(double budget_ms) {
    PROFILE_SCOPE("Jobs::pump_main_thread");

    auto start = std::chrono::high_resolution_clock::now();
    double budget_ns = budget_ms * 1'000'000.0;

    int jobs_executed = 0;

    while (true) {
        auto now = std::chrono::high_resolution_clock::now();
        double elapsed_ns = std::chrono::duration<double, std::nano>(now - start).count();
        if (elapsed_ns >= budget_ns) {
            break;
        }

        if (!try_execute_one()) {
            break;
        }

        ++jobs_executed;
    }

    return jobs_executed;
}
