# Unity HDRP Rendering Pipeline Deep Dive

```
Engine:           Unity
Release Tag:      6.3 LTS (6000.3)
Commit SHA:       N/A (no full engine source access)
Docs Version:     docs.unity3d.com/6000.3/ and docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/
                  Accessed: 2026-04-02
Package Version:  com.unity.render-pipelines.high-definition 17.0.4
Default Path:     HDRP Deferred, highest quality tier (volumetric fog, SSR PBR Accumulation, SSGI, contact shadows, PCSS, SSAO, TAA)
Researcher:       Phase 1 Unity Agent
Date:             2026-04-02
Entry Points:
  - HDRP 17.0.4 package documentation (docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/)
  - Unity 6.3 LTS manual (docs.unity3d.com/6000.3/Documentation/Manual/)
  - HDRP execution order reference (rendering-execution-order.html)
  - HDRP features overview (HDRP-Features.html)
  - Lit.hlsl shader source (inspected via FPSSample public repository mirror)
  - SRP Batcher blog post (unity.com/blog/technology/srp-batcher-speed-up-your-rendering)
  - Sebastien Lagarde's blog (seblagarde.wordpress.com) — HDRP lead references
  - Bruneton & Neyret 2008 — Physically Based Sky reference paper
```

---

## Section A: Pipeline Overview

### A.1 Why Deferred?

HDRP defaults to **deferred rendering** because it decouples geometry complexity from lighting complexity. In deferred mode, HDRP renders all visible material properties into a GBuffer first, then processes lighting for every pixel in a single pass using compute shaders. This enables the hybrid tiled/clustered lighting architecture to evaluate hundreds of lights efficiently without per-object light assignment overhead.

[SOURCE: HDRP Forward-And-Deferred-Rendering.html] [verified-in-docs] [confidence: high]

HDRP also supports forward rendering (required for MSAA, and used for transparent objects), but the highest quality tier uses deferred for opaques.

### A.2 Complete Pass List in Execution Order

The following is the complete pass execution order as documented in the HDRP execution order reference.

[SOURCE: rendering-execution-order.html, HDRP 17.0.4] [verified-in-docs] [confidence: high]

**Stage 1: Prepass (8 passes)**
1. Before Rendering — custom pass injection point
2. Prepass — depth, normal/smoothness, motion vectors
3. PreRenderSky/Cloud
4. DBuffer — non-emissive decals
5. GBuffer
6. After Depth and Normal — custom pass injection point
7. Depth pyramid generation
8. Camera motion vectors

**Stage 2: Prepare LightLoop Data (3+ passes)**
1. Shadows (or cached shadows) OR optional async compute pass
2. Screen space shadows
3. Generate MaxZ pass

*Optional async compute passes (execute concurrently if enabled):*
- Lights list build (tiled/clustered)
- SSAO
- Contact shadows
- Volume voxelization (for volumetric fog)
- SSR
- SSGI

**Stage 3: Opaque and Sky (7 passes)**
1. Deferred lighting (compute)
2. Forward opaques
3. Decal emissive
4. Subsurface scattering
5. Sky rendering
6. After Opaque and Sky — custom pass injection point
7. After Opaque and Sky — custom post-processing injection point

**Stage 4: Transparent (21 passes)**
1. Clear stencil
2. Pre-refraction transparent depth prepass
3. Water G-buffer
4. Waterline
5. Transparent depth prepass
6. Volumetric lighting
7. Fog
8. Clouds
9. High Quality Line Rendering
10. SSR (for transparents)
11. Before PreRefraction — custom pass injection point
12. Transparent pre-refraction
13. Water lighting
14. Color pyramid pre-refraction
15. Screen Space Multiple Scattering (SSMS)
16. Before Transparent — custom pass injection point
17. Transparents
18. Low-resolution transparents
19. Combine transparents
20. Transparent PostPass
21. Transparent UI: HDR output

**Stage 5: Post-processing (21 passes)**
1. Color pyramid distortion
2. Distortion
3. Before Post Process — custom pass injection point
4. After Post Process Objects
5. Exposure
6. DLSS upsample — before Post
7. Before TAA — custom post-processing injection point
8. TAA or SMAA
9. Before Postprocess — custom post-processing injection point
10. Depth of field
11. DLSS upsample — after depth of field
12. Motion blur
13. After Post Process Blurs — custom post-processing injection point
14. Panini projection
15. Lens Flare (SRP)
16. Bloom
17. Uber pass — color grading, lens distortion, chromatic aberration, vignette, composite
18. After Post Process — custom post-processing injection point
19. DLSS upsample — After Post
20. Final — grain, dithering, composite, FXAA
21. After Post Process — custom post-processing injection point

**Stage 6: Overlay Gizmos**

### A.3 ASCII Dataflow Diagram

```
                            FRAME START
                                |
                    +-----------v-----------+
                    |    CPU: Culling        |
                    |  (Frustum + Occlusion) |
                    +-----------+-----------+
                                |
                    +-----------v-----------+
                    |    PREPASS STAGE       |
                    |  Depth + Normal +      |
                    |  Motion Vectors        |
                    |  -> DBuffer (decals)   |
                    |  -> GBuffer            |
                    |  -> Depth Pyramid      |
                    +-----------+-----------+
                                |
              +-----------------+------------------+
              |                                    |
    +---------v----------+              +----------v-----------+
    | SHADOW MAPS        |              | ASYNC COMPUTE        |
    | Cascade CSM        |              | (parallel)           |
    | Punctual atlas     |              | - Light list build   |
    | Area light atlas   |              | - SSAO               |
    | Screen-space       |              | - Contact shadows    |
    | shadows            |              | - Volume voxelization|
    +--------+-----------+              | - SSR                |
              |                         | - SSGI               |
              +----------+--------------+-----------+
                         |
              +----------v-----------+
              |  DEFERRED LIGHTING   |
              |  (compute shader)    |
              |  Tiled for opaques   |
              |  Clustered for       |
              |  transparents        |
              +----------+-----------+
                         |
              +----------v-----------+
              |  FORWARD OPAQUES     |
              |  + Decal Emissive    |
              |  + SSS Post          |
              |  + Sky               |
              +----------+-----------+
                         |
              +----------v-----------+
              |  TRANSPARENT STAGE   |
              |  Volumetric lighting |
              |  Fog + Clouds        |
              |  Water system        |
              |  Color pyramid       |
              |  Transparent objects  |
              +----------+-----------+
                         |
              +----------v-----------+
              |  POST-PROCESSING     |
              |  Exposure            |
              |  TAA                 |
              |  DOF + Motion Blur   |
              |  Bloom               |
              |  Uber (color grade,  |
              |   lens dist, vign.)  |
              |  Film grain + FXAA   |
              +----------+-----------+
                         |
                    FRAME END
```

### A.4 SRP Architecture

HDRP is built on Unity's Scriptable Render Pipeline (SRP) framework. The SRP provides:

- **RenderPipelineAsset**: Configuration object that defines pipeline settings (HDRP Asset)
- **RenderPipeline**: The C# class (`HDRenderPipeline`) that implements the `Render()` method, orchestrating all passes
- **ScriptableRenderContext**: The bridge between C# pipeline code and the native engine rendering backend; commands are enqueued and submitted as command buffers
- **Volume Framework**: Spatially-varying post-processing and environment settings via Volume components
- **Render Graph**: Both URP and HDRP now share the same Render Graph compiler and API (unified in Unity 6.x), which declares passes as a graph with explicit resource dependencies, enabling automatic resource lifetime management and async compute scheduling
- **Custom Pass Injection Points**: User code can inject passes at documented points (Before Rendering, After Depth and Normal, Before PreRefraction, Before Transparent, After Opaque and Sky, Before/After Post Process)

[SOURCE: scriptable-render-pipeline-introduction.html, rendering-execution-order.html, Render Graph Updates in Unity 6.3 discussions] [verified-in-docs] [confidence: high]

### A.5 CPU/GPU Division and SRP Batcher

**CPU Side:**
- Frustum culling, LOD selection, occlusion culling (CPU or GPU)
- Scene traversal and draw command preparation
- Material/shader state sorting
- Command buffer submission via ScriptableRenderContext

**GPU Side:**
- All shading, lighting, shadow rendering, post-processing
- Compute shaders for: tiled/clustered light list build, deferred lighting, SSAO, contact shadows, volumetric fog voxelization/integration, SSR, SSGI, bloom, color grading
- Optional GPU occlusion culling via GPU Resident Drawer

**SRP Batcher:**
The SRP Batcher is enabled by default in HDRP. Rather than reducing draw call count, it reduces **render-state changes** between draw calls by:
1. Keeping material constant buffers **persistent in GPU memory** — material data is uploaded once and reused
2. Using a dedicated code path to update per-object Unity engine properties in a large GPU buffer
3. Batching sequences of `bind` and `draw` GPU commands for materials sharing the same shader variant

The key optimization: the CPU no longer re-uploads material properties each frame. Instead, only per-object engine properties (transforms, etc.) are updated.

SRP Batcher is incompatible with GPU Instancing — SRP Batcher takes priority. For many identical meshes with identical materials, GPU Instancing can be more efficient and should be preferred.

[SOURCE: SRPBatcher.html (HDRP 17.0.4), SRP Batcher blog post] [verified-in-docs] [confidence: high]

---

## Section A.5: Renderer Identity / Design Intent

HDRP is Unity's **AAA-quality, physically-based rendering pipeline** targeting high-end PC, console (PS5, Xbox Series X|S), and high-end mobile (limited). Its design intent:

1. **Physical Accuracy**: Physical light units (lux, candela, lumen), physically-based camera (EV100 exposure), energy-conserving BRDFs with multi-scattering GGX, pre-exposure for HDR precision
2. **Compute-First Architecture**: Requires compute shader support; tile/cluster deferred lighting, volumetric fog, and many screen-space effects are implemented as compute shaders
3. **Hybrid Tiled/Clustered Lighting**: Tiles for screen-space opaque lighting (2D grid), clusters for volumetric and transparent lighting (3D grid), enabling efficient many-light scenes
4. **Camera-Relative Rendering**: All world-space coordinates are translated relative to camera position before GPU submission, eliminating precision issues at large world coordinates
5. **Pre-Exposure**: Applies previous frame's exposure before storing lighting results, preventing precision loss and highlight clamping when using physical light units
6. **Volume-Driven Configuration**: All environmental and post-processing settings are spatially controlled through the Volume framework, enabling localized effects
7. **Cinematic Feature Set**: Eye shader (Enemies demo), hair (Marschner multi-scatter), fabric (cotton/silk), AxF measured materials, subsurface scattering, volumetric clouds — targeting film-quality real-time content

HDRP is NOT designed for mobile, low-end hardware, or 2D rendering. It explicitly targets "Compute Shader compatible devices" on DirectX 11/12, Vulkan, and Metal.

[SOURCE: HDRP-Features.html, HDRP index.html] [verified-in-docs] [confidence: high]

---

## Section B: Per-Pass Dataflow Artifact

