# Surface Simplification Using Quadric Error Metrics

- **Authors:** Michael Garland, Paul S. Heckbert
- **Year:** 1997
- **Venue:** SIGGRAPH 1997 — Proceedings of the 24th Annual Conference on Computer Graphics and Interactive Techniques, pp. 209-216
- **URL:** https://www.cs.cmu.edu/~garland/quadrics/

## Summary

This seminal paper presents a mesh simplification algorithm based on iterative contraction of vertex pairs, guided by quadric error metrics (QEM). Each vertex accumulates a 4x4 symmetric matrix (quadric) representing the sum of squared distances to its original incident planes. When two vertices are contracted, their quadrics are summed, and the optimal placement of the merged vertex minimizes the resulting quadric error. The algorithm handles non-manifold surfaces and can join previously unconnected regions. It produces high-quality approximations rapidly, with error bounded by the accumulated quadric metric.

## Relevance to Our Engine

QEM is the standard mesh simplification algorithm used by virtually every LOD system, including Nanite (via meshoptimizer). Our cluster-based terrain LOD system will use QEM-based simplification to generate coarser cluster levels in the DAG hierarchy. When terrain is modified by quarrying, we need to re-simplify affected clusters — QEM is fast enough for this runtime re-simplification because it operates locally (only affected clusters need rebuilding). The meshoptimizer library provides a production-quality QEM implementation we can use directly.
