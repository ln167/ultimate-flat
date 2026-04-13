# Quick-VDR: Out-of-Core View-Dependent Rendering of Gigantic Models

- **Authors:** Sung-Eui Yoon, Brian Salomon, Russell Gayle, Dinesh Manocha
- **Year:** 2004 (conference), 2005 (journal)
- **Venue:** IEEE Visualization 2004 / IEEE Transactions on Visualization and Computer Graphics, Vol. 11, No. 4, pp. 369-382
- **URL:** https://gamma.cs.unc.edu/QVDR/

## Summary

Quick-VDR combines view-dependent simplification, occlusion culling, and out-of-core rendering for interactive display of gigantic models (hundreds of millions of triangles). The model is represented as a Clustered Hierarchy of Progressive Meshes (CHPM): cluster decomposition provides coarse-grained selective refinement, while progressive meshes within each cluster enable fine-grained local refinement. Novel cluster dependencies in the preprocessing stage generate crack-free simplifications at runtime. The system demonstrated 13-25 FPS rendering of a 372-million-triangle, 9.6 GB scanned model with only 600 MB memory.

## Relevance to Our Engine

The CHPM concept — clusters as the coarse LOD unit, with per-cluster refinement — is a direct predecessor to Nanite's cluster hierarchy. The crack-free inter-cluster dependency system addresses the same boundary stitching problem we face. For our modifiable terrain, the "cluster hierarchy with per-cluster progressive meshes" model is attractive because modifying terrain only requires rebuilding the progressive mesh within affected clusters, not the entire hierarchy. The out-of-core streaming approach is also relevant for our large world maps.