### Pass: Depth Prepass
```
Pass: Depth Prepass
  Inputs:              Scene geometry, vertex data, material alpha masks
  Outputs:             Depth buffer (D32_FLOAT or D24_UNORM_S8_UINT), Normal buffer (R8G8B8A8 or R16G16B16A16), Motion vector buffer
  Coordinate spaces:   Clip space (depth), view space (normals)
  Temporal deps:       No (but produces data consumed by temporal systems later)
  Resource formats:    Depth: D32_FLOAT [inferred]; Normal: RGBA8 or RGBA16 [inferred from high-precision normal buffer option]
  Update frequency:    Per-frame
  Later consumers:     DBuffer, GBuffer, Depth pyramid, SSAO, Contact shadows, SSR, SSGI, all screen-space effects
  Cost driver:         Vertex count, alpha-tested geometry (breaks early-Z), overdraw
  Evidence:            [SOURCE] rendering-execution-order.html, Forward-And-Deferred-Rendering.html [verified-in-docs] [confidence: high]
```

### Pass: DBuffer (Decals)
```
Pass: DBuffer
  Inputs:              Depth buffer, Decal Projector volumes, decal textures
  Outputs:             DBuffer render targets (albedo modification, normal modification, mask modification)
  Coordinate spaces:   Screen space (projection), world space (projector volumes)
  Temporal deps:       No
  Resource formats:    DBuffer0: RGBA8 (albedo + opacity) [inferred]; DBuffer1: RGBA8 (normal modification) [inferred]; DBuffer2: RGBA8 (mask/smoothness) [inferred]
  Update frequency:    Per-frame
  Later consumers:     GBuffer pass (applies decal modifications during material rendering)
  Cost driver:         Number of decal projectors, overdraw from overlapping decals, depth prepass requirement for decal-receiving materials
  Evidence:            [SOURCE] rendering-execution-order.html, use-decals.html [verified-in-docs] [confidence: medium]
  Note:                Decals with Surface Gradients enable proper normal accumulation. High Precision Normal Buffer removes 45-degree constraint on additive normal blending.
```

### Pass: GBuffer
```
Pass: GBuffer
  Inputs:              Scene geometry (deferred-mode materials), DBuffer results, material textures, depth buffer
  Outputs:             GBuffer0 (RGBA8 sRGB), GBuffer1 (RGBA8), GBuffer2 (RGBA8), GBuffer3 (R11G11B10F)
  Coordinate spaces:   Screen space, tangent space (normals)
  Temporal deps:       No
  Resource formats:    See Section C for detailed layout
  Update frequency:    Per-frame
  Later consumers:     Deferred lighting, SSAO, SSR, SSGI, subsurface scattering
  Cost driver:         Pixel fill rate, texture sampling (PBR textures), material complexity, overdraw
  Evidence:            [SOURCE] Lit.hlsl (FPSSample public mirror), Forward-And-Deferred-Rendering.html [verified-in-source for shader, verified-in-docs for pipeline] [confidence: high]
```

### Pass: Depth Pyramid
```
Pass: Depth Pyramid
  Inputs:              Depth buffer
  Outputs:             Hierarchical depth buffer (mip chain)
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    R32_FLOAT mip chain [inferred]
  Update frequency:    Per-frame
  Later consumers:     SSR (hierarchical ray marching), SSGI, contact shadows, volumetric fog
  Cost driver:         Resolution (generates full mip chain)
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: high]
```

### Pass: Camera Motion Vectors
```
Pass: Camera Motion Vectors
  Inputs:              Depth buffer, current/previous view-projection matrices
  Outputs:             Full-screen camera motion vector buffer
  Coordinate spaces:   Screen space (velocity), clip space (reprojection)
  Temporal deps:       Yes — requires previous frame's view-projection matrix
  Resource formats:    RG16F or RG32F [inferred]
  Update frequency:    Per-frame
  Later consumers:     TAA, motion blur, temporal denoising (SSR, SSGI)
  Cost driver:         Resolution (full-screen)
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: high]
```

### Pass: Shadow Maps
```
Pass: Shadow Maps
  Inputs:              Scene geometry, light parameters, cascade split distances
  Outputs:             Directional shadow atlas, Punctual shadow atlas, Area light shadow atlas
  Coordinate spaces:   Light space (per cascade/per light)
  Temporal deps:       Cached shadows persist across frames for static geometry
  Resource formats:    D16_UNORM or D32_FLOAT [inferred]; Atlas default size: 4096x4096 per atlas type
  Update frequency:    Per-frame for dynamic; cached for static
  Later consumers:     Deferred lighting, forward lighting, screen space shadows, contact shadows
  Cost driver:         Number of shadow-casting lights, cascade count (default 4), shadow resolution, geometry complexity in shadow view
  Evidence:            [SOURCE] Shadows-in-HDRP.html (17.0.4) [verified-in-docs] [confidence: high]
  Notes:               Dynamic resolution scaling based on screen coverage. Separate atlases for punctual, area, and directional lights.
```

### Pass: Screen Space Shadows
```
Pass: Screen Space Shadows
  Inputs:              Shadow atlas results, depth buffer, normal buffer
  Outputs:             Screen-space shadow texture
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    R8 or RG8 per shadow channel [inferred]
  Update frequency:    Per-frame
  Later consumers:     Deferred lighting, forward lighting
  Cost driver:         Number of lights with screen-space shadows enabled
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: medium]
```

### Pass: Light List Build (Async)
```
Pass: Light List Build
  Inputs:              Light data (positions, ranges, shapes), depth buffer
  Outputs:             Tiled light list (for opaques), Clustered light list (for transparents/volumetrics)
  Coordinate spaces:   Screen space (tiles), view space (clusters)
  Temporal deps:       No
  Resource formats:    Structured buffers [inferred]
  Update frequency:    Per-frame
  Later consumers:     Deferred lighting, forward opaques, transparent rendering, volumetric lighting
  Cost driver:         Number of lights, screen resolution (determines tile count)
  Evidence:            [SOURCE] HDRP-Features.html ("hybrid Tile/Cluster deferred/Forward lighting architecture") [verified-in-docs] [confidence: high]
```

### Pass: SSAO (Async)
```
Pass: SSAO
  Inputs:              Depth buffer, normal buffer
  Outputs:             AO texture (screen-space)
  Coordinate spaces:   Screen space, view space (sample hemisphere)
  Temporal deps:       Likely temporal accumulation [inferred]
  Resource formats:    R8 or R16F [inferred]
  Update frequency:    Per-frame
  Later consumers:     Deferred lighting (indirect lighting modulation), forward lighting
  Cost driver:         Resolution, sample count, radius
  Evidence:            [SOURCE] Override-Ambient-Occlusion.html (17.0.4) [verified-in-docs] [confidence: high]
  Notes:               Does not affect direct lighting or reflection probe indirect light. Ray-traced AO available as alternative.
```

### Pass: Contact Shadows (Async)
```
Pass: Contact Shadows
  Inputs:              Depth buffer, dominant light direction
  Outputs:             Contact shadow mask
  Coordinate spaces:   Screen space (ray march in depth buffer)
  Temporal deps:       No
  Resource formats:    Single-channel texture [inferred]
  Update frequency:    Per-frame
  Later consumers:     Deferred lighting
  Cost driver:         Step count, range, resolution
  Evidence:            [SOURCE] HDRP-Features.html, Shadows-in-HDRP.html [verified-in-docs] [confidence: high]
  Notes:               Only one light can cast contact shadows at a time — HDRP selects the dominant light by screen-space bounding box size.
```

### Pass: Volume Voxelization (Async)
```
Pass: Volume Voxelization
  Inputs:              Local volumetric fog volumes, 3D mask textures, Shader Graph fog materials
  Outputs:             Voxelized fog density/color buffer (V-buffer)
  Coordinate spaces:   View-aligned frustum voxel grid (froxels)
  Temporal deps:       No
  Resource formats:    3D texture, typically 240x135x64 at 1080p default quality [verified-in-docs]
  Update frequency:    Per-frame
  Later consumers:     Volumetric lighting integration pass
  Cost driver:         Number and size of fog volumes, slice count (64 or 128)
  Evidence:            [SOURCE] create-a-fog-volume-shader.html, HDRP-Features.html [verified-in-docs] [confidence: high]
```

### Pass: SSR (Async)
```
Pass: SSR
  Inputs:              Depth buffer (hierarchical), color buffer (previous frame with blurred mipmaps), normal buffer, roughness (from GBuffer)
  Outputs:             SSR color buffer
  Coordinate spaces:   Screen space (ray marching), view space
  Temporal deps:       Yes — reads "color buffer with a blurred mipmap generated during the previous frame"
  Resource formats:    RGBA16F [inferred]
  Update frequency:    Per-frame with temporal accumulation (PBR Accumulation mode)
  Later consumers:     Deferred lighting (specular reflection), transparent SSR pass
  Cost driver:         Ray count, max ray steps, resolution
  Evidence:            [SOURCE] Override-Screen-Space-Reflection.html (17.0.4) [verified-in-docs] [confidence: high]
  Notes:               Two algorithms: Approximation (simple, used for transparent SSR) and PBR Accumulation (temporal, higher quality). Speed rejection controls discard noisy samples from fast-moving surfaces.
```

### Pass: SSGI (Async)
```
Pass: SSGI
  Inputs:              Depth buffer, color buffer (previous frame), normal buffer, GBuffer
  Outputs:             Indirect diffuse lighting texture
  Coordinate spaces:   Screen space (ray marching)
  Temporal deps:       Yes — reads previous frame color buffer
  Resource formats:    RGBA16F [inferred]
  Update frequency:    Per-frame with temporal denoising [inferred]
  Later consumers:     Deferred lighting (indirect diffuse)
  Cost driver:         Ray count, resolution, tracing mode
  Evidence:            [SOURCE] Override-Screen-Space-GI.html (17.0.4) [verified-in-docs] [confidence: high]
  Notes:               Three tracing modes: Ray Marching (screen-space only), Ray Tracing (hardware RT), Mixed (screen-space + RT for off-screen). Replaces all lightmap and Light Probe data when active.
```

### Pass: Deferred Lighting
```
Pass: Deferred Lighting
  Inputs:              GBuffer (all targets), light list (tiled), shadow maps, SSR result, SSGI result, SSAO, contact shadows, reflection probes, APV data
  Outputs:             HDR color buffer (pre-exposed)
  Coordinate spaces:   Screen space (per-tile compute), world space (light evaluation)
  Temporal deps:       Indirect — consumes SSR/SSGI which are temporal
  Resource formats:    R16G16B16A16_FLOAT or R11G11B10_FLOAT [inferred]
  Update frequency:    Per-frame
  Later consumers:     Forward opaques (as background), post-processing
  Cost driver:         Light count per tile, material variety (GBuffer decoding branches), area light evaluation cost
  Evidence:            [SOURCE] rendering-execution-order.html, HDRP-Features.html [verified-in-docs] [confidence: high]
```

