# Virtual Geometry Images

- **Author:** Brian Karis
- **Year:** 2009
- **Venue:** Blog post (Graphic Rants)
- **URL:** http://graphicrants.blogspot.com/2009/01/virtual-geometry-images.html

## Summary

This blog post describes the conceptual seed of what would become Nanite over a decade later. Karis proposes extending virtual textures to include geometry images — storing vertex positions as texture data, then tessellating fixed-size grids of quads from that data. When geometry and texture resolution are matched, vertex density equals pixel density, allowing all pixel work to move to the vertex shader and bypassing GPU quad-processing inefficiencies with tiny triangles. The post acknowledges limitations: poor handling of foliage/fences, complex UV parametrization tooling, and vertex texture fetch latency on console hardware of that era.

## Relevance to Our Engine

This represents the "geometry as texture" philosophy that eventually evolved into Nanite. The core insight — that virtual texturing principles can apply to geometry, not just color/normals — is relevant to how we think about terrain streaming. However, Nanite ultimately abandoned the geometry-image approach in favor of cluster DAGs, which are what we should implement. The blog post is useful historical context, not a design reference.
