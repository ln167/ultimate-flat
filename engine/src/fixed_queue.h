#pragma once
#include <cstdint>

// Fixed-capacity circular queue - NO heap allocation after construction
template <typename T, uint32_t CAP> struct FixedQueue {
    T data[CAP];
    uint32_t head = 0;
    uint32_t tail = 0;
    uint32_t count = 0;

    bool push(const T& v) {
        if (count == CAP)
            return false;
        data[tail] = v;
        tail = (tail + 1) % CAP;
        ++count;
        return true;
    }

    bool pop(T* out) {
        if (count == 0)
            return false;
        *out = data[head];
        head = (head + 1) % CAP;
        --count;
        return true;
    }

    bool empty() const {
        return count == 0;
    }
    bool full() const {
        return count == CAP;
    }
    uint32_t size() const {
        return count;
    }

    void clear() {
        head = 0;
        tail = 0;
        count = 0;
    }
};