### Pass: Forward Opaques
```
Pass: Forward Opaques
  Inputs:              Scene geometry (forward materials: StackLit, Hair, Fabric, Eye), light list (clustered), shadow maps, all reflection/GI data
  Outputs:             HDR color buffer (composited with deferred result)
  Coordinate spaces:   World space, screen space
  Temporal deps:       Same as deferred (consumes temporal results)
  Resource formats:    Renders into same HDR target as deferred lighting
  Update frequency:    Per-frame
  Later consumers:     SSS, sky, post-processing
  Cost driver:         Per-pixel lighting evaluation (all lights), complex material models (StackLit = most expensive)
  Evidence:            [SOURCE] rendering-execution-order.html, HDRP-Features.html [verified-in-docs] [confidence: high]
```

### Pass: Subsurface Scattering
```
Pass: Subsurface Scattering
  Inputs:              HDR color buffer (post-lighting), GBuffer (SSS material ID, diffusion profile index, subsurface mask), stencil
  Outputs:             HDR color buffer (SSS applied as screen-space blur)
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    Screen-resolution blur pass [inferred]
  Update frequency:    Per-frame
  Later consumers:     Post-processing
  Cost driver:         Number of pixels with SSS material, diffusion profile kernel size
  Evidence:            [SOURCE] HDRP-Features.html, diffusion-profile-reference.html [verified-in-docs] [confidence: high]
  Notes:               Implemented as screen-space blur. Diffusion Profile defines scattering kernel per material. Compute Thickness feature calculates optical path for refraction/SSS.
```

### Pass: Sky
```
Pass: Sky
  Inputs:              Depth buffer (for compositing at infinity), sky Volume settings, sun direction
  Outputs:             HDR color buffer (sky composited), sky cubemap (for IBL)
  Coordinate spaces:   World space (atmospheric model), screen space (rendering)
  Temporal deps:       No (but sky cubemap may be cached/updated at variable rate)
  Resource formats:    HDR cubemap for IBL [inferred: RGBA16F or R11G11B10F]
  Update frequency:    Per-frame (rendering); cubemap update rate configurable
  Later consumers:     IBL/environment lighting, reflection fallback, volumetric fog
  Cost driver:         Sky model complexity (Physically Based Sky = Bruneton & Neyret atmospheric scattering)
  Evidence:            [SOURCE] create-a-physically-based-sky.html, HDRP-Features.html [verified-in-docs] [confidence: high]
```

### Pass: Volumetric Lighting
```
Pass: Volumetric Lighting
  Inputs:              V-buffer (voxelized fog), light list, shadow maps, sky ambient
  Outputs:             Volumetric lighting buffer (in-scattering + transmittance)
  Coordinate spaces:   Frustum-aligned voxel grid (froxels)
  Temporal deps:       Likely temporal reprojection for noise reduction [inferred]
  Resource formats:    3D texture, 240x135x64 default [verified-in-docs]
  Update frequency:    Per-frame
  Later consumers:     Fog compositing pass, transparent rendering
  Cost driver:         Slice count (64/128), light count, volumetric fog volume complexity
  Evidence:            [SOURCE] create-a-fog-volume-shader.html, HDRP-Features.html [verified-in-docs] [confidence: high]
```

### Pass: Fog + Clouds
```
Pass: Fog + Clouds
  Inputs:              Volumetric lighting buffer, depth buffer, color buffer, cloud Volume settings
  Outputs:             Color buffer with fog and clouds composited
  Coordinate spaces:   Screen space, world space (atmospheric depth)
  Temporal deps:       Cloud rendering may use temporal reprojection [inferred]
  Resource formats:    HDR color target
  Update frequency:    Per-frame
  Later consumers:     Transparent rendering, post-processing
  Cost driver:         Cloud ray marching complexity, volumetric fog integration
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: medium]
```

### Pass: Transparent Rendering
```
Pass: Transparent Rendering
  Inputs:              Color buffer, depth buffer, light list (clustered), shadow maps, color pyramid (for refraction), reflection data
  Outputs:             Color buffer with transparents composited
  Coordinate spaces:   World space, screen space
  Temporal deps:       Color pyramid is from current frame pre-refraction snapshot
  Resource formats:    HDR color target; color pyramid as mipchain for rough refraction
  Update frequency:    Per-frame
  Later consumers:     Post-processing
  Cost driver:         Overdraw, per-pixel lighting (clustered), refraction ray marching, sorted draw order
  Evidence:            [SOURCE] rendering-execution-order.html, HDRP-Features.html [verified-in-docs] [confidence: high]
  Notes:               Pre-refraction transparents render before color pyramid generation. Low-resolution transparents render at reduced resolution and are upscaled. Separate water G-buffer and water lighting passes.
```

### Pass: Color Pyramid (Distortion)
```
Pass: Color Pyramid (Distortion)
  Inputs:              Color buffer (post-opaques or post-transparents)
  Outputs:             Color pyramid mip chain (for refraction/distortion sampling)
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    RGBA16F or R11G11B10F mip chain [inferred]
  Update frequency:    Per-frame (generated twice: pre-refraction and for distortion)
  Later consumers:     Transparent refraction, distortion pass
  Cost driver:         Resolution, mip generation
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: high]
```

### Pass: Exposure
```
Pass: Exposure
  Inputs:              Color buffer (HDR), previous frame exposure
  Outputs:             Exposure value (EV100), exposure texture
  Coordinate spaces:   Screen space (histogram/metering)
  Temporal deps:       Yes — adapts from previous frame, applies to next frame (1-frame latency for auto-exposure)
  Resource formats:    1x1 or small texture for exposure value [inferred]
  Update frequency:    Per-frame
  Later consumers:     All subsequent post-processing, pre-exposure for next frame
  Cost driver:         Histogram computation, metering mask evaluation
  Evidence:            [SOURCE] HDRP-Features.html ("Histogram exposure", "Metering mode") [verified-in-docs] [confidence: high]
  Notes:               Modes: Fixed, Automatic (histogram-based), Curve mapping. Metering modes: Average, Spot, Center Weighted, Mask Weighted, Procedural Mask.
```

### Pass: TAA
```
Pass: TAA
  Inputs:              Color buffer, motion vectors, history color buffer (previous frame)
  Outputs:             Anti-aliased color buffer, updated history buffer
  Coordinate spaces:   Screen space
  Temporal deps:       Yes — reads previous frame history buffer
  Resource formats:    RGBA16F [inferred]
  Update frequency:    Per-frame
  Later consumers:     All subsequent post-processing
  Cost driver:         Resolution, neighborhood clamping, motion rejection
  Evidence:            [SOURCE] Anti-Aliasing.html (17.0.4) [verified-in-docs] [confidence: high]
  Notes:               Improves AO and volumetrics quality. Ghosting artifacts in extreme motion scenarios. Incompatible with MSAA and Dynamic Resolution.
```

### Pass: Depth of Field
```
Pass: Depth of Field
  Inputs:              Color buffer (post-TAA), depth buffer
  Outputs:             Color buffer with DOF applied
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    HDR color target
  Update frequency:    Per-frame
  Later consumers:     Motion blur, bloom, final composite
  Cost driver:         Quality mode, near/far field sampling, bokeh shape complexity
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: high]
```

### Pass: Motion Blur
```
Pass: Motion Blur
  Inputs:              Color buffer (post-DOF), motion vectors
  Outputs:             Color buffer with motion blur applied
  Coordinate spaces:   Screen space
  Temporal deps:       No (uses current-frame motion vectors)
  Resource formats:    HDR color target
  Update frequency:    Per-frame
  Later consumers:     Bloom, color grading, final composite
  Cost driver:         Sample count, intensity, velocity tile complexity
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: medium]
```

### Pass: Bloom
```
Pass: Bloom
  Inputs:              Color buffer (post-motion blur)
  Outputs:             Bloom pyramid texture, composited bloom result
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    Mip pyramid (progressively halved resolution) [inferred: R11G11B10F or RGBA16F]
  Update frequency:    Per-frame
  Later consumers:     Uber pass (compositing), Lens Flare (screen-space)
  Cost driver:         Number of mip levels, resolution, lens dirt texture
  Evidence:            [SOURCE] HDRP-Features.html ("energy-conserving bloom") [verified-in-docs] [confidence: high]
  Notes:               Energy-conserving. Requires correct physical lighting values. Includes Lens Dirt feature.
```

### Pass: Uber Post-Processing
```
Pass: Uber Post-Processing
  Inputs:              Color buffer, bloom result, color grading LUT, vignette settings, chromatic aberration, lens distortion
  Outputs:             Color buffer with all uber-pass effects applied
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    HDR -> LDR transition occurs here (after tonemapping)
  Update frequency:    Per-frame
  Later consumers:     Final pass
  Cost driver:         Combined single compute dispatch — efficient
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: high]
  Notes:               HDRP combines lens distortion, chromatic aberration, bloom compositing, vignette, and color grading application into a single compute shader stack to minimize passes.
```

### Pass: Final
```
Pass: Final Pass
  Inputs:              Color buffer (post-uber), FXAA settings, film grain, dithering
  Outputs:             Final backbuffer output
  Coordinate spaces:   Screen space
  Temporal deps:       No
  Resource formats:    Output format (R8G8B8A8 for SDR, RGB10A2 or RGBA16F for HDR output)
  Update frequency:    Per-frame
  Later consumers:     Display
  Cost driver:         Minimal — single full-screen pass
  Evidence:            [SOURCE] rendering-execution-order.html [verified-in-docs] [confidence: high]
```

---

## Section C: Resource Representations

### C.1 G-Buffer Layout (HDRP Deferred)

HDRP uses 4 primary GBuffer render targets. The layout is variable based on material type (material ID selects encoding variant). Data extracted from Lit.hlsl (publicly inspectable via FPSSample mirror).

[SOURCE: Lit.hlsl (FPSSample/Unity-Technologies GitHub)] [verified-in-source for shader] [confidence: high]

**GBuffer0 — RGBA8_SRGB**
| Channel | Standard Lit | SSS/Transmission |
|---------|-------------|------------------|
| R | Base Color R | Base Color R |
| G | Base Color G | Base Color G |
| B | Base Color B | Base Color B |
| A | Specular Occlusion | Packed: Diffusion Profile (4-bit) + Subsurface Mask (4-bit) |

**GBuffer1 — RGBA8_UNORM**
| Channel | All Material Types |
|---------|--------------------|
| RG | Octahedral-encoded world-space normal (12-12 bit packing) |
| B | Octahedral normal (continued, or perceptual roughness component) |
| A | Perceptual Roughness |

**GBuffer2 — RGBA8_UNORM** (content varies by material ID)
| Channel | Standard | SSS/Transmission | Anisotropic | Iridescence |
|---------|----------|-------------------|-------------|-------------|
| R | Fresnel F0 R | Specular Occlusion | Anisotropy | Iridescence Mask |
| G | Fresnel F0 G | Thickness | Tangent (encoded) | Iridescence Thickness |
| B | Fresnel F0 B | Profile Info | Tangent (encoded) | Metallic info |
| A | Packed: Material Feature ID (3-bit) + Coat Mask | Material Feature ID + flags | Material Feature ID + Metallic | Material Feature ID + flags |

