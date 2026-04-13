# Journey to Nanite

- **Authors:** Brian Karis
- **Year:** 2022
- **Venue:** High-Performance Graphics 2022 (HPG) — Keynote
- **URL:** https://www.highperformancegraphics.org/slides22/Journey_to_Nanite.pdf

## Summary

This keynote traces the decade-long research path that led to Nanite, from Brian Karis's 2009 blog posts on Virtual Geometry Images through to the shipped UE5 system. It covers the dead ends, pivots, and key breakthroughs — including the shift from geometry-image-based approaches to cluster-based DAG hierarchies, the realization that software rasterization was necessary for small triangles, and the engineering challenges of making the system production-ready. The talk provides valuable insight into which approaches were tried and abandoned, and why the final architecture converged on the cluster DAG with GPU-driven culling.

## Relevance to Our Engine

Essential reading for understanding what NOT to do. The presentation documents failed approaches (geometry images, pure hardware rasterization, traditional LOD chains) and explains why the cluster DAG approach won. For our simplified implementation, this helps us understand which corners can be cut (full DAG compression, streaming from disk) and which are fundamental (cluster-based LOD, GPU culling, software rasterization for small triangles).
