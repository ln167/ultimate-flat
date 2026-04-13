# A Fast and High Quality Multilevel Scheme for Partitioning Irregular Graphs

- **Authors:** George Karypis, Vipin Kumar
- **Year:** 1998
- **Venue:** SIAM Journal on Scientific Computing, 20(1):359-392 / Journal of Parallel and Distributed Computing, 48(1):96-129
- **URL (METIS software):** http://glaros.dtc.umn.edu/gkhome/metis/metis/overview

## Summary

This paper presents the METIS multilevel graph partitioning algorithm, which operates in three phases: coarsening (collapsing vertices/edges to reduce graph size), initial partitioning (partitioning the coarsened graph), and refinement (uncoarsening while improving partition quality). METIS produces high-quality partitions of irregular graphs with minimal edge cuts, balancing partition sizes while preserving topological locality. The algorithm is extremely fast — orders of magnitude faster than spectral methods — and has become the de facto standard for graph partitioning in scientific computing and mesh processing.

## Relevance to Our Engine

Nanite uses METIS for partitioning meshes into clusters. Given a triangle mesh represented as a graph (vertices = triangles, edges = shared triangle edges), METIS partitions it into groups of ~128 triangles with minimal boundary edges between clusters. This is the first step in building the cluster DAG. For our implementation, METIS (or meshoptimizer's built-in clusterizer, which uses a similar approach) is how we will decompose terrain meshes into clusters. The partition quality directly affects rendering performance — fewer boundary edges means less overdraw and simpler LOD stitching.
