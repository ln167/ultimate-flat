# Optimizing the Graphics Pipeline with Compute

- **Author:** Graham Wihlidal
- **Year:** 2016
- **Venue:** GDC 2016 (Frostbite Engine / Electronic Arts)
- **URL:** https://www.wihlidal.com/projects/fb-gdc16/
- **Slides PDF:** https://ubm-twvideo01.s3.amazonaws.com/o1/vault/gdc2016/Presentations/Wihlidal_Graham_OptimizingTheGraphics.pdf

## Summary

This GDC presentation from Frostbite demonstrates using GPU compute shaders to cull geometry before it reaches the graphics pipeline, achieving throughput beyond the limits of fixed-function hardware. The talk covers per-triangle culling in compute (backface, frustum, small-triangle), GCN-specific optimizations, memory access patterns, and asynchronous compute for overlapping culling with rendering. The key insight is that compute-based triangle culling can reject geometry far more efficiently than the hardware rasterizer's fixed-function culling, especially for small triangles where rasterizer setup cost dominates.

## Relevance to Our Engine

Graham Wihlidal went on to become one of the three core Nanite developers at Epic. This presentation represents the Frostbite-era precursor to Nanite's GPU-driven culling pipeline. The per-triangle compute culling approach is directly applicable to our cluster-based rendering: after cluster-level culling, we can apply per-triangle culling within visible clusters using compute shaders. This is simpler to implement than Nanite's full software rasterizer and provides significant performance gains for terrain with many back-facing or sub-pixel triangles.
