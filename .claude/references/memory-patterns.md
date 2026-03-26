# Memory Patterns — Ownership, Arenas, Pools, Lifetimes

Detailed memory management reference. For compact rules, see `.claude/rules/memory-rules.md`.

## Memory & Ownership Philosophy (Stage n -> n+1)

**Stage n (avoid):** per-object lifetimes, thousands of `new/delete`, pointer webs, "ownership" is a constant mental burden. This style often forces heavy RAII/smart-pointer usage and defensive error handling everywhere.

**Stage n+1 (default here):** grouped lifetimes + explicit domains. We allocate in arenas/pools owned by a subsystem (frame, world, level, resource manager) and refer to data by ID/handle/index. Ownership should be obvious in 99% of cases because the *domain* owns it, not an individual pointer.

**Rule of thumb:** If two things always die together, they should be allocated together (same domain).

## Smart Pointer Guidelines (C++)

Smart pointers are not "bad"; **misusing them to patch an architecture** is bad.

### Allowed / Recommended
Use RAII (including `std::unique_ptr` or custom wrappers) for **coarse OS/API resources** with clear single ownership:
- `SDL_Window`, file handles, mutexes, threads, sockets
- The `SolverWorkers` thread pool (owned by Simulation via unique_ptr)

These are low-count resources and RAII prevents leaks without creating pointer webs.

### Avoid by Default
Do NOT use smart pointers as the primary lifetime/ownership model for **game objects / components / voxels / bonds**. If you are writing lots of `make_unique`/`make_shared` for gameplay/state data, that's a smell: it usually means lifetimes should be grouped in a domain (arena/pool).

### `shared_ptr` is Almost Always a Smell in Engine/Gameplay Code
Reasons:
- hidden lifetime extension ("why is this still alive?")
- cycles (leaks unless `weak_ptr` is perfectly managed)
- refcount traffic + conceptual overhead

Prefer:
- domain ownership + handles/IDs
- explicit resource manager refcounts (non-atomic, frame-stable) if needed
- raw pointer/reference as **non-owning view** with a proven lifetime

## Lifetime Domains (Explicit)

Every allocation must belong to a domain:

| Domain | Scope | Freed When | Example |
|--------|-------|------------|---------|
| **per_frame** | scratch / transient | End of frame | Debug draw, temp queries |
| **per_world** | simulation state | World unload | VoxelGrid, SolverState, BondSystem arrays |
| **per_level** | level content | Level change | Scene configs, precomputed material tables |
| **persistent** | engine singletons | Shutdown | Asset manager |
| **gpu_resources** | textures, buffers | Resource manager | Handle-based |

**Rule:** No allocation without naming the domain that owns it. If the domain is unclear, the architecture is unclear.

## Failure Point Reduction (Reliability + Simplicity)

Grouped allocation reduces N failure points -> 1 failure point.

**Bad (N failure points):**
```cpp
Character* c = new Character;      // fail point 1
c->bones = new Bone[bone_count];   // fail point 2
c->meshes = new Mesh[mesh_count];  // fail point 3
// + complex cleanup on any failure
```

**Good (1 failure point):**
```cpp
size_t total = sizeof(Character) + bone_bytes + mesh_bytes;
void* block = arena.allocate(total);  // 1 failure point
if (!block) return nullptr;
// Parcel memory inside block - no further failures possible
```

## The "Paranoia" Anti-Pattern (Avoid)

Do not add defensive checks for failure cases that the architecture makes impossible.

If your architecture guarantees:
- frame arena allocation cannot fail in hot loop (capacity pre-sized)
- entity IDs are validated at creation boundaries
- `generate_bonds()` always produces valid cell indices

Then avoid sprinkling checks everywhere "just in case." Enforce invariants at boundaries and keep hot paths minimal.

## ZII (Zero-Is-Initialization) and Stubs

Default value must be valid:
- ID=0 is a valid "null object" handle (note: in MFD, entity_id=0 is invalid, cell index 0 is valid)
- all-zero structs represent an inert stub
- APIs return a stub instead of `nullptr` where practical

