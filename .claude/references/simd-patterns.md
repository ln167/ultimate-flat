# SIMD Patterns — SSE4, AVX2, Highway, and Alignment

Detailed SIMD reference for this project.
For when to use SIMD in the optimization order, see `.claude/rules/performance-philosophy.md`.

## SIMD in This Project

**SSE4 is the minimum SIMD level** for the solver (4 floats per instruction). AVX2 is available for compute-heavy kernels via explicit intrinsics (8 floats). Neither is set via compiler flags — SIMD is used explicitly where beneficial.

**Key insight:** Use SoA layout for SIMD — separate arrays for each component give perfect cache utilization. AoS Vec3 arrays have stride/alignment issues that break SIMD.

```cpp
#include <immintrin.h>

// SoA layout — required for SIMD
// Project example: SolverState has px[], py[], pz[] (not Vec3 pos[])
struct PhysicsSoA {
    float* pos_x;  // Separate arrays
    float* pos_y;
    float* pos_z;
    size_t count;
};

// SSE4: Process 4 entities at once
void update_positions_sse4(PhysicsSoA* p, float dt) {
    const __m128 dt_vec = _mm_set1_ps(dt);
    const size_t simd_count = p->count & ~3;  // Round down to multiple of 4

    for (size_t i = 0; i < simd_count; i += 4) {
        __m128 px = _mm_loadu_ps(&p->pos_x[i]);
        __m128 vx = _mm_loadu_ps(&p->vel_x[i]);
        px = _mm_add_ps(px, _mm_mul_ps(vx, dt_vec));
        _mm_storeu_ps(&p->pos_x[i], px);
        // Repeat for y, z...
    }
    // Scalar tail
    for (size_t i = simd_count; i < p->count; ++i)
        p->pos_x[i] += p->vel_x[i] * dt;
}

// AVX2: Process 8 entities at once (wider alternative)
void update_positions_avx2(PhysicsSoA* p, float dt) {
    const __m256 dt_vec = _mm256_set1_ps(dt);
    const size_t simd_count = p->count & ~7;

    for (size_t i = 0; i < simd_count; i += 8) {
        __m256 px = _mm256_loadu_ps(&p->pos_x[i]);
        __m256 vx = _mm256_loadu_ps(&p->vel_x[i]);
        px = _mm256_add_ps(px, _mm256_mul_ps(vx, dt_vec));
        _mm256_storeu_ps(&p->pos_x[i], px);
    }
    // Scalar tail...
}
```

**When to use SIMD:**
- Batch processing many items (100+)
- Same operation on all elements (update, transform, constraint solve)
- Data in SoA layout
- Best-case approaches SIMD width scaling, but memory/cache effects usually cap real gains

**When NOT to use SIMD:**
- Branching logic differs per entity
- Data is not contiguous
- Small datasets (<16 elements)

## Multiple SIMD Accumulators (Critical!)

A single SIMD accumulator has the SAME dependency chain problem as scalar code. Use 2-4 SIMD accumulators for full throughput:

```cpp
// BAD: Single SIMD accumulator — dependency chain limits to ~3x over scalar
__m128 sum = _mm_setzero_ps();
for (size_t i = 0; i < count; i += 4)
    sum = _mm_add_ps(sum, _mm_loadu_ps(&data[i]));  // each add waits for previous

// GOOD: Quad SIMD accumulators — ~6-8x over scalar
__m128 s0 = _mm_setzero_ps(), s1 = _mm_setzero_ps();
__m128 s2 = _mm_setzero_ps(), s3 = _mm_setzero_ps();
for (size_t i = 0; i < count; i += 16) {
    s0 = _mm_add_ps(s0, _mm_loadu_ps(&data[i+0]));  // all 4 independent
    s1 = _mm_add_ps(s1, _mm_loadu_ps(&data[i+4]));
    s2 = _mm_add_ps(s2, _mm_loadu_ps(&data[i+8]));
    s3 = _mm_add_ps(s3, _mm_loadu_ps(&data[i+12]));
}
__m128 total = _mm_add_ps(_mm_add_ps(s0, s1), _mm_add_ps(s2, s3));
```

## Narrower Lane Widths for More Parallelism

When data precision allows, use narrower SIMD lanes:
- AVX2 with 32-bit float: 8 lanes
- AVX2 with 16-bit integer: 16 lanes
- AVX2 with 8-bit integer: 32 lanes

The VoxelCell data (uint8_t material, uint8_t damage) is a candidate for 32-wide operations for bulk queries like "find all cells with damage > threshold."

## Casey-Correct SIMD Workflow

1. Start with scalar code + correct data layout (SoA)
2. Profile to find hot loops
3. If compiler doesn't auto-vectorize, use Highway (portable) or intrinsics
4. Drop to raw intrinsics only if Highway can't express it AND measurable gain is proven

