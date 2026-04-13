# Phase 3: Canonical Pipeline Map

```
Phase:          3 (Final Deliverables)
Scope:          Cross-engine consensus rendering pipeline with divergence analysis
Target:         High-end visceral realism at RTS/isometric distance
Sources:        synthesis-architecture.md (Phase 2), all Phase 1 engine reports
Engines:        Godot 4.6.2 (G), Filament v1.70.2 (F), Unreal 5.7 (U), O3DE 25.10.2 (O), Unity HDRP 6.3 LTS (H)
Date:           2026-04-02
```

---

## How to Read This Map

- **UNIVERSAL** -- Present in all five engines. These stages form the structural consensus of modern real-time rendering.
- **COMMON** -- Present in 3-4 engines. Widely adopted but not fully universal.
- **OPTIONAL** -- Present in 1-2 engines or disabled by default.
- **DIVERGENCE** markers indicate where engines make fundamentally different architectural choices.
- Engine abbreviations: G=Godot, F=Filament, U=Unreal, O=O3DE, H=Unity HDRP.

---

## Complete Canonical Pipeline

```
FRAME START
    |
    v
=== STAGE 1: SCENE PREPARATION ===                                  [UNIVERSAL]
|   CPU: frustum culling, LOD selection, draw list generation
|   All engines: CPU-side scene traversal and instance visibility
|   DIVERGENCE: G/F = brute-force linear iteration (O(n) per instance)
|               O = octree-based spatial culling (O(log n))
|               U/H = CPU coarse pass + GPU fine culling
    |
    v
+-- STAGE 2: ANIMATION PREPROCESSING --+                            [COMMON: 3/5]
|   Compute: skinning, morph targets                                 U, O, H
|   (G/F: implicit in vertex shader, not a separate pre-pass)
    |
    v
=== STAGE 3: DEPTH / VISIBILITY ===                                 [UNIVERSAL]
|
|   DIVERGENCE POINT: Three paths diverge here
|
|   [FORWARD PATH: G, F, O]
|       Depth Pre-Pass:
|           G: optional DEPTH / DEPTH_NORMAL_ROUGHNESS modes
|           F: Structure Pass at 0.5x resolution (SSAO only)
|           O: DepthPrePass parent (DepthMSAA -> Resolve -> Linear)
|
|   [DEFERRED PATH: H]
|       Prepass: depth + octahedral normal + smoothness + motion vectors
|       -> DBuffer Decals (after depth, before GBuffer)
|       -> GBuffer fill (basecolor, normal+roughness, material-dep, baked diffuse)
|       -> Depth Pyramid (HZB mip chain for GPU occlusion culling)
|
|   [VISIBILITY BUFFER PATH: U]
|       Nanite: Instance Cull -> Cluster Cull + LOD Selection
|           -> Raster Pass 1 (software raster small tri + hardware raster large)
|           -> HZB Build
|           -> Occlusion Cull Pass 2 (against new HZB)
|           -> Raster Pass 2
|           -> HZB Rebuild
|       Non-Nanite: traditional Depth PrePass
|       -> DBuffer Decals (after PrePass)
|       -> Material Classify (bin pixels by material ID)
|       -> Emit GBuffer (compute dispatch per material bin)
|       -> Non-Nanite Base Pass (traditional GBuffer fill)
    |
    v
+-- STAGE 4: MOTION VECTORS --+                                     [COMMON: 4/5]
|   Camera MV: fullscreen depth reprojection (all except F)
|   + Per-Object MV: skinned/animated objects
|   F: camera-only reprojection matrix (no per-pixel MV)
|
|   DIVERGENCE: U = per-pixel MV embedded in base pass / Nanite emit
|               G = separate RENDER_LIST_MOTION post-opaque pass
|               O = dedicated MotionVectorPass parent (camera + mesh)
|               H = combined with prepass (depth + normal + MV in one pass)
    |
    v
=== STAGE 5: LIGHT CULLING ===                                      [UNIVERSAL]
|   Build per-tile/cluster/froxel light index lists from depth + lights
|
|   DIVERGENCE: F = CPU-side (job system froxelizer -> UBO upload)
|               G = GPU (raster proxy geometry + compute store)
|               O = GPU compute (TilePrepare -> LightCulling -> Remap)
|               H = GPU compute hybrid (2D tiles for deferred opaques,
|                   3D clusters for transparents/volumetrics)
|               U = GPU compute (frustum 3D grid; MegaLights importance sampling)
    |
    v
=== STAGE 6: SHADOW MAPS ===                                        [UNIVERSAL]
|   Directional: CSM in all engines (2-4 cascades typical)
|   Positional: atlas-based storage in all engines
|
|   DIVERGENCE: U = Virtual Shadow Maps (demand-paged 128x128 tiles,
|                   16K virtual resolution, Nanite-rasterized, cached indefinitely)
|               O = ESM post-processing on depth shadows (no PCSS)
|               H = separate atlases per light type (dir/punctual/area)
|               G = quadrant-subdivided positional shadow atlas
|               F = 2D array texture atlas (up to 64 layers)
|
|   OPTIONAL: Fullscreen shadow buffer [U, O, H]
|   OPTIONAL: Screen-space shadows [H]
|   OPTIONAL: Contact shadows [F (SSCT), U, H]
    |
    v
+-- STAGE 7: GI PROCESSING --+                                      [COMMON: 4/5]
|   Compute indirect diffuse lighting
|
|   DIVERGENCE: G = SDFGI cascade update / VoxelGI probe lookup (compute)
|               U = Lumen Screen Probe Gather (trace + accumulate + surface cache)
|               O = DiffuseProbeGrid RT probes (fullscreen irradiance apply)
|               H = SSGI (async compute, screen-space / HWRT trace)
|               F = IBL evaluated inline during forward shading (no separate pass)
    |
    v
+-- STAGE 8: SCREEN-SPACE EFFECTS (pre-lighting) --+                [COMMON]
|
|   SSAO: [UNIVERSAL: 5/5 engines]
|       G: ASSAO-based deinterleaved, half-res compute
|       F: SAO or GTAO, quality 7-32 samples, 0.5x resolution
|       U: GTAO, optional temporal filter
|       O: half-res R8_UNORM compute -> blur -> upsample -> modulate
|       H: async compute, multi-bounce AO + specular occlusion
|
|   SSR: [COMMON: 5/5 have it, but timing and defaults vary]
|       G: Hi-Z ray march, before opaque pass, reads previous frame color
|       F: McGuire-Mara 2014, before color pass, reads previous frame
|       U: Lumen screen traces, AFTER direct lighting (reads current lit data)
|       O: multi-pass (trace+blur+filter+composite), disabled by default
|       H: async compute before deferred lighting, two algorithms
|
|   SSIL: [OPTIONAL: G only]
|       G: reads previous frame color for one-bounce indirect
    |
    v
=== STAGE 9: OPAQUE LIGHTING ===                                    [UNIVERSAL]
|
|   DIVERGENCE POINT: Three lighting evaluation models
|
|   [FORWARD INLINE: G, F]
|       G: cluster lookup -> light loop (all lights) -> GI texture sample
|          -> fog apply -> output to single HDR target
|       F: froxel lookup -> light loop (max 256 lights) -> IBL -> fog
|          -> output to single HDR target
|
|   [FORWARD + DEFERRED COMPOSITION: O]
|       O: tile lookup -> light loop -> split to Diffuse/Specular targets
|          -> DiffuseGlobalFullscreen (apply probe grid irradiance)
|          -> Reflections (SSR + probes)
|          -> SSAO modulate
|          -> SSS (compute, within OpaquePass)
|          -> Merge (combine Diffuse + Specular into final HDR)
|
|   [DEFERRED COMPUTE: H]
|       H: compute shader per-tile evaluates all lights for G-buffer pixels
|          -> Forward Opaques (StackLit, Hair, Fabric, Eye)
|          -> Decal Emissive
|          -> SSS (screen-space blur with diffusion profiles)
|          -> Sky rendering
|
|   [DEFERRED + STOCHASTIC: U]
|       Traditional: fullscreen pass per shadowed light + batched simple lights
|       MegaLights (5.7 beta): stochastic importance sampling, fixed rays/pixel
|       -> Lumen GI integration (screen probe gather result applied)
|       -> Lumen Reflections (screen trace + SDF/HWRT + surface cache)
    |
    v
+-- STAGE 10: SUBSURFACE SCATTERING --+                             [COMMON: 4/5]
|   Screen-space blur post-lighting
|   G: screen-space SSS blur (SSS strength + transmittance)
|   U: screen-space SSS with Diffusion Profiles
|   O: ScreenSpaceSubsurfaceScatteringCS (compute, within OpaquePass)
|   H: screen-space SSS with Diffusion Profiles (configurable kernel)
|   F: subsurface handled inline in forward shader (wrap diffuse + IBL)
    |
    v
=== STAGE 11: SKY / ATMOSPHERE ===                                  [UNIVERSAL]
|   Rendered into color buffer at infinite depth (depth = 1.0 or 0.0 reverse-Z)
|   OPTIONAL: Physically-based atmosphere (O Bruneton LUTs, H PBS, U sky atmosphere)
|   OPTIONAL: Volumetric clouds (U, H)
    |
    v
+-- STAGE 12: VOLUMETRIC FOG --+                                    [COMMON: 3/5]
|   Froxel-based compute: inject -> scatter -> integrate
|   G: 128^3 3D texture, temporal filtering, light/shadow/GI integration
|   U: froxel injection + scattering + integration, temporal reprojection,
|      particle injection via Niagara
|   H: 240x135x64 default, Volume Voxelization + Volumetric Lighting
|
|   DIVERGENCE: F = analytical distance/height fog (no volumetric ray march)
|               O = DeferredFog height-based (disabled by default)
    |
    v
=== STAGE 13: TRANSPARENT PASS ===                                  [UNIVERSAL]
|   Back-to-front sorted alpha blending (per-object sort in all engines)
|   Same lighting resources as opaque (cluster/tile light lists, shadows)
|   No OIT in any engine's default pipeline
|
|   OPTIONAL: Screen-space refraction [F, H (color pyramid)]
|   OPTIONAL: Translucent lighting volume [U (3D pyramid texture)]
|   OPTIONAL: Water system [H (dedicated sub-pass)]
    |
    v
+-- STAGE 14: FRAMEBUFFER COPY FOR TEMPORAL --+                     [COMMON: 3/5]
|   Copy current-frame color for next frame's SSR/SSIL/SSGI               G, F, H
    |
    v
=== STAGE 15: TEMPORAL UPSCALE / TAA ===                            [UNIVERSAL]
|   Jittered sub-pixel accumulation with history reprojection
|
|   DIVERGENCE: U = TSR (history resurrection, temporal upscale, multi-frame
|                   Texture2DArray, per-pixel Temporal Responsiveness)
|               G = FSR2 / custom TAA / MetalFX Temporal (user-selected)
|               F = custom TAA (camera-only reprojection, no per-pixel MV)
|               O = custom TAA (disabled by default; MSAA 2x is default AA)
|               H = TAA (neighborhood clamping; incompatible with MSAA)
    |
    v
=== STAGE 16: POST-PROCESSING (HDR) ===                             [UNIVERSAL]
|   All effects operate in HDR space before tonemapping
|
|   DOF: [COMMON: 5/5 engines have it]
|       U: Cinematic DOF (post-TSR, at output resolution)
|       H: after TAA, before motion blur
|       G: bokeh DOF (compute or raster)
|       O: tile-based DOF (6 sub-passes)
|       F: multi-pass physically-based DOF (anamorphic bokeh)
|
|   Motion Blur: [OPTIONAL: 3/5 engines]
|       U: per-object + camera (velocity buffer, variable samples)
|       O: tile-based multi-pass compute
|       H: per-object + camera (after DOF)
|       G, F: absent
|
|   Bloom: [UNIVERSAL: 5/5 engines]
|       Progressive downsample -> Gaussian blur -> upsample composite
|       H: energy-conserving + lens dirt + screen-space lens flares
|       U: standard Gaussian + FFT Convolution (artistic kernel)
|
|   Auto Exposure: [COMMON: 4/5 engines built-in]
|       U, H: histogram 64-bin with temporal adaptation
|       G, O: luminance mip reduction with temporal adaptation
|       F: application-driven (provides EV100 math utilities only)
|
|   Tonemapping: [UNIVERSAL: 5/5 engines]
|       ACES variants available in all engines
|       G adds AgX (hue-stable); F adds PBR Neutral, GT7
|       All: baked into 3D color grading LUT
    |
    v
+-- STAGE 17: POST-PROCESSING (LDR) --+                             [COMMON]
|   FXAA / SMAA (spatial AA on LDR output)
|   OPTIONAL: Film grain [O, H]
|   OPTIONAL: Chromatic aberration [O, H]
|   OPTIONAL: Vignette [O, H]
|   OPTIONAL: Spatial upscale (FSR1) [G, F]
    |
    v
=== STAGE 18: UI / DEBUG / PRESENT ===                              [UNIVERSAL]
|   UI overlay -> Debug visualization -> Swapchain present
    |
FRAME END
```

