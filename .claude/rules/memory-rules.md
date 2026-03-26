---
paths: ["src/**"]
---

# Memory Rules

## Ownership: Domain-Based, Not Pointer-Based
Every allocation belongs to a domain. If the domain is unclear, the architecture is unclear.

| Domain | Freed When | Example |
|--------|------------|---------|
| per_frame | End of frame | Debug draw, temp queries |
| per_world | World unload | VoxelGrid + BondSystem arrays |
| per_level | Level change | Scene configs, precomputed data |
| persistent | Shutdown | Asset manager |
| gpu_resources | Resource manager | Handle-based textures/buffers |

## Smart Pointer Policy
- **Allowed:** `unique_ptr` for coarse OS/API resources (SDL_Window, file handles, mutexes)
- **Avoid:** Smart pointers for game objects/components/voxels — use domain ownership + handles/IDs
- **`shared_ptr` is almost always a smell** in engine code — hidden lifetime, refcount traffic, cycles

## ZII (Zero-Is-Initialization)
- ID=0 is a valid "null object" handle
- All-zero structs are inert stubs
- Return stubs instead of nullptr where practical

## Detailed Reference
Full implementations (arena allocator, object pool, failure reduction): `.claude/references/memory-patterns.md`
