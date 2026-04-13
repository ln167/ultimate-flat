# Introduction to Turing Mesh Shaders

- **Authors:** Christoph Kubisch (NVIDIA)
- **Year:** 2018
- **Venue:** SIGGRAPH 2018 — NVIDIA Technical Blog / Turing Architecture Launch
- **URL:** https://developer.nvidia.com/blog/introduction-turing-mesh-shaders/

## Summary

This technical introduction describes NVIDIA's mesh shader pipeline, introduced with the Turing GPU architecture. Mesh shaders replace the traditional vertex/geometry shader pipeline with a two-stage compute-like model: task shaders (optional) perform coarse culling and dynamically generate work for mesh shaders, which cooperatively produce compact meshlets (recommended max 64 vertices, 126 primitives) directly on-chip for the rasterizer. The key benefits are higher scalability through dynamic work generation, reduced bandwidth via on-chip meshlet processing, and flexible topology handling. Task shaders enable early meshlet culling before any vertex processing occurs.

## Relevance to Our Engine

Mesh shaders are the modern GPU API for cluster-based rendering — they are essentially the hardware realization of the cluster rendering concept from the Ubisoft 2015 talk. For our engine, mesh shaders (via Vulkan or D3D12) provide the natural API for rendering terrain clusters: the task shader culls clusters against frustum/HZB, surviving clusters are dispatched to mesh shaders which fetch and transform vertices. However, SDL3 GPU API may not expose mesh shaders directly, so we may need to use the compute-based indirect-draw approach instead. Mesh shaders are the "ideal path" to target if/when SDL3 adds support or we add a native Vulkan backend.
