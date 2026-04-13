# The Visibility Buffer: A Cache-Friendly Approach to Deferred Shading

- **Authors:** Christopher A. Burns, Warren A. Hunt
- **Year:** 2013
- **Venue:** Journal of Computer Graphics Techniques (JCGT), Vol. 2, No. 2, pp. 55-69
- **URL:** https://jcgt.org/published/0002/02/04/paper.pdf

## Summary

This paper proposes replacing the traditional G-buffer in deferred shading with a minimal visibility buffer that stores only a triangle index and instance ID per sample (4-8 bytes per pixel, versus 20+ bytes for a typical G-buffer). The deferred shading pass then loads only the visible triangle's vertex data and performs full material evaluation, dramatically reducing bandwidth for the geometry pass. This compact representation is especially beneficial at high resolutions and with MSAA, where G-buffer bandwidth becomes prohibitive. The key insight is that storing "what triangle is visible" is far cheaper than storing "what that triangle looks like."

## Relevance to Our Engine

Nanite uses a visibility buffer (64-bit: 25-bit cluster ID, 7-bit triangle ID, 32-bit depth) as its core rendering target, and this paper is the foundational reference. For our terrain renderer, a visibility buffer approach decouples geometry rendering from material shading, which is powerful because: (1) our triplanar texturing is expensive and should only run on visible pixels, (2) it naturally supports the dual software/hardware rasterization paths, and (3) it simplifies the integration between terrain meshes and voxel meshes — both write to the same visibility buffer, and material evaluation is unified in the deferred pass.
