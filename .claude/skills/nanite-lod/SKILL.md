# Nanite-Style Virtual Geometry LOD

Use when: working on LOD, terrain rendering, large-scale world rendering, mesh simplification, cluster-based rendering, rendering mountains/cliffs at distance, or anything involving the world-layer terrain mesh pipeline.

---

## What Nanite Does

Nanite (Unreal Engine 5) is a virtual geometry system that renders arbitrarily complex meshes — billions of input triangles — at real-time framerates by only processing and rasterizing the triangles that are actually visible at the current resolution. It achieves this through:

1. **Cluster-based mesh decomposition** — meshes are pre-split into clusters of ~128 triangles
2. **DAG-based LOD hierarchy** — clusters are organized in a directed acyclic graph where parent clusters are simplified versions of their children
3. **GPU-driven per-cluster culling** — frustum culling, occlusion culling (via hierarchical Z-buffer), and LOD selection all happen on the GPU in compute shaders
4. **Dual rasterization** — hardware rasterizer for large triangles, compute-based software rasterizer for small/sub-pixel triangles (>90% of triangles use software path)
5. **Visibility buffer** — renders to a minimal buffer (cluster ID + triangle ID + depth per pixel), deferring all material evaluation to a screen-space pass
6. **Streaming from disk** — only visible clusters are loaded into GPU memory

The result: artists author at full fidelity, the system automatically shows the right detail everywhere, with zero pop-in and zero manual LOD authoring.

---

## Key Concepts in Detail

### Cluster Hierarchy

A mesh is partitioned into **clusters of ~128 triangles** (384 vertices) using graph partitioning (METIS or similar). Cluster size is chosen to fill GPU wavefronts efficiently (multiples of 32/64 threads).

Clusters are the **fundamental unit** of:
- Culling (per-cluster frustum/occlusion test)
- LOD selection (per-cluster screen-space error threshold)
- Streaming (clusters loaded/evicted individually)
- Rasterization dispatch (one compute group per cluster for software raster)

### DAG-Based LOD

The LOD hierarchy is NOT a traditional discrete LOD chain. It is a **directed acyclic graph**:

1. Start with leaf clusters (full detail)
2. **Group** adjacent clusters (typically 4 clusters per group)
3. **Simplify** the merged group using QEM (quadric error metrics), keeping boundary vertices locked to prevent cracks
4. **Split** the simplified result back into new clusters of ~128 triangles
5. Repeat until a single root cluster remains

This produces a DAG where each cluster has a **screen-space error bound**. At runtime, the GPU traverses the DAG and for each cluster decides: "is this cluster's error acceptable at the current resolution, or do I need its children?" This gives **continuous LOD** — no discrete transitions, no pop-in.

**Critical detail: Group-Decimate-Split.** Nanite groups 2+ clusters, decimates the interior (NOT the group boundary), then re-splits. This prevents boundary vertex density from accumulating up the hierarchy. Without this, boundary vertices pile up and simplification quality degrades at coarse LOD levels.

### GPU-Driven Culling Pipeline

All culling runs as **GPU compute shaders** with no CPU involvement per-cluster:

1. **Instance culling** — frustum + HZB test per mesh instance
2. **Persistent culling** — fixed compute threads process a work queue of clusters from visible instances
3. **Cluster LOD selection** — for each cluster, compute screen-space projected error; if error < threshold, render this cluster; if error > threshold, request children
4. **Cluster culling** — frustum + HZB per surviving cluster
5. **Output** — surviving clusters are appended to either the hardware-raster or software-raster draw list via atomic append

The **hierarchical Z-buffer (HZB)** is built from the previous frame's depth, reprojected to the current camera. A two-pass approach handles newly revealed geometry: first pass uses the reprojected HZB, second pass re-tests clusters that were occluded against the updated HZB.

### Software Rasterization

For clusters where triangle edges are <32 pixels on screen, Nanite dispatches a **compute shader software rasterizer** instead of the hardware rasterizer:

