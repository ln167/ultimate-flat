# Geometry Images

- **Authors:** Xianfeng Gu, Steven Gortler, Hugues Hoppe
- **Year:** 2002
- **Venue:** SIGGRAPH 2002 — ACM Transactions on Graphics, 21(3)
- **URL:** https://hhoppe.com/proj/gim/

## Summary

This foundational paper proposes remeshing arbitrary surfaces onto completely regular structures called geometry images, which capture geometry as simple 2D arrays of quantized points. Surface signals (normals, colors) are stored in parallel 2D arrays using the same implicit parametrization, eliminating the need for explicit texture coordinates. The mesh is cut along edge paths and parametrized onto a square, allowing standard image compression (wavelet-based coders) to be applied directly to geometry data. This enables GPU-friendly regular-grid processing of arbitrary meshes.

## Relevance to Our Engine

This is the academic foundation for the "geometry as image" concept that Karis explored in 2009 and that eventually influenced Nanite's development. While Nanite moved away from geometry images toward cluster DAGs, the core principle — treating geometry as streamable, compressible 2D data — informed the thinking. For terrain specifically, geometry images work well (regular heightfield grids), which is relevant to our world-layer terrain representation. Not directly implementable, but important conceptual background.