---

## Per-Stage Analysis

### Stage 1: Scene Preparation [UNIVERSAL]

**What it does:** CPU-side traversal of the scene graph to determine which objects are potentially visible, select LOD levels, and generate sorted draw lists for GPU submission.

**Which engines include it:** All five. This is the entry point to every frame.

**Why it exists:** The GPU cannot efficiently determine what to render without some CPU-side filtering. Even GPU-driven engines (Unreal, Unity) perform coarse CPU-side culling before handing off to GPU fine culling.

**What it produces:** Sorted draw lists (render lists) organized by material state, depth, and pass type.

**Divergence analysis:**
- G and F use brute-force linear iteration over all objects (O(n)). Filament applies SIMD batching (8 AABBs per check). This works for moderate scene sizes but imposes a hard CPU ceiling at high instance counts.
- O uses an octree spatial structure (O(log n)), which scales better but requires maintaining the tree structure.
- U and H offload fine-grained culling to the GPU (compute shader), using CPU only for coarse passes. This is the scalability frontier -- GPU culling removes the CPU as the per-object bottleneck.

**Confidence: HIGH** -- 5/5 engines verified.

---

### Stage 3: Depth / Visibility [UNIVERSAL]

**What it does:** Produces depth information for the visible scene before any lighting evaluation. This is the single most important prerequisite stage -- nearly every subsequent screen-space effect depends on having depth data.