- 128 threads per workgroup, one thread per triangle
- Each thread rasterizes its triangle by iterating over covered pixels
- Writes to the visibility buffer via 64-bit atomics (depth test + write in one operation)
- ~3x faster than hardware rasterizer for small triangles (avoids 2x2 quad inefficiency)

Hardware rasterizer is still used for clusters with large triangles (close to camera).

### Visibility Buffer

The render target is a **visibility buffer**, not a G-buffer:

- **Per pixel:** 64-bit value = 25-bit visible cluster index + 7-bit triangle ID + 32-bit depth
- Written atomically (depth test + store in one 64-bit atomic)
- **Deferred material pass:** full-screen shader reads visibility buffer, reconstructs triangle vertices from cluster data, computes barycentrics, evaluates material (textures, PBR, triplanar, etc.)

Benefits: minimal geometry-pass bandwidth, natural support for dual rasterization paths, decouples geometry complexity from material complexity.

### Streaming

Only clusters whose LOD level is selected AND that are potentially visible are resident in GPU memory. Clusters are loaded from disk on demand and evicted under memory pressure. The DAG hierarchy enables graceful degradation — if a cluster is not yet loaded, its parent (coarser LOD) is used instead.

---

## How This Applies to OUR Engine

### What Needs Nanite-Style LOD

**World-layer terrain meshes** — mountains, cliffs, quarry faces, the persistent landscape. These are large-scale meshes (hundreds of thousands to millions of triangles) that must be rendered at varying distances from the RTS/iso camera. Without cluster-based LOD, the GPU wastes enormous fill rate on sub-pixel triangles at distance.

### What Does NOT Need Nanite-Style LOD

**Voxel-layer interaction meshes** — the 3-6m^3 chunks being actively quarried. These are small, local, and always near-camera. Standard greedy meshing + direct rendering is sufficient. No LOD hierarchy needed.

**Fragment-layer debris** — individual broken pieces. These are small rigid bodies. Instanced rendering with simple distance-based LOD (or just always render) is fine.

### The Hard Problem: Modifiable Terrain

Nanite assumes static meshes — the DAG is built offline and never changes. Our terrain is **modifiable** (quarrying removes material, changes the mesh). This means:

1. **The LOD hierarchy must be rebuildable at runtime** for modified regions
2. **Only the affected clusters** should be rebuilt, not the entire terrain
3. **Rebuilding must be fast enough** to not cause frame hitches

#### Our Approach: Simplified Cluster LOD with Runtime Rebuild

We implement a **simplified version** of Nanite's architecture:

- **Cluster decomposition** — partition terrain meshes into ~128-triangle clusters (same as Nanite)
- **2-3 LOD levels** — not a full DAG, just 2-3 levels of cluster simplification (leaf = full detail, level 1 = 2x simplified, level 2 = 4x simplified). This is cheaper to build and rebuild.
- **GPU-driven cluster culling** — frustum + HZB culling per cluster (same as Nanite)
- **LOD selection by screen-space error** — per-cluster, same as Nanite
- **No software rasterizer initially** — use hardware rasterization with compute-based per-triangle culling (Wihlidal 2016 approach). Add software raster later if profiling shows it is needed.
- **No streaming initially** — keep all terrain clusters in GPU memory. Add streaming later for very large worlds.

When terrain is modified:
1. Identify affected clusters (overlapping the modified region)
2. Re-mesh the affected area from the world description
3. Re-partition into clusters
4. Re-simplify to generate coarser LOD levels (QEM, via meshoptimizer)
5. Upload new clusters to GPU, replace old ones
6. Stitch boundaries with neighboring unmodified clusters

This should take <10ms for a typical quarry modification (a few dozen affected clusters).

---

## Implementation Priority

### Phase 1: Cluster-Based Terrain Rendering (implement first)
- Partition terrain mesh into clusters using meshoptimizer
- GPU-driven frustum culling per cluster (compute shader)
- Indirect draw dispatch for surviving clusters
- Visibility buffer output
- Deferred material evaluation with triplanar texturing

### Phase 2: LOD Hierarchy
- Build 2-3 LOD levels using QEM simplification per cluster group
- Per-cluster screen-space error metric
- LOD selection in the GPU culling pass
- Boundary locking to prevent cracks between LOD levels

