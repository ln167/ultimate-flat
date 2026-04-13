# Voxel Rendering Research (2026-03-26)

## Teardown Rendering (Gold Standard for Voxel Aesthetics)

- OpenGL 3.3, ZERO triangles — everything is ray-marched through volumetric voxel data
- Each object = "3D sprite" (volumetric texture, 1 byte/voxel, indexed color palette)
- Objects rasterized as bounding boxes, fragment shader ray-marches via DDA
- MIP maps at half/quarter res skip 2x2x2 and 4x4x4 empty blocks (dense octree)
- G-buffer: albedo, normals, material props, emissive, velocity, depth (5 RTs + Z)
- Volumetric shadow map: 1-bit 3D texture (1752x100x1500)
- Stochastic area lights with spatiotemporal denoising
- AO: 2 hemisphere samples ray-traced through voxel world
- Normal buffer blur: softens blocky edges cheaply
- TAA + bloom for temporal smoothing

## What Makes Rocks Look Real at RTS Distance

At typical RTS camera (viewing 100m x 100m on 1920x1080):
- 1 pixel ≈ 5-10cm world space
- 10cm voxel = 1-2 pixels, 5cm voxel = sub-pixel
- Individual voxel edges INVISIBLE at this distance

**What matters (ranked by impact):**
1. **Ambient Occlusion** — #1 factor. Gives depth/shape to surfaces and crevices. ~100 lines in mesher.
2. **Shadows** — directional shadow map. Defines shape more than any other cue at distance.
3. **Color variation** — per-voxel or per-fragment noise. Prevents "plastic" look. 5% hue/value shift.
4. **Silhouette shape** — varied fragment sizes + random rotation = natural outlines.

**What does NOT matter at RTS distance:**
- Normal maps, PBR detail, roughness variation (sub-pixel, invisible)
- Smooth SDF meshing (blocky is fine at this scale with good AO)
- Global illumination / path tracing (invisible at zoom)

## Exterior vs Interior Surfaces (Fracture Visual Fidelity)

Real rocks have two completely different surface appearances:

**Exterior (weathered):** Dark patina, smooth, rounded edges, color variation from millennia of erosion/UV/weather. Water-adjacent surfaces are extra smooth and polished. This is the "that's a rock" look.

**Interior (fresh fracture):** Light, crystalline, rough grain, sharp edges. The raw material color — gray for granite, tan for sandstone, layered for shale. Visually plain compared to exterior.

**Why this matters for the game:** When dynamite splits a boulder into 10 pieces, the OUTSIDE faces of each piece must keep their original weathered texture exactly as they looked before the explosion. The NEW faces (where the rock split) show the plain interior. This contrast is what makes fracture visually satisfying and realistic.

**Implementation:** Triplanar projection with two texture sets, blended per-face by an `exposure` vertex attribute (0 = fresh interior, 1 = weathered exterior). The mesher tags faces during extraction based on whether the adjacent air cell existed before fracture. No UVs needed — triplanar works on any geometry including fresh fracture faces.

**Material-specific interiors:** Stone = light gray crystalline, shale = flat dark with striations, sandstone = tan granular, copper ore = greenish with metallic flecks. All share a "plain" baseline tinted by material_id.

## Instanced Rendering Performance

| Approach | Instance Count @ 60fps | Draw Calls |
|----------|----------------------|------------|
| Individual draw calls | ~1,500 | N |
| GPU Instancing | 100K-500K | 1 per batch |
| DrawInstancedIndirect | 1M+ | 1 |
| Multi-Draw Indirect | 1M+ | 1 |
| Mesh Shaders | 1M+ | 1 dispatch |

**Sub-pixel triangle penalty**: 40-80x slower due to 2x2 quad rasterization waste.
Solution: render sub-pixel fragments as colored points instead of cubes.

## GPU-Driven Rendering Architecture (For Our Engine)

```
Frame:
  1. CPU: Update fragment positions from physics
  2. Compute pass: Frustum cull + screen-size classify
     - Big fragments (>= 8px) → instance buffer → DrawInstancedIndirect
     - Small fragments (< 8px) → point buffer → DrawIndirect as points
  3. Draw pass 1: Instanced cubes (single draw call)
  4. Draw pass 2: Colored points (single draw call)
```

Total: 2 draw calls. 10K fragments < 0.5ms GPU. 40K fragments < 1ms GPU.

## Fragment Lifecycle Rendering

```
INTACT ROCKS → Pre-meshed with greedy meshing + baked AO. Standard static mesh.
ACTIVE FRAGMENTS → Instanced cubes with per-instance position/rotation/color.
SETTLED DEBRIS → Promote to chunked greedy mesh when velocity=0. Bake AO into mesh.
```

## Our Scale vs Industry

| | Our Game | Teardown | UE5 Nanite |
|-|----------|----------|------------|
| Fragment count | 10K-40K | ~millions (voxel world) | billions (static geo) |
| Dynamic | Yes (fracture) | Yes (destruction) | No (static only) |
| Camera distance | RTS (far) | FPS (close) | Any |
| Rendering needs | Instancing + AO + shadows | Ray-marching | Virtual geometry |

Nanite is IRRELEVANT — designed for static geometry. Runtime mesh generation not supported.
DOTS rendering advantage is batching draw calls — custom engine with instanced indirect already beats it.

## Sources
- Teardown Frame Teardown (acko.net)
- Teardown Breakdown (juandiegomontoya)
- Exile Voxel Pipeline (thenumb.at)
- AO for Minecraft Worlds (0fps.net)
- High Perf Voxel Engine: Vertex Pooling (nickmcd.me)
- Ways to Render 1M Cubes (GitHub)
- GPU Driven Rendering (vkguide.dev)
- Rendering Point Clouds with Compute (arxiv)
- Unity Entities Graphics Performance docs
- Nanite Documentation (Epic)