**Which engines include it:** All five, but through three different paths.

**Why it exists:** Early depth enables early-Z rejection (avoiding redundant fragment shading), feeds screen-space effects (SSAO, SSR, contact shadows), provides depth bounds for light culling, and establishes the HZB for GPU occlusion culling.

**What it produces:** At minimum: depth buffer. Optionally: normals, roughness, motion vectors (H), or a visibility buffer (U).

**The three paths represent the deepest architectural split in the pipeline:**

- **Forward Pre-Pass (G, F, O):** A geometry-only pass writing depth (and optionally normals/roughness). Lightweight. Godot can operate without it entirely for simple scenes.

- **Deferred Prepass + GBuffer (H):** Writes depth, normals, smoothness, and motion vectors in the prepass, then fills the full G-buffer. Maximum data extraction from geometry traversal.

- **Visibility Buffer (U):** Nanite rasterizes to a compact VisBuffer (ClusterID + TriangleID + Depth), then a separate compute pass fills the G-buffer per material bin. Decouples rasterization from material evaluation, ensuring each pixel is shaded exactly once.

**Why engines chose differently:** Forward engines want minimal prepass overhead. Deferred engines want maximum data from a single geometry traversal. Unreal's visibility buffer approach uniquely enables GPU-driven material dispatch.