### Phase 3: Occlusion Culling
- HZB construction from previous frame
- Two-pass culling (reprojected HZB, then updated HZB)
- Especially important for quarry interiors (walls occlude distant terrain)

### Phase 4: Terrain Modification Pipeline
- Runtime cluster rebuild for modified regions
- Incremental re-simplification
- Boundary stitching with unmodified neighbors
- Budget: <10ms per modification event

### Phase 5: Advanced (if profiling demands it)
- Software rasterizer for sub-pixel clusters
- Streaming for very large worlds
- Full DAG hierarchy (more than 3 levels)
- Compressed cluster storage

---

## Key Libraries

- **meshoptimizer** (Arseny Kapoulkine) — mesh simplification (QEM), meshlet/cluster generation, vertex cache optimization. The `clusterlod.h` header implements Nanite-style DAG construction directly. MIT license. https://github.com/zeux/meshoptimizer
- **METIS** (Karypis, Kumar) — graph partitioning for cluster decomposition. Alternative to meshoptimizer's built-in clusterizer. Apache 2.0 license. http://glaros.dtc.umn.edu/gkhome/metis/metis/overview

---

## Paper References

All summaries in `papers/` directory:

| Paper | File | Key Contribution |
|---|---|---|
| Nanite SIGGRAPH 2021 (Karis et al.) | `nanite_siggraph_2021.md` | Primary reference — full Nanite pipeline |
| Journey to Nanite HPG 2022 (Karis) | `journey_to_nanite_hpg_2022.md` | Development history, what not to do |
| Virtual Geometry Images (Karis 2009) | `virtual_geometry_images_karis_2009.md` | Conceptual seed of Nanite |
| Geometry Images (Gu et al. 2002) | `geometry_images_gu_2002.md` | Geometry as 2D arrays |
| GPU-Driven Rendering (Haar, Aaltonen 2015) | `gpu_driven_rendering_siggraph_2015.md` | Cluster rendering + GPU culling |
| Graphics Pipeline Compute (Wihlidal 2016) | `graphics_pipeline_compute_wihlidal_2016.md` | Per-triangle compute culling |
| Mesh Shaders (Kubisch 2018) | `mesh_shaders_nvidia_2018.md` | Hardware meshlet pipeline |
| Visibility Buffer (Burns, Hunt 2013) | `visibility_buffer_burns_2013.md` | Minimal deferred shading buffer |
| QEM Simplification (Garland, Heckbert 1997) | `quadric_error_metrics_garland_1997.md` | Mesh simplification algorithm |
| Batched Multi Triangulation (Cignoni et al. 2005) | `batched_multi_triangulation_cignoni_2005.md` | DAG of mesh patches — Nanite's ancestor |
| Quick-VDR (Yoon et al. 2004) | `quick_vdr_yoon_2004.md` | Clustered hierarchy of progressive meshes |
| METIS (Karypis, Kumar 1998) | `metis_graph_partitioning_karypis_1998.md` | Graph partitioning for clustering |

---

## Common Pitfalls

1. **Do NOT render terrain as voxel cubes at distance.** Voxels are for the interaction layer only. Terrain at distance is a mesh with cluster-based LOD.
2. **Do NOT use discrete LOD with visible pop-in.** The whole point of cluster-based LOD is seamless transitions — individual clusters transition independently, so there is no whole-mesh pop.
3. **Do NOT simplify cluster boundaries.** Lock boundary vertices during QEM simplification to prevent cracks. Only interior vertices are simplified.
4. **Do NOT rebuild the entire LOD hierarchy when terrain is modified.** Only rebuild affected clusters and their ancestors in the hierarchy.
5. **Do NOT start with the software rasterizer.** Get cluster culling + hardware rasterization working first. Software raster is an optimization for sub-pixel triangles, not a prerequisite.
6. **Do NOT use mesh shaders as the only path.** SDL3 GPU API may not support them. Implement the compute-culling + indirect-draw path first, which works everywhere.
