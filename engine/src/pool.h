#pragma once
#include <cstdint>

// Fixed-capacity object pool - NO heap allocation after construction
// Uses free stack for O(1) alloc/free
template <typename T, uint32_t CAP> struct Pool {
    T items[CAP];
    uint32_t free_stack[CAP];
    uint32_t top = 0; // Points to next available slot in free_stack

    void init() {
        top = CAP;
        // Initialize free stack with all indices (reverse order for LIFO)
        for (uint32_t i = 0; i < CAP; i++) {
            free_stack[i] = CAP - 1 - i;
        }
    }

    // Allocate item from pool, returns nullptr if pool exhausted
    T* alloc() {
        if (top == 0)
            return nullptr;
        uint32_t idx = free_stack[--top];
        return &items[idx];
    }

    // Return item to pool
    void free(T* p) {
        uint32_t idx = (uint32_t) (p - &items[0]);
        free_stack[top++] = idx;
    }

    // Check if pool is empty (no items available)
    bool empty() const {
        return top == 0;
    }

    // Check if pool is full (all items returned)
    bool full() const {
        return top == CAP;
    }

    // Number of items currently allocated
    uint32_t allocated() const {
        return CAP - top;
    }

    // Number of items available
    uint32_t available() const {
        return top;
    }
};