**Confidence: HIGH** -- 5/5 engines verified.

---

### Stage 5: Light Culling [UNIVERSAL]

**What it does:** Determines which lights affect which screen regions, building per-tile/cluster/froxel index lists so the lighting pass only evaluates relevant lights per pixel.

**Why it exists:** Without light culling, every pixel would evaluate every light. Cost would scale as O(pixels x lights), which is untenable for scenes with more than a handful of lights.

**Divergence analysis:**
- F is the only engine with CPU-side light culling (froxelizer on job system, uploaded as UBOs). This reflects mobile-first design where compute shaders may be slow. Hard-limited to 256 lights (8-bit froxel indices).
- G uses a two-step GPU approach: raster proxy geometry into cluster grid, then compute store pass. Up to 512 cluster elements shared across types.
- O and H use GPU compute exclusively. H uses a hybrid approach: 2D tiles for deferred opaques (simpler), 3D clusters for transparents/volumetrics (depth-aware).
- U is moving toward MegaLights (stochastic importance sampling), which bypasses traditional light culling entirely by sampling a fixed ray budget per pixel regardless of light count.

**Confidence: HIGH** -- 5/5 engines verified.

---

### Stage 6: Shadow Maps [UNIVERSAL]

**What it does:** Renders the scene from each light's perspective to produce depth maps used for shadow evaluation during lighting.

