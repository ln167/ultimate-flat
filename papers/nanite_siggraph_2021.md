# A Deep Dive into Nanite Virtualized Geometry

- **Authors:** Brian Karis, Rune Stubbe, Graham Wihlidal
- **Year:** 2021
- **Venue:** SIGGRAPH 2021 — Advances in Real-Time Rendering in Games course
- **URL:** https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf

## Summary

This is the definitive 155-page presentation on Nanite, Unreal Engine 5's virtual geometry system that enables rendering of trillion-triangle scenes at real-time framerates. It covers the complete pipeline from mesh import through to final shaded pixels: how the cluster-based data structure is built (groups of ~128 triangles organized in a DAG), how geometry is streamed from disk, decompressed, GPU-culled at both instance and cluster granularity using a hierarchical Z-buffer, and rasterized using a dual-path approach (hardware rasterization for large triangles, compute-based software rasterization for small triangles). The presentation also details the visibility buffer design (64-bit atomic per pixel encoding cluster ID, triangle ID, and depth) which enables fully deferred material evaluation.

## Relevance to Our Engine

This is the primary reference for terrain LOD rendering. Our world layer needs Nanite-style cluster-based LOD to render realistic-scale mountains and cliffs from RTS/iso distance. Key takeaways: the cluster hierarchy (DAG) enables seamless continuous LOD without pop-in; the software rasterizer is critical for performance with sub-pixel triangles; the visibility buffer decouples geometry from shading. Our challenge is that terrain is modifiable (quarrying), so we need the ability to rebuild portions of the LOD hierarchy at runtime, which Nanite does not natively support.