## Portable SIMD with Google Highway

**Project Policy:** Prefer Highway for explicit SIMD kernels when portability matters. Drop to raw intrinsics when profiling proves it's necessary.

**What Highway does:**
- Write SIMD code ONCE using portable intrinsics
- Supports 27 SIMD targets: SSE2 -> AVX-512, ARM NEON -> SVE2
- Production tested (Chrome, JPEG XL)

**ScalableTag approach (adapts to SIMD width automatically):**
```cpp
#include "hwy/highway.h"

namespace hn = hwy::HWY_NAMESPACE;

void MyKernel(float* HWY_RESTRICT out, const float* HWY_RESTRICT in, size_t n) {
    const hn::ScalableTag<float> d;
    const size_t N = hn::Lanes(d);  // 4 on SSE, 8 on AVX2

    size_t i = 0;
    for (; i + N <= n; i += N) {
        const auto v = hn::Load(d, in + i);
        hn::Store(hn::Mul(v, hn::Set(d, 2.0f)), d, out + i);
    }
    for (; i < n; ++i)
        out[i] = in[i] * 2.0f;
}
```

## SIMD Alignment Requirements

**Critical Rule:** Only use aligned loads when you can prove the pointer meets required alignment; otherwise use unaligned loads. Misaligned aligned-loads crash.

### Alignment Requirements Table

| Instruction | Required Alignment | Crash Behavior | Safe Alternative |
|-------------|-------------------|----------------|------------------|
| `_mm_load_ps` (SSE) | **16 bytes** | Faults if misaligned | `_mm_loadu_ps` |
| `_mm_store_ps` (SSE) | **16 bytes** | Faults if misaligned | `_mm_storeu_ps` |
| `_mm256_load_ps` (AVX2) | **32 bytes** | Faults if misaligned | `_mm256_loadu_ps` |
| `_mm256_store_ps` (AVX2) | **32 bytes** | Faults if misaligned | `_mm256_storeu_ps` |

### Performance: Aligned vs Unaligned Loads

**Modern CPUs (Haswell 2013+):**
- Unaligned load (same cache line): Usually minimal penalty
- Unaligned load (cross cache line): Moderate penalty (~2-4 cycles)
- Unaligned load (cross page boundary): Severe penalty (avoid)

**Conclusion:** `_mm_loadu_ps` / `_mm256_loadu_ps` within a cache line has minimal penalty. Default to unaligned loads.

### Allocation Methods & Alignment Guarantees

| Method | Guaranteed Alignment (x64 Windows) | Use Case |
|--------|----------------------------------|----------|
| `malloc` / `new` | At least 16 on x64 (often) | Do not assume 32-byte |
| `_aligned_malloc(size, N)` | **N bytes** (power of 2) | AVX2 (32-byte) |
| `std::vector<T>` | `alignof(T)` (allocator dependent) | Dynamic arrays |
| `alignas(N) T var;` | **N bytes** | Stack variables, struct members |

**Warning:** `std::vector<float>` does not guarantee 16-byte or 32-byte alignment. Use unaligned loads, or provide an aligned allocator.

### How to Allocate Aligned Memory

```cpp
// Method 1: _aligned_malloc (Windows)
float* data = (float*)_aligned_malloc(size * sizeof(float), 32);
_aligned_free(data);  // MUST use _aligned_free!

// Method 2: C++17 over-aligned types
struct alignas(32) AVXData { float values[8]; };
AVXData* data = new AVXData;
delete data;

// Method 3: Stack
alignas(16) float data[1024];  // SSE-aligned

// Method 4: Cross-platform
static inline void* alloc_aligned(size_t size, size_t alignment) {
#ifdef _WIN32
    return _aligned_malloc(size, alignment);
#else
    size = (size + alignment - 1) & ~(alignment - 1);
    return std::aligned_alloc(alignment, size);
#endif
}
```

### Runtime Alignment Checking
```cpp
bool is_aligned(const void* ptr, size_t alignment) {
    return (reinterpret_cast<uintptr_t>(ptr) & (alignment - 1)) == 0;
}

#define ASSERT_ALIGNED(ptr, alignment) \
    assert((reinterpret_cast<uintptr_t>(ptr) & ((alignment) - 1)) == 0)
```

## Default Strategy for This Project

```cpp
// RECOMMENDED: Use unaligned loads by default (safe + fast on modern CPUs)
__m128 data = _mm_loadu_ps(ptr);      // SSE4: always safe, minimal penalty
__m256 data = _mm256_loadu_ps(ptr);   // AVX2: always safe, minimal penalty

// Use aligned loads only when profiler shows bottleneck AND you guarantee alignment
```