**Divergence analysis:**
- All five engines use CSM for directional lights and atlas-based storage for positional lights. This is fully convergent.
- U replaces traditional CSM with Virtual Shadow Maps (VSM): a demand-paged system with 128x128 texel pages at 16K virtual resolution per clipmap level, rasterized by Nanite, and cached indefinitely for static geometry. This is architecturally unique and requires Nanite infrastructure.
- O applies ESM (exponential shadow maps) post-processing, which provides soft shadows but lacks the contact-hardening penumbra of PCSS.
- G, F, and H offer PCSS with contact-hardening penumbra (blocker search + variable-width PCF).
- Contact shadows (screen-space depth ray march for fine self-shadowing) are implemented by U, F (SSCT), and H. G and O lack them.

**Confidence: HIGH** -- 5/5 engines verified.

---

### Stage 7: GI Processing [COMMON: 4/5]

**What it does:** Computes indirect diffuse lighting (light that has bounced at least once before reaching the pixel).

**Why it exists:** Without GI, shadowed areas receive only flat ambient light. GI provides the color bleeding, ambient occlusion fill, and directional ambient that make scenes look three-dimensional.

**Divergence analysis (the widest quality gap between engines):**
- U (Lumen): screen probes + surface cache + SDF/HWRT tracing. Multi-bounce, responds to destruction and time-of-day. Temporal-dependent. The gold standard for real-time dynamic GI.
- G (SDFGI): cascaded SDF volumes with octahedral probes, incremental update. No RT hardware required. Multi-frame convergence. Remarkably capable for an open-source engine.
- O (DiffuseProbeGrid): RTXGI-based hardware RT probes with relocation/classification. High quality when available. Hard RT dependency with no software fallback.
- H (SSGI): screen-space ray marching with optional HWRT for off-screen. Replaces all baked GI when active. Limited to screen-visible bounces.
- F: No GI processing pass. IBL (single cubemap + SH) is the sole indirect lighting source, evaluated inline during forward shading.

**Confidence: HIGH** -- 5/5 engines verified. This is the largest quality differentiator across engines.

---

### Stage 9: Opaque Lighting [UNIVERSAL]

**What it does:** Evaluates all direct and indirect lighting for opaque surfaces.

**Why engines chose differently:** Forward engines evaluate materials and all lights together in a single pass, which is simple but re-evaluates overdraw. Deferred engines separate geometry from lighting, which is more efficient for many-light scenes but requires the G-buffer bandwidth overhead. Unreal's compute-based material dispatch from the visibility buffer is a hybrid that evaluates each visible pixel exactly once.

**Confidence: HIGH** -- 5/5 engines verified.

---

### Stage 12: Volumetric Fog [COMMON: 3/5]