**Example:**
```cpp
Entity* get_entity(EntityID id) {
    if (id == 0 || id >= entities.size())
        return &stub_entity;  // All-zero stub, not null
    return &entities[id];
}
// Callers never check for null - stub works fine
```

### Guardrails
- Stubs are for **non-fatal** degradation (missing asset, budget exceeded).
- In debug builds: increment a counter and/or log once per call site.
- Never silently stub for corruption or security-critical invariants.

## Memory Allocation Patterns

### Frame Arena Allocator — For temporary data with frame lifetime:

```cpp
class ArenaAllocator {
    uint8_t* buffer;
    size_t capacity;
    size_t offset;

public:
    ArenaAllocator(size_t size)
        : buffer(new uint8_t[size]), capacity(size), offset(0) {}
    ~ArenaAllocator() { delete[] buffer; }

    template<typename T>
    T* allocate(size_t count = 1) {
        size_t bytes = sizeof(T) * count;
        size_t aligned_offset = (offset + alignof(T) - 1) & ~(alignof(T) - 1);
        if (aligned_offset + bytes > capacity) return nullptr;
        T* result = reinterpret_cast<T*>(buffer + aligned_offset);
        offset = aligned_offset + bytes;
        return result;
    }

    void reset() { offset = 0; }  // Instant deallocation
};

// Usage in game loop
ArenaAllocator frameArena(1024 * 1024);  // 1MB per frame
void process_frame() {
    float* temp = frameArena.allocate<float>(10000);
    // ... use temporary data ...
    frameArena.reset();  // All frame memory freed instantly
}
```

### Object Pool — For components with frequent add/remove:

```cpp
template<typename T>
class ObjectPool {
    std::vector<T> objects;
    std::vector<size_t> free_indices;

public:
    T* allocate() {
        if (free_indices.empty()) {
            objects.emplace_back();
            return &objects.back();
        }
        size_t index = free_indices.back();
        free_indices.pop_back();
        return &objects[index];
    }

    void deallocate(T* obj) {
        size_t index = static_cast<size_t>(obj - objects.data());
        free_indices.push_back(index);
    }
};
```

### Allocation Strategy Summary
- **Frame-temp data** -> Arena allocator
- **Components** -> Object pools or explicit SoA/AoS arrays
- **Persistent gameplay** -> Standard allocators (std::vector, etc.)
- **Avoid:** Frequent malloc/free in hot loops
- **Large arenas (>64KB):** Prefer VirtualAlloc/mmap over new/malloc to control page behavior, enable large pages, and avoid CRT metadata overhead.

## OS-Level Memory Behavior

### Page Faults
First touch of a 4K page triggers a page fault (~thousands of cycles: kernel transition, TLB fill, physical page allocation, zeroing). A 10MB allocation = 2,560 page faults on first use.

**Pre-touch allocated buffers sequentially (forward) during init** to amortize this cost. Windows pre-maps 16 pages at a time for forward-sequential writes but NOT for backward or random patterns. Forward-sequential first-touch is ~50% faster than backward.

### Large Pages (2MB)
For large allocations (solver arrays, bond data), VirtualAlloc with MEM_LARGE_PAGES uses 2MB physically-locked pages, eliminating per-page fault overhead entirely. Requires "Lock pages in memory" group policy — practical for development and servers.

### TLB Pressure
An x64 virtual address is a packed structure: four 9-bit page table indices + 12-bit page offset. Every access requires TLB lookup; TLB miss triggers a page table walk (~100s of cycles). Large working sets (>64MB) can thrash the TLB. Large pages (2MB) reduce TLB pressure by 512x per entry.

### Memory-Mapped Files
Despite theoretical advantages, memory-mapped files consistently underperform explicit VirtualAlloc+ReadFile due to page fault stall patterns (each unread page triggers a synchronous fault). Use explicit I/O for performance-critical loading.

### malloc Affects Subsequent Operations
Even when malloc itself is not timed, its page fault side effects slow subsequent operations (reads, solver steps) that touch the newly-mapped pages. Reuse buffers whenever possible.