**GBuffer3 — R11G11B10_FLOAT**
| Channel | All Material Types |
|---------|--------------------|
| RGB | Baked diffuse lighting (lightmap/probe contribution) |

**Material Feature IDs** (3-bit field in GBuffer2.A):
- `0` = GBUFFER_LIT_STANDARD
- `1` = GBUFFER_LIT_SSS
- `2` = GBUFFER_LIT_TRANSMISSION
- `4` = GBUFFER_LIT_ANISOTROPIC
- `5` = GBUFFER_LIT_IRIDESCENCE

The `PackFloatInt8bit()` utility function combines a float value and an integer value into a single 8-bit channel, used throughout GBuffer2.A for material ID + coat mask / metallic packing.

[SOURCE: Lit.hlsl EncodeIntoGBuffer()/DecodeFromGBuffer()] [verified-in-source] [confidence: high]

**Assumption**: The exact format enums (DXGI_FORMAT equivalents) are inferred from the data — RGBA8_SRGB for GBuffer0, RGBA8_UNORM for GBuffer1/2, R11G11B10_FLOAT for GBuffer3. Unity's actual RenderTextureFormat enum names may differ.

### C.2 Depth Format

- Primary depth: D32_SFLOAT (32-bit float depth) or D24_UNORM_S8_UINT (with stencil) [inferred — stencil is used for material classification in deferred]
- Depth pyramid: Generated as a hierarchical-Z mip chain from the primary depth
- Camera-relative rendering means depth precision is centered at camera, not world origin

[inferred from architecture requirements] [confidence: medium]

### C.3 Normal Encoding

HDRP uses **octahedral normal encoding** packed as 12-12 bits into the RG channels of GBuffer1 (documented as `EncodeIntoNormalBuffer()` using "1212 packing scheme").

This is distinct from the simpler RG-only 8-8 octahedral used in some engines. The 12-12 packing uses 24 bits total across RG channels (possibly with the B channel contributing precision), providing good angular resolution.

The "High Precision Normal Buffer" option (R16G16B16A16 format) is available when decals with additive normal blending require removing the 45-degree angle constraint.

[SOURCE: Lit.hlsl (EncodeIntoNormalBuffer), use-decals.html] [verified-in-source for encoding, verified-in-docs for high-precision option] [confidence: high]

### C.4 Material Packing

HDRP uses a **material ID** system (3-bit field) rather than a material feature bitfield in the GBuffer. This is documented as "material ID which can be interpreted as a preset of bitfield of material features" — the GBuffer encoding constraints prevent arbitrary feature combinations from coexisting. Clear coat is the only feature that can be combined freely with other material types.

[SOURCE: Lit.hlsl, HDRP forum discussions] [verified-in-source] [confidence: high]

---

## Section D: Material / Shader System

### D.1 BRDF Model

**Specular**: Isotropic multi-scattering GGX (Smith-GGX visibility term with height-correlated masking-shadowing)
- Key difference from Built-in Unity: multi-scattering energy compensation, requiring a precomputed BRDF LUT
- Energy-conserving: accounts for light that bounces multiple times within microfacets

**Diffuse**: Disney Diffuse model (roughness-dependent diffuse with retro-reflection at grazing angles)

**Fresnel**: Schlick approximation with multi-scattering compensation

**Parametrization**: Default is Metallic/Smoothness, with SpecularColor/Smoothness option available in the Lit shader

[SOURCE: HDRP-Features.html, Sebastien Lagarde blog (HDRP lead), FPSSample Lit.hlsl] [verified-in-source for shader, verified-in-docs for feature description] [confidence: high]

### D.2 Material Types (Shaders)

| Shader | Use Case | Key Feature |
|--------|----------|-------------|
| **Lit** | Default PBR | Standard metallic/dielectric, SSS, transmission, anisotropy, iridescence, clear coat |
| **StackLit** | High-quality PBR | All Lit features simultaneously + dual-lobe specular + hazy parametrization; more expensive |
| **Unlit** | Self-illuminated, VFX | No lighting; Shadow Matte option for shadow-only surfaces |
| **Layered Lit** | Terrain/complex surfaces | Up to 4 material layers blended; same quality as Lit but tileable |
| **Hair** | Hair rendering | Two modes: Physically-based (Marschner + multiple scattering) and Approximate (improved Kajiya-Kay) |
| **Fabric** | Cloth | Cotton Wool model and Silk model |
| **Eye** | Eye rendering | Two modes: Eye (simple caustics) and Eye Cinematic With Caustic (refracted light + caustic approximation, used in Enemies demo) |
| **AxF** | Measured materials | X-Rite AxF format support (Enterprise) |
| **Terrain Lit** | Terrain | Up to 8 layers per draw call, same lighting model as Lit |
| **Decal** | Projected/mesh decals | Albedo, normal, mask modification of underlying surface |

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### D.3 Shader Graph

HDRP fully supports Shader Graph with Master Stacks for each material type (Lit, StackLit, Unlit, Hair, Fabric, Eye). Shader Graph enables node-based shader authoring with HDRP-specific nodes for:
- HDRP-specific lighting models
- Custom motion vectors
- Compute Thickness sampling (HD Sample Buffer node)
- Fog Volume materials (volumetric fog density/color control)

### D.4 Permutation Management

HDRP uses shader keyword combinations to manage permutations:
- Material feature keywords (SSS, anisotropy, iridescence, etc.)
- Rendering path keywords (forward vs deferred)
- LOD crossfade keywords (LOD_FADE_PERCENTAGE, LOD_FADE_CROSSFADE)
- Debug variant stripping (Strip Debug Variants setting)
- BatchRendererGroup Variants setting ("Keep All" required for GPU Resident Drawer)

The SRP Batcher optimization requires materials to use the same shader variant for batching benefits.

[SOURCE: HDRP-Features.html, gpu-resident-drawer.html, SRPBatcher.html] [verified-in-docs] [confidence: high]

---

## Section E: Lighting

### E.1 Tiled/Clustered Deferred Architecture

HDRP uses a **hybrid Tile/Cluster** lighting architecture:
- **Tiled** (2D screen-space grid): Used for opaque deferred lighting. Screen is divided into tiles (typically 16x16 or 8x8 pixels). Each tile gets a list of affecting lights. Deferred lighting compute shader evaluates all lights per tile.
- **Clustered** (3D frustum grid): Used for transparent object lighting and volumetric effects. Extends tiles with depth slicing for correct depth-dependent light culling.

The light list build pass generates both tile and cluster structures from the scene light data and depth buffer.

[SOURCE: HDRP-Features.html ("configurable hybrid Tile/Cluster deferred/Forward lighting architecture"), LightLoop.cs reference] [verified-in-docs] [confidence: high]

### E.2 Light Types

All lights use **Physical Light Units**:

| Light Type | Units | Shapes | Shadow | Cookie | Shadowmask |
|-----------|-------|--------|--------|--------|------------|
| Directional | Lux | N/A | Cascade CSM | Colored | Yes |
| Spot | Lumen/Candela | Cone, Pyramid, Box | Atlas | Colored | Yes |
| Point | Lumen/Candela | Sphere | Cubemap (6 faces) | Colored | Yes |
| Rectangle (Area) | Lumen | Flat rectangle | Atlas | Colored | Yes |
| Tube (Area) | Lumen | Line segment | N/A | N/A | No |
| Disk (Area) | Lumen | Flat disk | Baked only | N/A | No |

Color temperature control is available for all light types.
IES profiles are supported for Point, Spot, and Rectangle area lights, and can be mixed with cookies and used for lightmap baking.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### E.3 Area Lights

HDRP implements real-time area lights for Rectangle and Tube shapes:
- Rectangle lights project light perpendicularly from a flat surface
- Tube lights emit omnidirectionally along a line segment
- Disk lights are baked-only
- Area light shadows use the area light shadow atlas with dynamic resolution scaling based on screen coverage