**What it does:** Simulates light scattering through participating media (fog, dust, haze) using a 3D froxel grid.

**Why only 3/5:** Froxel-based volumetric fog requires significant GPU resources (3D texture allocation, compute passes, temporal history). Filament targets mobile where this cost is prohibitive. O3DE's height-based fog is simpler and disabled by default.

**What it produces:** Per-pixel inscatter and transmittance values composited into the scene color.

**Confidence: HIGH** -- 3/5 engines with froxel fog verified; 2/5 engines with simpler fog verified.

---

### Stage 15: Temporal Upscale / TAA [UNIVERSAL]

**What it does:** Accumulates jittered sub-pixel samples across frames to produce anti-aliased output, optionally at a higher resolution than the rendering resolution.

**This is the second deepest divergence point in the pipeline:**
- U designs the entire pipeline around TSR as the default temporal upscaler. Rendering at reduced resolution (50-75%) is the expected mode. History resurrection (Texture2DArray of older frames) addresses disocclusion.
- H uses TAA as the default but relies on DLSS for temporal upscaling (external integration).
- G offers FSR2 (AMD open-source temporal upscaler) as an alternative to custom TAA.
- O defaults to MSAA 2x with TAA disabled -- the only engine where temporal accumulation is not the expected baseline.
- F uses TAA with camera-only reprojection (no per-pixel motion vectors), causing guaranteed ghosting on dynamic objects.

**Confidence: HIGH** -- 5/5 engines verified.

---

## The Three Fundamental Divergence Points

### 1. Forward vs Deferred Geometry Path (Stage 3)
This is the deepest architectural split. It determines G-buffer existence, lighting pass structure, transparency handling, bandwidth profile, and material evaluation model. The choice is made once during engine design and shapes everything downstream. Forward engines (G, F, O) avoid G-buffer bandwidth; deferred engines (U, H) decouple geometry from lighting.

### 2. CPU-Driven vs GPU-Driven Visibility (Stage 1 + Stage 3)
This determines the scalability ceiling for scene complexity. CPU-driven engines (G, F, O) scale to thousands of instances. GPU-driven engines (U, H with GPU Resident Drawer) scale to millions. The GPU-driven path requires HZB, visibility buffers, and compute-based culling -- significantly more infrastructure that removes the CPU as a per-object bottleneck.

### 3. IBL-Only vs Dynamic GI (Stage 7)
This is the single largest visual quality differentiator. Filament uses IBL as its sole GI source. The other four engines provide some form of dynamic or baked GI. IBL-only produces correct ambient for uniform environments but incorrect ambient for spatially-varying scenes (indoors, overhangs, caves -- all common in a quarry).

---

## The Baseline Pipeline (Cross-Engine Consensus)

If one were to build a renderer based purely on what cross-engine evidence says is the established consensus for high-quality desktop real-time rendering, the baseline pipeline that emerges is:

1. CPU frustum culling with spatial acceleration structure
2. Depth pre-pass with optional normal/roughness export
3. Per-object motion vectors (camera + skinned mesh)
4. GPU compute light culling (clustered or tiled)
5. CSM shadows (4 cascades) with PCSS filtering + shadow atlas for positional lights
6. Real-time diffuse GI (implementation varies, but the need is consensus)
7. SSAO (half-res compute + bilateral blur)
8. SSR (hierarchical ray march against previous frame)
9. Opaque lighting evaluation (forward or deferred, engine-dependent)
10. Screen-space SSS for organic materials
11. Sky/atmosphere rendering at infinite depth
12. Froxel-based volumetric fog with temporal filtering
13. Back-to-front sorted transparent pass
14. TAA with Halton(2,3) jitter and neighborhood clamping
15. HDR post-processing: DOF -> bloom -> auto-exposure -> tonemapping via 3D LUT
16. Optional spatial AA (FXAA/SMAA) on LDR output
17. UI overlay and present

This represents the stages that cross-engine evidence identifies as having the strongest consensus support. The ordering is constrained by data dependencies. The implementation of each stage allows wide latitude, but the need for each stage is established by convergent evidence.
