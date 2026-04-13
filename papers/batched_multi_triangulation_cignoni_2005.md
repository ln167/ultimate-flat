# Batched Multi Triangulation

- **Authors:** Paolo Cignoni, Fabio Ganovelli, Enrico Gobbetti, Fabio Marton, Federico Ponchio, Roberto Scopigno
- **Year:** 2005
- **Venue:** IEEE Visualization 2005, pp. 207-214
- **URL:** https://vcg.isti.cnr.it/Publications/2005/CGGMPS05/BatchedMT_Vis05.pdf

## Summary

This paper redesigns the Multi Triangulation (MT) framework for GPU-friendly rendering of massive meshes. The classic MT arranges mesh fragments at different resolutions in a Directed Acyclic Graph (DAG) encoding dependencies between fragments, but its per-triangle granularity makes DAG traversal costs dominate rendering costs on modern GPUs. The key contribution is moving granularity from individual triangles to precomputed, optimized triangle patches (batches). The paper introduces V-partitions for building well-conditioned DAGs, an out-of-core processing pipeline for huge meshes, and a multithreaded rendering engine. This enables interactive view-dependent rendering of models with hundreds of millions of triangles.

## Relevance to Our Engine

This is arguably the most direct academic ancestor of Nanite's architecture. The core ideas — DAG of mesh patches (clusters) at different LOD levels, GPU-friendly batch granularity, out-of-core streaming — map directly to Nanite's cluster DAG. The V-partition concept for building crack-free DAGs is relevant to our terrain LOD: when we simplify clusters, we need to maintain watertight boundaries between clusters at different LOD levels. The "batched" approach (rendering entire optimized patches rather than individual triangles) is exactly how our cluster-based renderer should work.