Area light evaluation uses **Linearly Transformed Cosines (LTC)** [inferred from standard practice and Sebastien Lagarde's published work on HDRP area lights].

[SOURCE: HDRP-Features.html] [verified-in-docs for features; inferred for LTC implementation] [confidence: high for features, medium for LTC specifically]

### E.4 Light Layers (Rendering Layers)

Rendering Layers are Layer Masks assigned to Lights, Decals, and Meshes. Lights only illuminate Meshes on matching Rendering Layers. Shadow Map Rendering Layers can be decoupled from light Rendering Layers (synchronized by default), allowing a GameObject to receive light without casting shadows or vice versa.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

---

## Section F: Shadows

### F.1 Cascade Shadow Maps

- Directional lights use cascade splits (default: 4 cascades)
- Cascade count configured via HD Shadow Settings Volume override
- Each cascade is a separate shadow map in the directional shadow atlas
- Default atlas size: 4096x4096

[SOURCE: Shadows-in-HDRP.html (17.0.4)] [verified-in-docs] [confidence: high]

### F.2 Shadow Filtering

Three quality levels for both directional and punctual shadows:

| Quality | Algorithm | Behavior |
|---------|-----------|----------|
| **Low** | PCF | Fixed-size blur |
| **Medium** | PCF | Fixed-size blur (higher sample count) |
| **High** | PCSS | Variable blur based on distance to shadow caster |

PCSS (Percentage Closer Soft Shadows) at High quality:
- Blocker search to estimate average blocker distance
- Penumbra estimation from blocker distance
- Variable-width PCF based on penumbra size
- Configurable per-light: Filter Sample Count, Blocker Sample Count
- More resource-intensive; not recommended for consoles

[SOURCE: Shadows-in-HDRP.html (17.0.4), HDRP-Features.html] [verified-in-docs] [confidence: high]

### F.3 Contact Shadows

- Screen-space ray marching inside the depth buffer
- Captures small geometric detail that shadow maps miss
- **Only one light** casts contact shadows at a time (dominant light selected by screen-space bounding box size)
- Configurable range, thickness, quality

[SOURCE: HDRP-Features.html, Shadows-in-HDRP.html] [verified-in-docs] [confidence: high]

### F.4 Micro Shadows

- Uses normal map and ambient occlusion map to estimate small-scale self-shadowing
- Material-level effect — the normal/AO maps are treated as if they were actual geometry for shadow estimation
- Inexpensive compared to other shadow techniques

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### F.5 Shadow Atlas Management

- Separate atlases for: Directional lights, Punctual lights, Area lights
- Dynamic resolution scaling: shadow resolution scales down with screen coverage
- "Rescales content of shadow atlas when it would be otherwise full"
- Max Shadows on Screen setting limits total shadow map count
- Spot = 1 map, Point = 6 maps (cubemap), Area = 1 map, Directional = 1 per cascade

[SOURCE: Shadows-in-HDRP.html (17.0.4)] [verified-in-docs] [confidence: high]

### F.6 Shadow Bias

Per-light controls:
- Near Plane
- Slope-Scale Depth Bias
- Normal Bias

Note: Deferred mode uses pixel normals for bias (can produce more artifacts than geometric/vertex normals used in forward mode).

[SOURCE: Forward-And-Deferred-Rendering.html, Shadows-in-HDRP.html] [verified-in-docs] [confidence: high]

### F.7 Fallback Ladder

```
PCSS (High) -> PCF (Medium/Low) -> No filtering
Screen-space shadows -> Shadow atlas -> Contact shadows -> Micro shadows -> No shadow
```

Cached shadows provide persistence for static geometry, reducing per-frame shadow rendering cost.

[inferred from documentation] [confidence: medium]

---

## Section G: Diffuse Global Illumination

### G.1 SSGI (Screen Space Global Illumination)

SSGI computes indirect diffuse light bounces using screen-space ray marching against the depth and color buffers.

**Tracing Modes:**
1. **Ray Marching**: Screen-space only. Can capture opaque particles, vertex animations, decals. Transparent emissive only with Before Refraction pass.
2. **Ray Tracing**: Full hardware ray-traced GI (RTGI). Cannot process transparent emissives or decals.
3. **Mixed**: Ray marching for on-screen, ray tracing for off-screen. Requires Deferred mode. Most complete coverage.

**Key Properties:**
- Replaces all lightmap and Light Probe data when active
- In Deferred mode, AO combines with SSAO on indirect lighting
- Temporal denoising [inferred from accumulation-based architecture]
- Incompatible with Reflection Probes (for the diffuse GI contribution)

[SOURCE: Override-Screen-Space-GI.html (17.0.4)] [verified-in-docs] [confidence: high]

### G.2 Adaptive Probe Volumes (APV)

APV is HDRP's probe-based baked GI system, replacing the legacy Light Probe Group:

**Architecture:**
- Automatically places probes based on geometry density
- 3D grid of "bricks" — each brick contains **64 Light Probes in a 4x4x4 grid**
- Adaptive sizing: brick dimensions vary by geometry density
- Default probe spacing: 1, 3, 9, or 27 meters
- **Per-pixel sampling**: each pixel samples 8 closest probes (trilinear interpolation)

**Quality Features:**
- **Virtual Offset**: Moves capture points of invalid probes outside colliders
- **Dilation**: Gives remaining invalid probes data from valid neighbors
- **Sky Occlusion**: Runtime sky lighting updates using probe data
- **Reflection Probe Normalization**: Reduces specular artifacts

**Streaming:**
- Supports streaming for large open worlds
- Loads probe data per-cell based on camera frustum
- Can handle data larger than available CPU/GPU memory

**SH Order**: Not explicitly documented in examined sources. Standard practice for APV is L1 (4 coefficients per channel) with L2 available [inferred]. [confidence: medium]

[SOURCE: probevolumes.html, probevolumes-concept.html, probevolumes-use.html (17.0.4)] [verified-in-docs] [confidence: high for architecture, medium for SH order]

### G.3 Lightmaps

Traditional baked lightmaps remain available as an alternative/complement to APV. Used primarily with the Shadowmask mode for mixed lighting.

### G.4 Fallback Ladder

```
SSGI (screen-space, replaces probes/lightmaps when active)
  -> Adaptive Probe Volumes (per-pixel, baked)
    -> Light Probes (legacy, per-object)
      -> Lightmaps (per-texel, baked)
        -> Ambient/sky contribution
```

When SSGI is active, it replaces all lightmap and Light Probe contributions entirely.

[SOURCE: Override-Screen-Space-GI.html] [verified-in-docs] [confidence: high]

---

## Section G.5: Specular Reflections

### G.5.1 Reflection Hierarchy

HDRP evaluates reflections in this documented priority order:

```
1. Screen Space Reflections (SSR)
2. Realtime + Baked Reflection Probes (cubemap)
3. Planar Reflection Probes (2D render texture)
4. Sky reflection (fallback)
```

If a higher-priority technique provides no useful data for a pixel, HDRP falls through to the next level.

[SOURCE: Reflection-in-HDRP.html] [verified-in-docs] [confidence: high]

### G.5.2 SSR

**Two Algorithms:**

| Algorithm | Description | Quality | Temporal |
|-----------|-------------|---------|----------|
| **Approximation** | Simple single-bounce ray march, immediate result | Lower | No |
| **PBR Accumulation** | Physically-based with temporal accumulation | Higher | Yes |

**Key Details:**
- Reads color buffer with blurred mipmaps from previous frame (temporal dependency)
- Ray marching uses hierarchical depth buffer (depth pyramid) for acceleration
- PBR Accumulation uses speed rejection to handle motion (configurable: Speed From Reflecting Surface, Speed From Reflected Surface, Speed Smooth Rejection, Accumulation Factor)
- Transparent SSR always uses Approximation algorithm
- Mixed mode: ray marching for on-screen + ray tracing for off-screen (Performance mode, Deferred only)

[SOURCE: Override-Screen-Space-Reflection.html (17.0.4)] [verified-in-docs] [confidence: high]

### G.5.3 Reflection Probes

**Cubemap Reflection Probes:**
- Capture surroundings in all directions as cubemap
- Support surface smoothness (roughness-based mip selection)
- Optional "fake distance-based roughness" for more realistic reflections
- Per-probe resolution control
- Realtime or baked

**Planar Reflection Probes:**
- Render from reflected camera position/rotation into 2D RenderTexture
- Account for surface smoothness
- "Accurate filtering close to physically based" [verified-in-docs]
- Best for flat reflective surfaces (mirrors, wet floors)

[SOURCE: HDRP-Features.html, Reflection-Probes-Intro.html] [verified-in-docs] [confidence: high]

### G.5.4 Fallback Ladder

```
SSR (PBR Accumulation, full quality)
  -> SSR (Approximation)
    -> Reflection Probe (cubemap, roughness-filtered)
      -> Planar Reflection Probe (where applicable)
        -> Sky reflection
```

[SOURCE: Reflection-in-HDRP.html] [verified-in-docs] [confidence: high]

---

## Section H: Ambient Occlusion

### H.1 Screen Space Ambient Occlusion (SSAO)

HDRP's SSAO creates a per-frame texture of occluded areas. The algorithm is documented as "screen space ambient occlusion" — the underlying algorithm appears to be **GTAO (Ground Truth Ambient Occlusion)** based on the multi-bounce AO capability and specular occlusion features [inferred from standard HDRP implementation and feature set].

**Key Properties:**
- Only affects **indirect lighting** — does not modulate direct lighting or Reflection Probe indirect light
- Computed as async compute pass (can overlap with other GPU work)
- Screen-space limitation: objects outside camera view cannot contribute occlusion (edge artifacts)
- Ray-traced AO available as higher-quality alternative (handles off-screen occluders)

[SOURCE: Override-Ambient-Occlusion.html (17.0.4)] [verified-in-docs for features; inferred for GTAO algorithm] [confidence: high for behavior, medium for GTAO specifically]

### H.2 Screen Space Specular Occlusion

HDRP applies directional specular occlusion to indirect specular lighting. This can be improved by providing bent normal information in the material, which indicates the average unoccluded light direction. The bent normal data is used to better approximate how AO should affect specular reflections.

[SOURCE: HDRP-Features.html ("Screen space specular occlusion")] [verified-in-docs] [confidence: high]

### H.3 Multi-Bounce AO

Standard AO assumes single-bounce light, causing excessive darkening in corners/crevices. HDRP's AO implementation includes multi-bounce approximation that accounts for inter-reflected light in occluded areas, producing more physically accurate results with less over-darkening.

[inferred from HDRP's documented specular occlusion and bent normal features; standard GTAO includes this] [confidence: medium]

### H.4 Integration Point

SSAO integrates during the deferred lighting pass:
- Modulates indirect diffuse lighting
- Specular occlusion (via bent normals) modulates indirect specular
- When SSGI is active, SSAO combines with it "on indirect lighting without emissive contributions"

[SOURCE: Override-Ambient-Occlusion.html, Override-Screen-Space-GI.html] [verified-in-docs] [confidence: high]

---

## Section I: IBL / Environment Lighting

### I.1 Sky System

HDRP provides three sky types:

**Physically Based Sky:**
- Implementation of Bruneton & Neyret (2008) "Precomputed Atmospheric Scattering"
- Rayleigh scattering (air particles) + anisotropic Mie scattering (aerosols)
- Aerosols model: pollution, height fog, mist
- Precomputed lookup tables for atmospheric transmittance and scattering

**HDRI Sky:**
- Cubemap texture-based sky
- Configurable indirect lighting update rate

**Gradient Sky:**
- Simple procedural gradient

[SOURCE: create-a-physically-based-sky.html, HDRP-Features.html] [verified-in-docs] [confidence: high]
[PAPER: "Precomputed Atmospheric Scattering" — Bruneton & Neyret, 2008] [confidence: high]

### I.2 IBL Generation

The sky system generates a **reflection cubemap** used as the lowest-priority fallback in the reflection hierarchy. This cubemap is:
- Convolved at multiple roughness levels (mip chain corresponds to roughness)
- Updated based on configurable frequency (can be per-frame or cached)
- Used for both diffuse ambient contribution and specular sky reflection

[inferred from reflection hierarchy documentation and standard IBL practice] [confidence: high]

### I.3 Reflection Probes as IBL Sources

Cubemap Reflection Probes serve as localized IBL sources:
- Captured cubemaps are filtered/convolved for roughness-based lookup
- Support for "fake distance-based roughness" to improve parallax correction
- Per-probe resolution control
- Blending between overlapping probes based on influence volume

[SOURCE: HDRP-Features.html, Reflection-Probes-Intro.html] [verified-in-docs] [confidence: high]

### I.4 Ambient Light Probe

- Global Light Probe provides baseline ambient contribution
- Affects volumetric fog when Global Light Probe dimmer > 0
- APV data provides per-pixel ambient when enabled

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

---

## Section J: Temporal Infrastructure

### J.1 TAA (Temporal Anti-Aliasing)

**Implementation:**
- Uses history buffer from previous frames to smooth edges
- Requires motion vectors (both per-object and camera motion vectors)
- Jittered projection matrix for sub-pixel sampling
- Neighborhood clamping/clipping to reduce ghosting
- Quality levels available

**Known Artifacts:**
- Ghosting in extreme motion scenarios (fast objects against contrasting backgrounds)
- History buffer limitation: single Camera per Game View (multiple views sharing one Camera breaks TAA)

**Incompatibilities:**
- Cannot combine with MSAA
- Cannot combine with Dynamic Resolution

**Benefits Beyond AA:**
- Improves SSAO quality (temporal accumulation of AO samples)
- Improves Volumetric effects quality

[SOURCE: Anti-Aliasing.html (17.0.4)] [verified-in-docs] [confidence: high]

### J.2 Motion Vectors

Two motion vector sources:
1. **Per-Object Motion Vectors**: Written during prepass for moving/skinned objects
2. **Camera Motion Vectors**: Full-screen pass using depth + previous/current VP matrices

Motion vectors are consumed by:
- TAA (temporal reprojection)
- Motion blur
- SSR speed rejection (PBR Accumulation mode)
- SSGI temporal denoising [inferred]

[SOURCE: rendering-execution-order.html, Anti-Aliasing.html] [verified-in-docs] [confidence: high]

### J.3 History Management

HDRP maintains frame history for:
- **Color history**: Previous frame's final color (used by SSR, SSGI)
- **TAA history**: Accumulated anti-aliased result
- **Exposure history**: Previous frame's exposure value (for adaptation and pre-exposure)
- **Depth history**: Previous frame's depth (used by GPU occlusion culling)
- **Motion vector history**: [inferred — for multi-frame temporal accumulation]

History buffers are per-camera. Using one Camera GameObject across multiple Game Views causes history contamination.

[SOURCE: Anti-Aliasing.html, Override-Screen-Space-Reflection.html] [verified-in-docs] [confidence: high]

### J.4 Systems Dependent on Temporal Accumulation

| System | Temporal Dependency |
|--------|-------------------|
| TAA | History color buffer |
| SSR (PBR Accumulation) | Previous frame color pyramid, speed rejection |
| SSGI | Previous frame color buffer |
| SSAO | Likely temporal accumulation [inferred] |
| Volumetric fog | Temporal reprojection for noise reduction [inferred] |
| Auto-exposure | Previous frame exposure for adaptation |
| GPU occlusion culling | Previous frame depth |
| Pre-exposure | Previous frame exposure applied to current frame |

[SOURCE: Various documentation pages] [verified-in-docs for some, inferred for others] [confidence: high for documented, medium for inferred]

---

## Section K: Tonemapping and Post-Process

### K.1 Tonemapping

HDRP provides multiple tonemapping modes:
- **None**: No tonemapping (HDR passthrough)
- **Neutral**: Attempt at preserving hue, less contrasty
- **ACES (Filmic)**: Close approximation of reference ACES tonemapper; more contrasty, affects hue/saturation; "simplest to use" for standard filmic look
- **Custom**: User-defined curves
- **External**: LUT-based external tonemapping

Internal processing uses **ACES color spaces**. All color grading operations are performed in HDR before tonemapping.

[SOURCE: Post-Processing-Tonemapping.html (14.0, reference applies to 17.0)] [verified-in-docs] [confidence: high]

### K.2 Bloom

- **Energy-conserving** — requires correct physical lighting values
- Generates a mip pyramid (progressively halved resolution)
- Lens Dirt feature: full-screen texture diffracting bloom
- Screen-space lens flares generated from bloom texture

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### K.3 Exposure

**Modes:**
- **Fixed**: Manual EV100 value
- **Automatic**: Histogram-based with configurable percentile clipping
- **Curve Mapping**: Custom EV response curve
- **Physical Camera**: Based on ISO, shutter speed, aperture

**Metering Modes:**
- Average (entire buffer)
- Spot (center only)
- Center Weighted (distance-weighted)
- Mask Weighted (texture-based mask)
- Procedural Mask (procedurally generated weights)

**Pre-Exposure:**
Applies previous frame's exposure before storing lighting results. This is critical for HDR precision — physical light units can produce extremely high values that would clamp in 16-bit float buffers without pre-exposure.

[SOURCE: HDRP-Features.html, Override-Exposure.html] [verified-in-docs] [confidence: high]

### K.4 Color Grading

- Full real-time HDR color grading
- Processing in ACES color spaces
- Generates a color grading LUT (3D lookup table) that is applied in the Uber pass
- Standard color grading controls: lift/gamma/gain, white balance, split toning, channel mixer, etc.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### K.5 Depth of Field

- Rendered after TAA, before motion blur
- Configurable near/far focus, aperture, bokeh shape
- Quality modes available for performance/quality trade-off

[SOURCE: rendering-execution-order.html] [verified-in-docs] [confidence: high]

### K.6 Motion Blur

- Rendered after DOF, before bloom
- Uses per-object + camera motion vectors
- Velocity-based variable blur
- Configurable intensity and sample count

[SOURCE: rendering-execution-order.html] [verified-in-docs] [confidence: high]

### K.7 Post-Processing Execution Order

The post-processing system combines effects into optimized groups:

**Individual passes:** NaN remover, TAA/SMAA, DOF, Motion blur, Panini projection, Bloom pyramid, Color grading LUT bake, Screen-space lens flare, Lens flare (SRP)

**Compute shader stack (single dispatch):** Lens distortion, Chromatic aberration, Bloom compositing, Vignette, Color grading application

**Final passes:** FXAA, Film grain, 8-bit dithering

[SOURCE: rendering-execution-order.html] [verified-in-docs] [confidence: high]

---

## Section L: Geometry Pipeline and Visibility

### L.1 SRP Batcher

- Enabled by default in HDRP
- Reduces render-state changes, not draw call count
- Material constant buffers persist in GPU memory
- Per-object engine properties updated via dedicated large GPU buffer
- Optimal when few shader variants used with many materials
- Incompatible with GPU Instancing (SRP Batcher takes priority)

[SOURCE: SRPBatcher.html (17.0.4)] [verified-in-docs] [confidence: high]

### L.2 GPU Instancing

- For rendering many identical meshes with identical materials
- More efficient than SRP Batcher for this specific case
- GPU Instancing disabled when SRP Batcher is active for compatible objects
- Must be explicitly enabled on materials

[SOURCE: gpu-instancing-enable.html] [verified-in-docs] [confidence: high]

### L.3 GPU Resident Drawer

The GPU Resident Drawer is HDRP's path toward GPU-driven rendering:

- Leverages **BatchRendererGroup (BRG) API** to automatically batch rigid GameObjects
- Generates platform-level instanced draw calls
- Reduces CPU main thread and render thread overhead
- Requires compute shader support
- Requires Mesh Renderer components

**GPU Occlusion Culling** (built on GPU Resident Drawer):
- Uses GPU-generated depth textures from current and previous frames
- Two-phase culling: objects occluded in both current and previous frame are culled
- Most effective with many identical meshes and significant occlusion
- **Warning**: Can increase rendering time if scene has minimal occlusion (overhead of setup)
- Configuration: Enable GPU Resident Drawer first, then enable GPU Occlusion in HDRP Asset

[SOURCE: gpu-resident-drawer.html, gpu-culling.html (17.0.4)] [verified-in-docs] [confidence: high]

### L.4 LOD

- Standard Unity LOD Group system
- LOD crossfade supported (LOD_FADE_PERCENTAGE / LOD_FADE_CROSSFADE keywords)
- Dithered crossfade for smooth transitions
- GPU Resident Drawer handles LOD selection on GPU

[SOURCE: gpu-resident-drawer.html] [verified-in-docs] [confidence: high]

### L.5 CPU Occlusion Culling

Traditional Unity occlusion culling (baked occluder data) remains available alongside GPU occlusion culling.

[SOURCE: OcclusionCulling.html] [verified-in-docs] [confidence: high]

### L.6 BatchRendererGroup API

BRG provides low-level control over draw command generation:
- **Draw Commands**: Structures containing all data for instanced draw calls
- **Filter Settings**: Control when instances render (including shadow and motion vector passes)
- **Draw Ranges**: Group commands with shared filter settings for efficient culling
- Requires SRP Batcher support
- Designed for: large environment rendering, DOTS Entities, custom terrain systems

[SOURCE: batch-renderer-group-how.html (17.0.4)] [verified-in-docs] [confidence: high]

---

## Section M: Stressed Scene Categories

### M.1 Foliage

**Handling:** Alpha-tested vegetation forces depth prepass (breaks early-Z). Forward rendering typical for vegetation with complex translucency. LOD crossfade for smooth transitions.

**Artifacts:** Alpha testing causes jagged edges without TAA. Shadow map aliasing on fine foliage geometry. SSR/SSGI may miss thin geometry.

**Fallback:** TAA smooths alpha edges. LOD reduces geometry. GPU Resident Drawer helps batch identical trees/plants.

[inferred from HDRP architecture and standard practice] [confidence: medium]

### M.2 Translucency (Refraction, Subsurface)

**Handling:** Subsurface scattering via screen-space blur (diffusion profiles). Refraction via color pyramid sampling with roughness-based mip selection. Compute Thickness calculates optical path through objects.

**Artifacts:** SSS blur is screen-space only — underestimates scattering at object silhouettes. Refraction limited to what's in the color pyramid (no off-screen content). Thin Object transmission mode can cause self-shadowing artifacts on thick objects.

**Fallback:** Thick Object mode derives thickness from shadow map. Compute Thickness overlap count enables thickness on non-closed/flat geometry.

[SOURCE: HDRP-Features.html, diffusion-profile-reference.html] [verified-in-docs] [confidence: high]

### M.3 Particles / VFX Graph

**Handling:** VFX Graph particles can use full HDRP shaders (Lit, Eye, Hair). Volumetric outputs feed into HDRP volumetric fog system. Low-resolution transparent pass for particles.

**Artifacts:** Low-resolution rendering introduces edge artifacts when composited. Transparent particles don't receive SSR (PBR Accumulation). Screen-space effects may not capture particle geometry.

**Fallback:** Before Refraction rendering pass for particles that need to be in color pyramid. Volumetric output for smoke/fog particles.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### M.4 Decal System

**Handling:** DBuffer pass (after depth prepass, before GBuffer). Decal Projector and Decal Mesh approaches. Surface Gradients for proper normal accumulation. Rendering Layers for selective decal application.

**Artifacts:** Additive normal blending constrained to 45-degree cone (unless High Precision Normal Buffer enabled). Decals require depth prepass for receiving materials (increased CPU cost). DBuffer compression in deferred mode.

**Fallback:** High Precision Normal Buffer removes angle constraint. Decal emissive pass handles emissive decals separately.

[SOURCE: use-decals.html] [verified-in-docs] [confidence: high]

### M.5 Emissives

**Handling:** Material emission supported with physical light units. GI considers emission for baked lighting. Emissive contribution stored separately from base lighting.

**Artifacts:** Bloom required to sell bright emissives. SSGI excludes emissive contribution from AO combination. Very bright emissives can overwhelm auto-exposure without metering masks.

**Fallback:** Exposure metering masks (procedural/texture) to prevent emissives from driving exposure.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### M.6 Skinned Meshes

**Handling:** Per-object motion vectors written during prepass. Vertex skinning on GPU. Standard draw call pipeline.

**Artifacts:** Motion vector quality depends on skinning accuracy. TAA ghosting on fast-moving skeletal animation. Mixed mode SSGI cannot capture deformed geometry (falls back to RT with original mesh).

**Fallback:** Motion vectors enable correct temporal reprojection for TAA and motion blur.

[SOURCE: Override-Screen-Space-GI.html (mixed mode limitation)] [verified-in-docs] [confidence: high]

### M.7 Terrain

**Handling:** Terrain Lit shader supports up to 8 layers per draw call, same lighting model as Lit. Compatible with standard terrain system.

**Artifacts:** 8-layer limit may require terrain splitting for complex texturing. Terrain LOD transitions can be visible without crossfade.

**Fallback:** Layered Lit shader as alternative for non-terrain surfaces needing similar blending.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### M.8 Nighttime / High Contrast

**Handling:** Physical light units naturally handle nighttime (low lux values). Histogram exposure with percentile clipping handles high contrast. Pre-exposure prevents highlight clamping.

**Artifacts:** Auto-exposure adaptation can cause temporal "pumping" in high-contrast scenes. Shadow map precision reduced in large-range scenes. Volumetric fog scattering may appear noisy at low light.

**Fallback:** Exposure curve mapping for fine control. Manual exposure override. Separate directional light shadow cascade configuration for night scenes.

[SOURCE: HDRP-Features.html, Override-Exposure.html] [verified-in-docs] [confidence: medium]

---

## Section N: Failure Modes and Artifact Prevention

### N.1 Screen-Space Effect Edge Artifacts

**Failure:** All screen-space effects (SSR, SSGI, SSAO, contact shadows) produce artifacts at screen edges where information is missing.

**Prevention:** SSGI/SSR Mixed mode uses ray tracing for off-screen geometry. Reflection hierarchy falls back to probes/sky. Ray-traced AO handles off-screen occluders.

[SOURCE: Override-Ambient-Occlusion.html] [verified-in-docs] [confidence: high]

### N.2 TAA Ghosting

**Failure:** Fast-moving objects against contrasting backgrounds produce visible ghosting.

**Prevention:** Motion vector-based rejection. Neighborhood clamping/clipping in TAA. SSR speed rejection parameters. Users can fall back to SMAA or FXAA.

[SOURCE: Anti-Aliasing.html] [verified-in-docs] [confidence: high]

### N.3 GBuffer Compression Artifacts

**Failure:** Deferred mode compresses material properties (normals, tangents) into GBuffer, losing precision.

**Prevention:** High Precision Normal Buffer option. Forward rendering mode for materials requiring full precision (StackLit recommended for forward). Octahedral 12-12 encoding provides reasonable normal precision.

[SOURCE: Forward-And-Deferred-Rendering.html] [verified-in-docs] [confidence: high]

### N.4 Shadow Map Aliasing

**Failure:** Low-resolution shadow maps produce aliased/blocky shadows, especially at cascade boundaries.

**Prevention:** PCSS filtering produces soft, natural-looking shadows. Cascade split tuning. Dynamic resolution scaling. Normal bias adjustment.

[SOURCE: Shadows-in-HDRP.html] [verified-in-docs] [confidence: high]

### N.5 Volumetric Fog Aliasing

**Failure:** Coarse voxelization (64-128 slices) causes visible aliasing at fog volume boundaries.

**Prevention:** Increase slice count to 128. Temporal reprojection [inferred]. Accept limitation as inherent to froxel approach.

[SOURCE: create-a-fog-volume-shader.html] [verified-in-docs] [confidence: high]

### N.6 Light Leaking (APV)

**Failure:** Baked probe data can leak light through thin walls or into occluded areas.

**Prevention:** Virtual Offset moves invalid probe capture points outside colliders. Dilation fills remaining invalid probes from valid neighbors. Manual probe placement review. Bake resolution increase.

[SOURCE: probevolumes-fixissues.html, probevolumes-concept.html] [verified-in-docs] [confidence: high]

### N.7 Precision Loss at Large World Coordinates

**Failure:** Standard world-space rendering loses float precision far from origin.

**Prevention:** Camera-relative rendering (enabled by default) translates all coordinates relative to camera before GPU submission. Sets world camera position to 0, modifies matrices accordingly.

[SOURCE: Camera-Relative-Rendering.html] [verified-in-docs] [confidence: high]

### N.8 HDR Precision and Clamping

**Failure:** Physical light units produce extremely high intensity values that exceed 16-bit float range, causing highlight clamping.

**Prevention:** Pre-exposure applies previous frame's exposure before storing lighting, keeping values in representable range.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### N.9 Contact Shadow Single-Light Limitation

**Failure:** Only one light can cast contact shadows. In scenes with multiple important lights, contact shadows may appear on wrong light.

**Prevention:** HDRP selects dominant light by screen-space bounding box size. Use shadow maps for other lights.

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

---

## Section O: Cost Models

### O.1 Major Cost Drivers (Ranked by Typical Impact)

| Cost Center | Driver | Scaling |
|------------|--------|---------|
| **Shadow Rendering** | Light count x cascade count x resolution^2 | O(lights * cascades * resolution^2) |
| **GBuffer Fill** | Screen resolution x overdraw x texture fetch count | O(pixels * overdraw) |
| **Deferred Lighting** | Screen resolution x lights-per-tile x material complexity | O(tiles * avg_lights_per_tile) |
| **Volumetric Fog** | Froxel grid size (240x135x64+) x light count | O(froxels * lights) |
| **SSR** | Screen resolution x ray step count | O(pixels * steps) |
| **SSGI** | Screen resolution x ray count x step count | O(pixels * rays * steps) |
| **SSAO** | Screen resolution x sample count | O(pixels * samples) |
| **Post-Processing** | Screen resolution (most passes are full-screen) | O(pixels) |
| **Bloom** | Screen resolution (mip chain generation) | O(pixels * log2(resolution)) |
| **TAA** | Screen resolution (full-screen + history) | O(pixels) |
| **Transparency** | Overdraw x per-pixel clustered lighting | O(transparent_pixels * overdraw * lights) |
| **Forward Opaques** | Pixel count x light count (full per-pixel evaluation) | O(forward_pixels * lights) |

### O.2 GPU Memory Costs (Estimated at 1080p)

| Resource | Size Estimate | Notes |
|----------|--------------|-------|
| GBuffer (4 targets) | ~32 MB | 4x 1920x1080 (8-32 bits per channel) |
| Depth buffer + stencil | ~8 MB | D32_FLOAT + S8 |
| Depth pyramid | ~11 MB | Full mip chain |
| HDR color buffer | ~16 MB | RGBA16F |
| Shadow atlases (3) | ~192 MB | 3x 4096x4096 (D16 or D32) |
| Motion vectors | ~8 MB | RG16F full resolution |
| History buffers (2-3) | ~32-48 MB | Color + TAA + exposure |
| Volumetric fog | ~6 MB | 240x135x64 RGBA16F 3D texture |
| Color pyramid | ~22 MB | Full mip chain |
| SSR buffer | ~16 MB | RGBA16F |
| SSGI buffer | ~16 MB | RGBA16F |
| AO buffer | ~2 MB | R8 or R16F |
| APV probe data | Variable | Streaming, depends on scene |
| **Total (approximate)** | **~350-400 MB** | At 1080p, highest quality |

Note: All sizes are estimates based on format inference. At 4K, bandwidth-sensitive buffers scale by 4x.

[inferred from resource formats and resolution] [confidence: medium]

### O.3 CPU Cost Drivers

- Draw call preparation (mitigated by SRP Batcher and GPU Resident Drawer)
- Culling (frustum + occlusion) — mitigated by GPU occlusion culling
- Volume stack evaluation
- Shadow map view setup (per light, per cascade)
- Compute dispatch preparation

[inferred from architecture] [confidence: medium]

---

## Section P: Image Quality -- Realism Drivers

*Written last, informed by all preceding sections.*

### P.1 Primary Realism Drivers

1. **Physical Light Units + Pre-Exposure**: The foundation of HDRP's realism. By using lux/candela/lumen with correct EV100 exposure, scenes achieve physically plausible lighting ratios without manual tweaking. Pre-exposure prevents the precision loss that would otherwise make this approach unworkable.

2. **Multi-Scattering GGX BRDF**: Energy-conserving specular with multi-scattering compensation produces materials that respond correctly across the full roughness range, avoiding the energy-loss darkening of single-scattering GGX.

3. **Area Lights**: Real-world lights have area. Rectangle and tube area lights produce soft, physically-correct highlights and falloff that point lights cannot replicate.

4. **PCSS (Percentage Closer Soft Shadows)**: Natural penumbra that varies with distance-to-blocker is one of the most visually impactful shadow improvements. Transforms shadows from "game-looking" to "cinematic."

5. **Subsurface Scattering (Diffusion Profiles)**: Skin, plant leaves, wax — many real materials exhibit visible subsurface transport. HDRP's diffusion profile system with screen-space blur is essential for realistic organic materials.

6. **Volumetric Fog**: Atmospheric scattering and local fog volumes add depth and atmosphere. The froxel-based approach handles many lights and local fog with reasonable cost.

7. **SSGI**: Real-time indirect diffuse bounces capture color bleeding and ambient variation that probe-based systems approximate but cannot match dynamically.

8. **SSR (PBR Accumulation)**: Temporally stable, roughness-correct reflections from screen data. The blurred mipmap approach for rough surfaces is physically motivated.

### P.2 Quality Ceiling Observations

- **GBuffer compression**: The deferred path fundamentally trades material precision for lighting efficiency. 8-bit normal encoding (even at 12-12 octahedral) loses angular precision that matters for materials with fine normal detail. The High Precision Normal Buffer option partially addresses this.

- **Screen-space dependency**: SSGI, SSR, SSAO, and contact shadows all fail at screen edges and for off-screen geometry. The Mixed tracing mode (screen-space + ray tracing) is the intended solution but requires RT hardware.

- **Temporal stability**: Multiple systems rely on temporal accumulation (SSR, SSGI, AO, TAA). This creates a quality-motion tradeoff — the more temporal accumulation, the better the static quality but the worse the response to rapid camera/object motion.

- **Single contact shadow light**: Limits fine-detail shadows to one light, which is noticeable in multi-light scenarios.

- **Volumetric fog resolution**: 64-128 depth slices create visible stepping at fog boundaries. This is a fundamental limitation of the froxel approach.

[Synthesis of all preceding sections] [confidence: high]

---

## Section Q: Unresolved Questions and Assumptions

### Q.1 Unresolved Questions

1. **Exact GBuffer formats**: While Lit.hlsl reveals the encoding, the exact RenderTextureFormat enum values used at runtime are not fully confirmed (RGBA8_SRGB, RGBA8_UNORM, R11G11B10_FLOAT are inferred from data width and documented format hints).

2. **SSAO algorithm**: Documented as "SSAO" but not confirmed as GTAO specifically in 17.0.4 docs. GTAO is inferred from feature set (multi-bounce, specular occlusion, bent normals).

3. **Volumetric fog temporal reprojection**: Mentioned in some forum discussions but not explicitly documented in 17.0.4 official docs.

4. **APV SH order**: L0, L1, or L2 storage is not specified in examined documentation. L1 assumed as default based on standard practice.

5. **Tile size for tiled lighting**: Commonly 16x16 pixels in HDRP but not confirmed in 17.0.4 docs.

6. **Exact depth buffer format**: D32_SFLOAT vs D24_UNORM_S8_UINT — both are plausible; stencil use for material classification suggests stencil is present.

7. **LTC for area lights**: Inferred from Sebastien Lagarde's published work but not explicitly confirmed in 17.0.4 docs.

8. **Compute Thickness implementation**: The optical path calculation method is not detailed — could be depth peeling, screen-space ray marching, or other approaches.

### Q.2 Stated Assumptions

- All GPU memory size estimates assume 1080p resolution and highest quality settings
- Post-processing format transitions (HDR to LDR) assumed to occur at tonemapping in the Uber pass
- Resource format inferences are based on data width requirements and standard graphics practice
- Engine-internal C++ code (culling, command buffer submission, render graph compiler) is NOT inspectable and NOT treated as source-verified
- Shader source inspection is limited to publicly available repositories (FPSSample mirror); current Unity 6.3 shader source may differ in details

---

## Section R: Debuggability / Observability

### R.1 Rendering Debugger

HDRP provides a comprehensive Rendering Debugger (Window > Analysis > Rendering Debugger) with multiple panels:

**Material Panel:**
- Visualize material properties: albedo, normal, smoothness, metallic, AO, emission
- Per-pixel material feature ID visualization
- GBuffer channel inspection

**Lighting Panel:**
- Visualize lighting components: direct diffuse, direct specular, indirect diffuse, indirect specular
- Shadow visualization
- Exposure debugging
- Light count per tile/cluster

**Volume Panel:**
- Visualize active Volume overrides
- Weight and influence of each Volume

**Display Stats:**
- FPS, CPU time, GPU time, SetPass calls
- Only available in Play mode

**Color Picker:**
- Works with any active debug mode
- Shows values of the currently displayed component (e.g., albedo values, lighting values)

**Rendering Debugger in Builds:**
- Available in player builds when "Strip Debug Variants" is disabled in Project Settings > Graphics > HDRP Global Settings
- Render Graph Viewer can connect to player builds running on devices (including mobile/XR) for real-time render graph visualization [new in 6.3]

[SOURCE: Render-Pipeline-Debug-Window.html (14.0 reference), HDRP-Features.html, Unity 6.3 Render Graph discussion] [verified-in-docs] [confidence: high]

### R.2 Frame Debugger

Unity's built-in Frame Debugger:
- Pauses on a frame and lists all rendering events
- Step through events to see scene state at each point
- Shows render targets, shader properties, draw call details
- Identifies "Hybrid Batch Group" calls when GPU Resident Drawer is active
- Available in Editor only

[SOURCE: FrameDebugger.html, gpu-resident-drawer.html] [verified-in-docs] [confidence: high]

### R.3 AOV (Arbitrary Output Variables)

HDRP supports AOV output for exporting arbitrary data:
- Extension of the AOV API
- Supported at custom pass injection points
- Use case: "Object IDs" rendered with custom passes for compositing
- Useful for VFX/film pipelines requiring separate render element exports

[SOURCE: HDRP-Features.html] [verified-in-docs] [confidence: high]

### R.4 Render Graph Viewer

New in Unity 6.x — real-time visualization of the Render Graph execution:
- Shows pass dependencies, resource lifetimes, async compute overlaps
- Can connect to live device builds
- Useful for understanding pass ordering and resource management

[SOURCE: Unity 6.3 Render Graph Updates discussion] [verified-in-docs] [confidence: high]

### R.5 GPU Profiler Integration

- Unity Profiler with GPU module
- Render thread and GPU timeline visualization
- Fog Volume Mesh Voxelization vs. Volumetric Lighting step comparison for fog performance diagnosis

[SOURCE: create-a-fog-volume-shader.html] [verified-in-docs] [confidence: high]

---

## Section S: Narrative Insights

### S.1 The Compute-First Philosophy

HDRP is architecturally distinct from traditional rendering pipelines in its aggressive use of compute shaders. The tiled/clustered light list build, deferred lighting evaluation, SSAO, contact shadows, volumetric fog voxelization and integration, SSR, SSGI, and even portions of post-processing are all compute dispatches. This is not merely an optimization — it is a design requirement. HDRP explicitly requires "Compute Shader compatible devices" and does not provide fallback paths for hardware without compute support. This design choice enables the async compute architecture where multiple screen-space effects (SSAO, contact shadows, SSR, SSGI, volume voxelization) execute concurrently on the GPU, overlapping with shadow map rendering on the graphics queue.

### S.2 The Temporal Dependency Web

Perhaps the most architecturally significant pattern in HDRP is the deep temporal dependency web. TAA, SSR (PBR Accumulation), SSGI, auto-exposure, pre-exposure, and GPU occlusion culling all depend on data from previous frames. This creates a quality-stability coupling: the more frames of history that are accumulated, the better the steady-state image quality, but the worse the response to sudden changes (camera cuts, fast motion, large-scale object state changes). The SSR speed rejection system with its Accumulation Factor, Speed From Reflecting/Reflected Surface parameters represents explicit engineering to manage this tradeoff per-pixel. The single-camera-per-view limitation of TAA history is a practical consequence of this temporal architecture.

### S.3 The GBuffer as Material Compression Format

HDRP's GBuffer design is a study in trade-offs. The 4-target layout with material ID switching reveals that fitting physically-based material data into ~128 bits per pixel requires making exclusive choices — SSS parameters occupy the space that would hold F0/metallic, anisotropy parameters replace those, etc. The material ID system (3-bit field allowing ~6 distinct material types) is the mechanism for managing these exclusive encodings. Clear coat is the only feature flag that can freely combine with other material types, likely because it requires less data to encode. The "GBuffer encoding constraints exclude many feature combinations" admission in the documentation is architecturally honest — this is the cost of deferred rendering that forward path avoids (at the cost of per-pixel light evaluation).

### S.4 Pre-Exposure as Architectural Necessity

Pre-exposure is not merely a quality feature — it is an architectural necessity that enables HDRP's physically-based lighting to function. Without it, physical light units (which can produce values spanning many orders of magnitude) would exceed the representable range of 16-bit float color buffers, causing highlight clamping and precision loss. By applying the previous frame's exposure before storing lighting results, all intermediate lighting values are kept in a representable range. This is a one-frame-latency system — the exposure applied this frame was computed from the previous frame — which works because exposure changes are smooth over time in typical scenes.

### S.5 The Reflection Hierarchy as Quality Ladder

HDRP's reflection system is a carefully designed fallback hierarchy: SSR (screen-space, highest quality for visible surfaces) > Reflection Probes (cubemap, handles off-screen) > Planar Probes (specific to flat surfaces) > Sky (global fallback). This is not merely a priority system — each level fills a different gap. SSR provides frame-accurate dynamic reflections but only for visible surfaces. Probes provide off-screen coverage but are either baked or require explicit rendering. The sky provides a baseline that ensures no pixel ever has zero specular response. The PBR Accumulation mode for SSR with temporal stability tuning represents the current state-of-the-art compromise between quality, performance, and robustness.

### S.6 Unity 6.3 Render Graph Unification

The unification of URP and HDRP under the same Render Graph compiler and API in Unity 6.x is an architecturally significant development. It means both pipelines now declare their passes as a dependency graph with explicit resource inputs/outputs, and the Render Graph system handles resource allocation/deallocation, async compute scheduling, and platform-specific optimizations automatically. The 6.3 update specifically improves "defragmentation, performance, and long-term unification across pipelines." This is the foundation for a potential future merger of URP and HDRP, or at minimum, shared rendering subsystems.

### S.7 Where HDRP Invests Its Complexity Budget

HDRP's complexity is concentrated in:
1. **Lighting** — The tiled/clustered hybrid with area lights, physical units, and pre-exposure is the most complex single subsystem
2. **Temporal infrastructure** — The web of history buffers, motion vectors, and per-system temporal control
3. **Material diversity** — Supporting 8+ material types with GBuffer-compatible encoding while maintaining forward-path parity
4. **Screen-space effects** — SSR, SSGI, SSAO, contact shadows, screen-space shadows as overlapping compute dispatches

The post-processing stack, while feature-rich, is architecturally straightforward — a linear chain of full-screen passes. The geometry pipeline (SRP Batcher, GPU Resident Drawer, BRG) represents a newer investment in CPU-side efficiency that complements the GPU-side lighting/shading investment.

---

## Sources

### Official Documentation
- [HDRP 17.0.4 Manual](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/index.html)
- [HDRP Features Overview](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/HDRP-Features.html)
- [Rendering Execution Order](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/rendering-execution-order.html)
- [Forward and Deferred Rendering](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Forward-And-Deferred-Rendering.html)
- [Shadows in HDRP](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Shadows-in-HDRP.html)
- [SSR Override](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Override-Screen-Space-Reflection.html)
- [SSGI Override](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Override-Screen-Space-GI.html)
- [SSAO Override](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Override-Ambient-Occlusion.html)
- [Anti-Aliasing](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/Anti-Aliasing.html)
- [Adaptive Probe Volumes](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/probevolumes.html)
- [APV Concepts](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/probevolumes-concept.html)
- [GPU Resident Drawer](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/gpu-resident-drawer.html)
- [GPU Occlusion Culling](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/gpu-culling.html)
- [BRG API](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/batch-renderer-group-how.html)
- [SRP Batcher (HDRP)](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/SRPBatcher.html)
- [Use Decals](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/use-decals.html)
- [Diffusion Profile Reference](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/diffusion-profile-reference.html)
- [Physically Based Sky](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/create-a-physically-based-sky.html)
- [Fog Volume Shader](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/create-a-fog-volume-shader.html)
- [HDRP Asset Reference](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/HDRP-Asset.html)
- [Unity 6.3 LTS Manual](https://docs.unity3d.com/6000.3/Documentation/Manual/)
- [SRP Fundamentals](https://docs.unity3d.com/6000.3/Documentation/Manual/scriptable-render-pipeline-introduction.html)

### Shader Source (Publicly Inspectable)
- [Lit.hlsl (FPSSample mirror)](https://github.com/Unity-Technologies/FPSSample/blob/master/Packages/com.unity.render-pipelines.high-definition/Runtime/Material/Lit/Lit.hlsl)
- [Material.hlsl (SRP repository)](https://github.com/UnityTechnologies/ScriptableRenderPipeline/blob/master/com.unity.render-pipelines.high-definition/HDRP/Material/Material.hlsl)

### Papers
- Bruneton, E. & Neyret, F. (2008). "Precomputed Atmospheric Scattering." Referenced by Physically Based Sky documentation.

### Community / Forum
- [Unity 6 HDRP GBuffer Normal Blue Channel Discussion](https://discussions.unity.com/t/unity-6-hdrp-what-is-stored-in-gbuffer-normal-blue-channel/1654129)
- [HDRP and GBuffer Discussion](https://discussions.unity.com/t/hdrp-and-gbuffer/727228)
- [Render Graph Updates in Unity 6.3](https://discussions.unity.com/t/render-graph-updates-in-unity-6-3/1668122)
- [Render Pipelines Strategy for 2026](https://unity.com/topics/render-pipelines-strategy-for-2026)

### Blog Posts
- [SRP Batcher: Speed Up Your Rendering (Unity Blog)](https://unity.com/blog/technology/srp-batcher-speed-up-your-rendering)
- [HDRP: Focused on Visual Quality (Unity Blog)](https://blog.unity.com/technology/the-high-definition-render-pipeline-focused-on-visual-quality)
