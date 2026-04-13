# GPU-Driven Rendering Pipelines

- **Authors:** Ulrich Haar, Sebastian Aaltonen
- **Year:** 2015
- **Venue:** SIGGRAPH 2015 — Advances in Real-Time Rendering in Games course
- **URL:** https://advances.realtimerendering.com/s2015/aaltonenhaar_siggraph2015_combined_final_footer_220dpi.pdf

## Summary

This presentation from Ubisoft introduced the concept of GPU-driven rendering pipelines, demonstrated on Assassin's Creed Unity. The key innovation is mesh cluster rendering: meshes are split into clusters of 64-vertex strips, vertices are fetched manually in the vertex shader from a shared buffer, and GPU culling outputs cluster lists and indirect draw call arguments. This eliminates CPU-side per-object draw call submission, enabling the GPU to determine sub-object visibility without CPU/GPU roundtrips. The approach achieved 10x more objects/instances and 1-2 orders of magnitude fewer draw calls compared to previous AC titles, with 20-40% of triangles culled via backface and cluster-bounds tests.

## Relevance to Our Engine

This is a direct architectural ancestor of Nanite and a key reference for our implementation. The cluster concept (fixed-size groups of triangles as the fundamental unit of culling and rendering) is exactly what we need. The GPU-driven indirect dispatch model is how our terrain renderer should work: build cluster visibility on the GPU, emit indirect draw calls, never touch the CPU per-cluster. We should implement this pattern first (before tackling the full DAG LOD hierarchy) as it provides immediate performance wins.
