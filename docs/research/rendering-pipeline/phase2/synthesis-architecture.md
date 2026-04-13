# Cross-Engine Pipeline Architecture Synthesis

Phase 2 output synthesized from five Phase 1 engine reports:
- Godot 4.6.2, Filament v1.70.2, Unreal Engine 5.7, O3DE 25.10.2, Unity HDRP 6.3 LTS

All claims trace back to Phase 1 reports using the format [Engine:Section] or [Engine:Section:PassName].

---

## 1. Renderer Type Comparison

### The Spectrum: Forward to Deferred

The five engines span the full forward-deferred spectrum, and the choice is never arbitrary -- it flows directly from each engine's design intent.

**Pure Forward:**
- **Filament** [Filament:A:Forward] uses a single-pass forward renderer with no G-buffer. The decision is explicitly motivated by mobile bandwidth constraints: writing and reading a full G-buffer is the dominant bottleneck on mobile GPUs, and Filament was designed mobile-first [Filament:A.5]. All lighting (direct, indirect, IBL, SSAO, SSR) is evaluated inline in the fragment shader.
- **Godot** [Godot:A:Forward+] uses forward+ (single-pass forward with clustered light indexing). The motivation is broad hardware scalability -- Godot targets integrated GPUs through high-end discrete cards [Godot:A.5]. Forward avoids the G-buffer bandwidth cost and sidesteps the transparency problem entirely. However, Godot's depth pre-pass can optionally emit normal+roughness data, giving it "some characteristics of a light pre-pass system" [Godot:A].

**Forward+ with Deferred Characteristics:**
- **O3DE** [O3DE:A.1] uses forward+ but outputs five render targets from the forward pass (Diffuse, Specular, Albedo, SpecularF0, Normal) at MSAA resolution [O3DE:B:Forward]. These are consumed by fullscreen post-forward passes for GI, reflections, SSAO, and SSS. O3DE's documentation calls this "Forward+" but the split diffuse/specular output is architecturally closer to "forward with deferred-like auxiliary buffers" [O3DE:A.1]. The motivation is bandwidth efficiency with transparent object compatibility while still enabling deferred-style composition [O3DE:A.5].

**Deferred:**
- **Unity HDRP** [Unity:A.1] defaults to deferred rendering for opaques, using a 4-target G-buffer (basecolor, normal+roughness, material-dependent, baked diffuse) with compute-shader deferred lighting per tile. The choice decouples geometry complexity from lighting complexity [Unity:A.1]. Forward rendering is available for MSAA and for complex materials (StackLit, Hair, Fabric, Eye) that need the full per-pixel evaluation path [Unity:A.2:Forward Opaques].
- **Unreal** [Unreal:A.1] uses deferred shading with a visibility buffer intermediate from Nanite. Nanite rasterizes to a VisBuffer (ClusterID + TriangleID + Depth), then a compute pass emits G-buffer data per visible pixel [Unreal:B.7]. This is not a pure visibility buffer renderer -- the VisBuffer is used to fill the G-buffer more efficiently, and the lighting pipeline consumes standard G-buffer targets [Unreal:S.2]. The deferred choice enables the fully GPU-driven material evaluation pipeline: one compute dispatch per material bin, each pixel shaded exactly once [Unreal:D.3].

### Why the Divergence

The renderer type directly reflects the **target hardware and content model**:

| Engine | Target | Content Model | Why This Renderer |
|--------|--------|---------------|-------------------|
| Filament | Mobile-first, desktop secondary | Moderate scenes, single-environment IBL | Forward eliminates G-buffer bandwidth; 256-light limit acceptable for mobile [Filament:E] |
| Godot | Broad: integrated GPU to discrete | Diverse game types, hundreds to low thousands of instances | Forward+ balances bandwidth and light count; avoids transparency problem [Godot:A.5] |
| O3DE | Production desktop, modular | Enterprise/game, RT hardware optional | Forward+ with split D/S enables deferred-style GI/reflections without full deferred cost [O3DE:A.5] |
| Unity HDRP | High-end PC/console | AAA content, compute-shader required | Deferred enables efficient many-light scenes; hybrid tile/cluster covers opaques and transparents [Unity:A.5] |
| Unreal | High-end PC/console, 8GB+ VRAM | Massive worlds, billions of triangles | Deferred with VisBuffer enables GPU-driven material eval at Nanite scale [Unreal:A.5] |

### Key Observation

There is a clear correlation between target hardware capability and renderer complexity. The engines targeting the lowest hardware floor (Filament, Godot) are forward; the engines targeting the highest (Unreal, Unity) are deferred. O3DE sits in between, using a forward renderer that outputs deferred-like buffers. This is not coincidental -- G-buffer bandwidth is the central tradeoff, and it only becomes acceptable when bandwidth is plentiful (desktop discrete GPUs with high-bandwidth memory).

---

## 2. Frame Graph / Render Graph Comparison

The five engines represent five distinct points on the render graph sophistication spectrum.

### No Render Graph: Godot

Godot uses `RenderingDeviceGraph` [Godot:A:Frame Graph], which is a **command recording and barrier insertion system**, not a declarative render graph. Passes are recorded imperatively via `draw_list_begin`/`draw_list_end` and `compute_list_begin`/`compute_list_end`. The graph infers resource dependencies from access patterns and inserts Vulkan pipeline barriers automatically, but:
- Pass ordering is **hardcoded** in `_render_scene()` [Godot:S]
- There is no automatic dead-pass elimination
- There is no transient resource aliasing
- Adding a new pass requires modifying C++ source code

Transient resources use a scoped texture cache (`create_texture` with scope/name pairs), allocated lazily and freed explicitly [Godot:A:Frame Graph]. Compositor Effects provide limited user injection points, but the core pipeline structure is entirely imperative.

### Per-Frame Transient Graph: Filament

Filament creates a completely new `FrameGraph` object every frame in `renderJob()` [Filament:A:Frame Graph]. This is a proper declarative render graph:
- Passes declared via `fg.addPass<Data>(name, setup_lambda, execute_lambda)` [Filament:A:Frame Graph]
- Resources are virtual during setup; `fg.compile()` performs topological sort, dead-pass culling, and lifetime analysis
- Concrete textures allocated from a `TextureCache` (aliasing pool) with per-frame garbage collection
- The graph structure can change dynamically (SSR pass only added when enabled) [Filament:S:5]

The per-frame rebuild cost is paid every frame, but the `TextureCache` amortizes actual GPU allocation. This design maximizes flexibility -- the graph adapts to runtime feature toggles without any persistent state management complexity.

### Deferred-Execution DAG: Unreal (RDG)

Unreal's Render Dependency Graph (RDG) [Unreal:A.4] is an immediate-mode API where passes are recorded into a DAG, then compiled and executed:
- **Deferred execution**: passes are not executed when declared; the entire frame is recorded first [Unreal:A.4]
- **Automatic resource lifetime management**: RDG tracks first-produced/last-consumed for memory aliasing [Unreal:A.4]
- **Async compute scheduling**: RDG identifies passes that can overlap on async compute queues and inserts fences [Unreal:A.4]
- **Barrier coalescing**: layout transitions batched and kicked early [Unreal:A.4]
- Resource types: "Pooled" (RDG-managed, frame-lifetime) and "External" (persistent across frames) [Unreal:A.4]

RDG is the most operationally sophisticated of the five -- it is the only system that automatically schedules async compute overlap.

### Data-Driven Pass Templates: O3DE

O3DE has the most architecturally distinct approach: a **hierarchical tree of passes specified in JSON** [O3DE:A.4]. Key concepts:
- **PassTemplate**: JSON file declaring inputs, outputs, image attachments, and connections [O3DE:A.4]
- **ParentPass**: composite node containing child passes, traversed depth-first [O3DE:A.4]
- **FallbackConnections**: if a pass is disabled, its input routes directly to output consumers [O3DE:A.4]
- **PipelineGlobalConnections**: named global attachments accessible from any pass [O3DE:A.4]

Below the pass template system sits an **RHI FrameGraph** that collects scope producers, builds a dependency graph, schedules execution, and manages resource lifetimes automatically [O3DE:A.4]. This is a two-layer design: the upper layer (RPI pass templates) is data-driven and human-editable; the lower layer (RHI frame graph) handles GPU-level resource management.

The FallbackConnection mechanism is unique among the five engines -- it allows any pass to be disabled without breaking the pipeline, because the data flow transparently bypasses it [O3DE:N.6].

### SRP Render Graph: Unity

Unity's SRP Render Graph [Unity:A.4] is shared between URP and HDRP (unified in Unity 6.x). Passes declare explicit resource dependencies, enabling automatic resource lifetime management and async compute scheduling [Unity:A.4]. The pipeline itself is orchestrated in C# (`HDRenderPipeline.Render()`), with custom pass injection points at documented locations [Unity:A.4].

Unity's Render Graph is closest to Unreal's RDG in capability (deferred compilation, automatic resource management, async compute), but embedded within the scriptable pipeline framework rather than being a standalone system.

### Comparison Matrix

| Property | Godot | Filament | Unreal (RDG) | O3DE (RPI+RHI) | Unity (SRP RG) |
|----------|-------|----------|--------------|-----------------|-----------------|
| Pass declaration | Imperative C++ | Lambda-based addPass() | Immediate-mode DAG API | JSON templates + C++ leaf passes | C# Render Graph API |
| Dependency resolution | Implicit (resource access tracking) | Topological sort after compile() | Compile-time DAG sort | RHI FrameGraph from scope declarations | Render Graph compiler |
| Dead pass elimination | No | Yes (unreferenced passes removed) | Yes | Via FallbackConnections (manual) | Yes |
| Transient resource aliasing | No (manual scope cache) | Yes (TextureCache) | Yes (automatic) | Yes (RHI-managed) | Yes (automatic) |
| Async compute scheduling | No | No | Yes (automatic) | Not documented | Yes |
| Per-frame rebuild | N/A (fixed structure) | Yes (new graph each frame) | Yes (recorded then compiled) | No (persistent template tree) | Yes (declared then compiled) |
| Non-programmer editable | No (C++ required) | No (C++ required) | No (C++ required) | Yes (JSON pass files) | Partial (C# scripting) |
| Pass disable safety | N/A | Dead pass culling | Conditional pass addition | FallbackConnections | Conditional pass addition |

### Key Insight

The render graph sophistication correlates with engine maturity and team size, not with rendering quality. Godot produces competitive visual results despite having no declarative render graph, because a hand-ordered pass sequence works fine when the pass count is manageable and the pipeline doesn't need to be reconfigured at runtime by non-programmers. O3DE's JSON-driven approach is the most flexible for pipeline customization, while Unreal's RDG is the most powerful for runtime optimization (async compute, barrier coalescing).

---

## 3. Pass Ordering Comparison

### Equivalent Passes Mapped Across Engines

The following table maps functionally equivalent passes. Ordering is top-to-bottom (execution order).

| Stage | Godot | Filament | Unreal | O3DE | Unity HDRP |
|-------|-------|----------|--------|------|------------|
| **Animation Preprocessing** | --- (implicit) | --- (implicit) | --- (implicit) | MorphTargetPass -> SkinningPass | --- (implicit) |
| **RT Accel Structure** | N/A | N/A | --- (part of scene update) | RayTracingAccelerationStructurePass | --- (implicit) |
| **GI Pre-Update** | SDFGI Update + VoxelGI Setup | N/A | Lumen Scene Update | --- (part of DiffuseProbeGrid) | --- (async: SSGI) |
| **Depth Pre-Pass** | Depth Pre-Pass (optional N+R) | Structure Pass (0.5x res) | Non-Nanite PrePass | DepthPrePass (MSAA -> Resolve -> Linear) | Prepass (depth + normal + motion) |
| **Visibility Processing** | N/A | N/A | Nanite Culling -> Raster P1 -> HZB -> Raster P2 -> HZB -> Material Classify -> Emit GBuffer | N/A | Depth Pyramid |
| **Motion Vectors** | Motion Vector Pass (separate, post-opaque) | N/A (no MV generation) | Per-pixel in Base Pass / Nanite Emit | MotionVectorPass (Camera + Mesh) | Prepass (combined) + Camera MV |
| **Decals** | Cluster-indexed (inline in forward) | N/A | DBuffer Decals (after PrePass) | Tile-culled (inline in forward) | DBuffer (after depth, before GBuffer) |
| **G-Buffer Fill** | N/A (forward) | N/A (forward) | Nanite Emit GBuffer + Non-Nanite Base Pass | N/A (forward outputs split D/S) | GBuffer pass |
| **Light Culling** | Cluster Build (raster + compute) | Froxelization (CPU, parallel jobs) | ComputeLightGrid (frustum 3D) | LightCullingPass (tile prepare + cull + remap) | Light List Build (tiles for opaques, clusters for transparents) |
| **Shadow Maps** | Omni + Spot + Directional CSM (parallel with GI) | Shadow Pass (atlas, all lights) | VSM Page Mark + Render (Nanite re-rasterized) | Cascades + Projected + ESM + Fullscreen Shadow | Cascade CSM + Punctual + Area + Screen Space |
| **GI Processing** | GI Processing compute (merge SDFGI + VoxelGI) | N/A (IBL evaluated in color pass) | Lumen Screen Probe Gather + Diffuse Indirect | DiffuseGlobalFullscreen (applies probe grid irradiance) | Deferred Lighting includes SSGI result |
| **SSAO** | SSAO compute (deinterleaved) | SSAO Pass (SAO or GTAO, 0.5x res) | GTAO (optional alongside Lumen) | SSAO (half-res compute -> blur -> upsample -> modulate) | SSAO (async compute, indirect lighting only) |
| **SSR** | SSR compute (Hi-Z ray march, previous frame) | SSR Pass (McGuire-Mara, previous frame) | Lumen Reflections (screen trace + SDF/HWRT) | ReflectionScreenSpacePass (disabled by default) | SSR (async, PBR Accumulation or Approximation) |
| **Opaque Lighting** | Opaque Color Pass (forward+, all lighting inline) | Color Pass (forward, all lighting inline) | Direct Lighting (deferred loop or MegaLights) | Forward Pass (split D/S output) -> DiffuseGlobalFullscreen -> Reflections -> SSS -> SSAO -> Merge | Deferred Lighting (compute) + Forward Opaques |
| **SSS** | Sub-Surface Scattering (screen-space blur) | N/A (subsurface in forward shader only) | Subsurface Scattering (post-lighting composition) | SubsurfaceScattering (compute, within OpaquePass) | Subsurface Scattering (screen-space blur with diffusion profiles) |
| **Sky / Atmosphere** | Sky Draw (into color buffer at depth=1.0) | N/A (sky via IBL cubemap) | Sky Atmosphere + Volumetric Clouds (LUTs) | SkyBox + SkyAtmosphere (Bruneton-style LUTs) | Sky rendering (physically based / HDRI / gradient) |
| **Volumetric Fog** | Volumetric Fog (froxel compute, temporal) | Distance/height fog (surface_fog.fs, not volumetric) | Volumetric Fog (froxel, temporal reprojection, particle injection) | DeferredFog (height-based, disabled by default) | Volumetric Lighting (froxel, Volume Voxelization + integration) |
| **Transparent Pass** | Transparent Color Pass (alpha-sorted, forward+) | Color Pass BLENDED sub-pass (back-to-front sorted) | Translucency (multiple sub-passes, forward-lit from volume) | TransparentPass (same lighting as opaque, back-to-front) | Transparent stage (21 sub-passes including water, refraction, volumetrics) |
| **Temporal Upscale / TAA** | FSR2 / TAA / MetalFX Temporal | TAA (optional, camera-only reprojection) | TSR (temporal upscale with history resurrection) | TAA (disabled by default, Halton jitter) | TAA or SMAA (after exposure, before DOF) |
| **DOF** | Bokeh DOF | Multi-pass bokeh DOF | Cinematic DOF | New DOF (tile-based, multi-pass) | DOF (after TAA) |
| **Motion Blur** | N/A | N/A | Motion Blur (per-object + camera) | Motion Blur (tile-based) | Motion Blur (after DOF) |
| **Bloom** | Gaussian glow mip chain (7 levels) | Multi-level downscale + Gaussian + upsample | Gaussian multi-pass or FFT convolution | Bloom (Downsample -> Blur -> Composite) | Energy-conserving bloom (mip pyramid + lens dirt) |
| **Auto Exposure** | Luminance reduction (compute mip chain, temporal adapt) | N/A (application-driven) | Histogram (64-bin, temporal adaptation) | EyeAdaptation (luminance mip chain, 1x1 compute) | Histogram (64-bin, percentile clipping, temporal adapt) |
| **Tonemapping** | Tonemap + FXAA + debanding + color correction + sRGB | Color Grading (3D LUT bake: tonemap + bloom composite + vignette + dithering) | Tonemapping + Color Grading (combined, 3D LUT) | DisplayMapper (ACES / Reinhard / Filmic / Passthrough) | Uber pass (tonemap + bloom composite + vignette + chromatic aberration + lens distortion) |
| **Final AA** | SMAA (optional) | FXAA (optional) | SMAA (experimental 5.7) | CAS (disabled) | FXAA (final pass) |
| **Spatial Upscale** | FSR1 / MetalFX Spatial | Upscale (bilinear / SGSR / FSR1) | N/A (TSR handles) | N/A | DLSS upsample (three injection points) |

### Where Engines Agree on Ordering

All five engines follow this invariant ordering for the core pipeline:

1. **Depth information before lighting** -- every engine produces a depth buffer before evaluating lighting, whether via a dedicated pre-pass (Godot, Filament, O3DE, Unity) or combined visibility+depth (Unreal Nanite).
2. **Shadows before opaque lighting** -- shadow maps are always rendered before the main lighting pass in all five engines.
3. **Opaque before transparent** -- universally, opaque geometry is fully lit before transparent geometry is processed.
4. **HDR post-processing before tonemapping** -- DOF, motion blur, and bloom are applied in HDR space before the tonemap converts to LDR. All engines that implement these effects follow this order.
5. **Tonemapping before spatial AA** -- FXAA and SMAA operate on LDR data after tonemapping in all engines.

### Where Engines Diverge

**GI processing timing**: Godot processes SDFGI before the depth pre-pass [Godot:A.2:pass 1-2]. Unreal updates the Lumen scene after the G-buffer fill [Unreal:A.2:pass 14]. O3DE applies DiffuseProbeGrid irradiance after the forward pass [O3DE:B:DiffuseGlobalFullscreenPass]. Unity runs SSGI as an async compute pass concurrent with shadow rendering [Unity:A.2]. There is no consensus on when GI should be computed -- it depends on whether the GI system needs current-frame geometry data (yes for SSGI/Lumen screen traces, no for pre-computed probes).

**Motion vector generation**: Godot uses a separate post-opaque pass only for objects with per-vertex motion [Godot:B:Motion Vector Pass]. Unreal generates motion vectors during the base pass / Nanite emit [Unreal:J.2]. O3DE has a dedicated MotionVectorPass parent before opaque lighting [O3DE:A.2:pass 5]. Unity generates motion vectors during the prepass combined with depth and normals [Unity:A.2:Stage 1]. Filament generates no per-pixel motion vectors at all [Filament:J]. This divergence reflects different priorities: Unreal embeds motion in the base pass for zero overhead; Godot separates it to avoid cost for static objects; Unity combines it with prepass to maximize data reuse.

**SSR timing**: Filament computes SSR before the color pass (reads previous frame, feeds into current frame's forward shader) [Filament:A.2:pass 5]. Godot also computes SSR before the opaque pass [Godot:A.2:pass 13]. O3DE places SSR within the opaque pass parent after reflections [O3DE:B:ReflectionsPass]. Unity runs SSR as async compute before deferred lighting [Unity:A.2:Stage 2]. Unreal computes reflections (including screen traces) after direct lighting [Unreal:A.2:pass 21]. The divergence depends on whether the engine needs current-frame lit color (Unreal) or can tolerate previous-frame color (Godot, Filament).

**Temporal upscale position**: Godot and Filament apply TAA/upscaling after transparent pass, before post-processing [Godot:A.2:pass 31, Filament:A.2:pass 12]. Unreal applies TSR after translucency, before DOF [Unreal:A.2:pass 28]. Unity applies TAA after exposure, before DOF [Unity:A.2:Stage 5]. O3DE applies TAA after the lighting input is finalized, before DOF [O3DE:K.2]. The consensus is TAA/upscale before DOF, but relative to exposure the timing varies.

---

## 4. CPU/GPU Division Comparison

### Culling: The CPU/GPU Frontier

The starkest divergence across engines is where geometry visibility determination happens:

**CPU-only culling** (Godot, Filament, O3DE):
- Godot: linear iteration over all instances with AABB-frustum test + optional software occlusion; no spatial acceleration structure [Godot:L]
- Filament: SIMD batch frustum culling (8 AABBs at a time), brute-force over all renderables; no spatial hierarchy [Filament:L]
- O3DE: octree-based spatial structure with frustum + masked occlusion culling, parallelized across job system [O3DE:A.5, O3DE:L.2]

**GPU-driven culling** (Unreal, Unity):
- Unreal: Nanite performs GPU instance culling, cluster culling, and two-pass HZB occlusion culling entirely on GPU [Unreal:L.4]. The CPU provides only coarse instance lists. This is the most GPU-heavy culling pipeline.
- Unity: GPU Resident Drawer with GPU Occlusion Culling uses two-phase current+previous depth comparison [Unity:L.3]. This is opt-in (not default) but represents Unity's direction toward GPU-driven rendering.

### Light Culling: CPU vs GPU

| Engine | Light Culling Location | Method |
|--------|----------------------|--------|
| Godot | GPU (raster + compute) | Proxy geometry rasterized into cluster grid, then compute store pass [Godot:E] |
| Filament | CPU (job system) | Froxelizer bins lights into froxels on CPU threads, uploads as UBOs [Filament:E] |
| Unreal | GPU (compute) | ComputeLightGrid / MegaLights importance sampling [Unreal:E.2] |
| O3DE | GPU (compute) | TilePrepare -> LightCulling -> LightCullingRemap [O3DE:E.2] |
| Unity | GPU (compute, async) | Tiled + clustered light list build as async compute [Unity:B:Light List Build] |

Filament is the outlier with CPU-side light culling. This reflects the mobile-first design: on mobile, compute shaders may be unavailable or slow, and UBO upload is well-optimized [Filament:A.5, Filament:E].

### Material Evaluation: Where Shading Happens

All engines evaluate materials on the GPU, but the dispatch model varies:

- **Forward engines** (Godot, Filament, O3DE): material evaluation happens in the fragment shader of the forward color pass. Each pixel evaluates its material + all lighting inline. Cost scales with visible fragments times lights per cluster/froxel/tile.
- **Deferred engines** (Unity, Unreal non-Nanite): material properties are written to G-buffer in the base pass (fragment shader). Lighting is evaluated separately in a compute shader per tile. Cost is decoupled: G-buffer fill scales with geometry, lighting scales with pixels times lights.
- **Nanite compute shading** (Unreal): material evaluation runs as compute dispatches, one per material bin [Unreal:D.3]. Each thread processes one pixel. This is a unique model -- neither traditional fragment-shader forward nor deferred, but compute-based material evaluation driven by the visibility buffer.

### Threading Model Summary

| Engine | Main Thread | Render Thread | Worker Threads | Driver Thread |
|--------|-------------|---------------|----------------|---------------|
| Godot | Scene logic + culling | --- (single-threaded render) | N/A | RD command submission |
| Filament | Scene + frame graph setup | N/A | JobSystem (culling, froxelization, command gen) | Dedicated driver thread (CircularBuffer consumer) |
| Unreal | Scene proxy gather | RDG recording | TaskGraph workers | RHI command translation |
| O3DE | Feature processor Simulate() | Pass execution | TaskGraph jobs (culling, draw packet gen) | RHI submission |
| Unity | Scene traversal + culling | ScriptableRenderContext | Job system (CPU culling) | Native rendering backend |

Filament's explicit producer-consumer model (main thread records to CircularBuffer, driver thread consumes) [Filament:A:CPU/GPU Division] is the most distinctive. The other engines use variants of task-graph parallelism with dedicated render threads.

---

## 5. Structural Patterns

### Patterns Shared by ALL Five Engines

1. **Depth-first rendering**: Every engine writes depth before evaluating lighting, whether as an explicit pre-pass or implicit in the base pass. This enables early-Z rejection, screen-space effects, and light culling. [Godot:A.2:pass 6, Filament:A.2:pass 2, Unreal:A.2:pass 9, O3DE:A.2:pass 4, Unity:A.2:Stage 1]

2. **Screen-space ambient occlusion**: All five engines implement SSAO as a screen-space compute pass at reduced resolution, applied before or during the main lighting pass. The algorithm varies (ASSAO for Godot, SAO/GTAO for Filament, GTAO for Unreal, custom compute for O3DE, GTAO-inferred for Unity), but the architectural pattern is identical: depth -> half-res SSAO -> blur -> apply. [Godot:H, Filament:H, Unreal:H, O3DE:H, Unity:H]

3. **Shadow atlas management**: Every engine uses atlas-based shadow map storage for positional lights. Directional lights use cascaded shadow maps in all engines. The atlas is subdivided per-light with configurable resolution. [Godot:F, Filament:F, Unreal:F, O3DE:F, Unity:F]

4. **Split-sum IBL approximation**: All five engines use the Epic/Karis split-sum method for specular IBL: pre-filtered environment map (roughness-dependent mip) + BRDF integration LUT. The DFG LUT is 128x128 in Godot, Filament, and O3DE; format varies. [Godot:I, Filament:I, Unreal:I, O3DE:I, Unity:implied by multi-scattering GGX]

5. **GGX-based Cook-Torrance BRDF**: All five engines use GGX (Trowbridge-Reitz) for the normal distribution function, Smith-GGX for the visibility/geometry term, and Schlick for Fresnel. Energy compensation via DFG LUT multiscatter correction is present in all. [Godot:D, Filament:D, Unreal:D, O3DE:D, Unity:D]

6. **Progressive-downsample bloom**: All five engines implement bloom as multi-level Gaussian blur on a downscaled mip chain, composited back into the image during or before tonemapping. [Godot:K, Filament:K, Unreal:K, O3DE:K, Unity:K]

7. **Color grading via 3D LUT**: All engines that implement color grading bake the pipeline into a 3D lookup table applied in a single pass. Filament uses 32^3 RGBA16F [Filament:K]. Unreal bakes in PostProcessCombineLUTs.usf [Unreal:K.2]. O3DE uses LutGeneration + LookModificationTransform [O3DE:K.1]. Unity bakes in ACES color space [Unity:K.4].

8. **No order-independent transparency**: None of the five engines use OIT (order-independent transparency) in their default pipeline. All use back-to-front sorted alpha blending for transparent objects. [Godot:M, Filament:M, Unreal:M.2, O3DE:M.2, Unity:L implied by sorted draw order]

### Patterns Shared by MOST Engines (4 of 5)

1. **Temporal anti-aliasing with Halton jitter**: Godot, Filament, Unreal, and O3DE all use Halton(2,3) sequences for TAA jitter [Godot:J, Filament:J, Unreal:J.1, O3DE:J.1]. Unity uses jittered projection but the specific pattern is not documented [Unity:J.1]. All TAA implementations use neighborhood clamping/clipping for ghosting mitigation.

2. **Per-pixel motion vectors**: Godot, Unreal, O3DE, and Unity generate per-pixel motion vectors for temporal effects. Filament is the exception -- it uses camera-only reprojection, meaning dynamic objects produce guaranteed ghosting [Filament:J].

3. **Volumetric fog via froxels**: Godot, Unreal, and Unity all use froxel-based (3D frustum-voxel) volumetric fog with temporal filtering [Godot:B:Volumetric Fog, Unreal:B.15, Unity:B:Volume Voxelization]. Filament has distance/height fog only (no volumetric ray march) [Filament:M]. O3DE has DeferredFog (height-based, disabled by default) [O3DE:M.3].

4. **PCSS for soft shadows**: Godot, Filament, Unreal, and Unity support percentage-closer soft shadows with contact-hardening penumbra [Godot:F, Filament:F, Unreal:F (via VSM/MegaLights), Unity:F.2]. O3DE uses ESM (exponential shadow maps) rather than PCSS [O3DE:F].

### Engine-Specific Patterns (unique to one engine)

1. **Virtual Shadow Maps** (Unreal only): Demand-driven 128x128 page pool with 16K virtual resolution, Nanite-rasterized, frame-cached [Unreal:F].

2. **Lumen Surface Cache** (Unreal only): Mesh card atlas storing material + lighting per 6-direction projection, enabling fast indirect lighting lookup at any world-space hit point [Unreal:G.2].

3. **JSON pass templates with FallbackConnections** (O3DE only): Pipeline structure defined in editable JSON with automatic bypass routing when passes are disabled [O3DE:A.4].

4. **Pre-exposure** (Filament + Unity only): Previous frame's exposure applied to light intensities before storage to prevent HDR precision loss [Filament:A.5, Unity:A.5]. Other engines handle HDR range through format choice alone.

5. **Camera-relative rendering** (Unity only among these reports): All world-space coordinates translated relative to camera before GPU submission, eliminating precision issues at large distances [Unity:N.7]. Unreal uses Large World Coordinates (double precision) for a different solution to the same problem [Unreal:L].

6. **Split diffuse/specular forward output** (O3DE only): Forward pass outputs to five MSAA render targets (Diffuse, Specular, Albedo, SpecularF0, Normal) to enable post-forward deferred-style composition [O3DE:B:Forward].

7. **Visibility Buffer -> G-Buffer pipeline** (Unreal only): Nanite writes a VisBuffer (triangle ID + depth), then compute dispatches fill the G-buffer from VisBuffer data, ensuring each pixel is shaded exactly once [Unreal:B.3, B.7].

---

## 6. Cross-Engine Canonical Pipeline Map

This is the synthesized "typical" high-quality desktop rendering pipeline that emerges from cross-engine analysis. Stages present in all/most engines are marked UNIVERSAL. Stages present in some engines are marked COMMON or OPTIONAL. Divergence points are annotated.

```
FRAME START
    |
    v
=== SCENE PREPARATION ===                                            [UNIVERSAL]
|  CPU: frustum culling, LOD selection, draw list generation
|  All engines: CPU-side scene traversal and instance visibility
|  DIVERGENCE: Godot/Filament = brute-force linear
|              O3DE = octree spatial
|              Unreal/Unity = CPU coarse + GPU fine culling
    |
    v
+-- ANIMATION PREPROCESSING --+                                      [COMMON: 3/5]
|  Compute: skinning, morph targets                                   Unreal, O3DE, Unity
|  (Godot/Filament: implicit in vertex shader)
    |
    v
=== DEPTH / VISIBILITY ===                                           [UNIVERSAL]
|
|  DIVERGENCE POINT: Forward vs Deferred geometry path
|
|  [FORWARD PATH: Godot, Filament, O3DE]
|    Depth Pre-Pass (optional normal+roughness in Godot/O3DE)
|    Filament: half-resolution "Structure Pass" for SSAO
|
|  [DEFERRED PATH: Unity]
|    Prepass: depth + normal + smoothness + motion vectors
|    -> DBuffer Decals
|    -> GBuffer fill
|    -> Depth Pyramid (HZB)
|
|  [VISIBILITY BUFFER PATH: Unreal]
|    Nanite: Instance Cull -> Cluster Cull + LOD -> Raster P1
|    -> HZB Build -> Occlusion Cull P2 -> Raster P2 -> HZB Rebuild
|    Non-Nanite: Depth PrePass
|    -> DBuffer Decals
|    -> Material Classify -> Emit GBuffer (compute, per-material-bin)
|    -> Non-Nanite Base Pass (GBuffer fill)
    |
    v
+-- MOTION VECTORS --+                                               [COMMON: 4/5]
|  Camera MV (fullscreen depth reprojection)                          All except Filament
|  + Mesh MV (per-object for skinned/animated)
|  DIVERGENCE: Unreal embeds in base pass
|              Godot = separate post-opaque pass
|              O3DE = dedicated parent pass before lighting
|              Unity = combined with prepass
    |
    v
=== LIGHT CULLING ===                                                [UNIVERSAL]
|  Build per-tile/cluster/froxel light lists from depth + light data
|  DIVERGENCE: Filament = CPU (froxel UBOs)
|              All others = GPU compute
|              Unity = hybrid tile (2D opaques) + cluster (3D transparents)
    |
    v
=== SHADOW MAPS ===                                                  [UNIVERSAL]
|  Directional: CSM (all engines, 2-4 cascades)
|  Positional: atlas-based (all engines)
|  DIVERGENCE: Unreal = Virtual Shadow Maps (demand-paged, Nanite-rasterized)
|              O3DE = ESM post-processing on depth shadows
|              Unity = separate atlases per light type (directional/punctual/area)
|  OPTIONAL: Fullscreen shadow buffer [O3DE, Unreal]
|  OPTIONAL: Screen-space shadows [Unity]
|  OPTIONAL: Contact shadows [Filament (SSCT), Unreal, Unity]
    |
    v
+-- GI PROCESSING --+                                                [COMMON: 4/5]
|  Compute indirect diffuse lighting                                  All except Filament
|  DIVERGENCE: Godot = SDFGI/VoxelGI probe lookup (compute)
|              Unreal = Lumen screen probe gather (trace + accumulate)
|              O3DE = DiffuseProbeGrid RT probes (fullscreen apply)
|              Unity = SSGI (async, screen-space/RT trace)
|  Filament: IBL is the sole GI, evaluated inline in forward shader
    |
    v
+-- SCREEN-SPACE EFFECTS (pre-lighting) --+                          [COMMON: 4/5]
|  SSAO: all 5 engines (half-res compute + blur + upsample)           [UNIVERSAL]
|  SSIL: Godot only (previous frame color bounce)                     [OPTIONAL]
|  SSR: varies in timing
|    Godot/Filament: before opaque pass (previous frame)
|    Unity: async compute before deferred lighting
|    O3DE: within opaque parent (disabled by default)
|    Unreal: after direct lighting (Lumen screen traces)
    |
    v
=== OPAQUE LIGHTING ===                                              [UNIVERSAL]
|
|  DIVERGENCE POINT: Forward vs Deferred lighting evaluation
|
|  [FORWARD: Godot, Filament, O3DE]
|    Single pass: all direct + indirect lighting per fragment
|    Godot: cluster lookup -> light loop -> GI texture sample -> fog apply
|    Filament: froxel lookup -> light loop -> IBL -> fog
|    O3DE: tile lookup -> light loop -> split to Diffuse/Specular targets
|           -> DiffuseGlobalFullscreen -> Reflections -> SSAO -> SSS -> Merge
|
|  [DEFERRED: Unity]
|    Compute shader: per-tile, all lights evaluated for G-buffer pixels
|    Then: Forward Opaques (StackLit, Hair, Fabric, Eye)
|    Then: Decal Emissive -> SSS -> Sky
|
|  [DEFERRED + MEGALIGHTS: Unreal]
|    Traditional: fullscreen pass per shadowed light, batched simple lights
|    MegaLights (5.7 beta): stochastic importance sampling, fixed rays/pixel
|    Then: Lumen GI integration -> Lumen Reflections
    |
    v
+-- SUBSURFACE SCATTERING --+                                        [COMMON: 4/5]
|  Screen-space blur post-lighting                                    All except Filament
|  Filament: subsurface in forward shader (wrap diffuse + IBL mod)
    |
    v
=== SKY / ATMOSPHERE ===                                             [UNIVERSAL]
|  Rendered into color buffer at infinite depth
|  OPTIONAL: Physically-based sky (O3DE Bruneton LUTs, Unity PBS, Unreal atmosphere)
|  OPTIONAL: Volumetric clouds (Unreal only in default pipeline)
    |
    v
+-- VOLUMETRIC FOG --+                                               [COMMON: 3/5]
|  Froxel-based compute: injection + scattering + integration         Godot, Unreal, Unity
|  Temporal reprojection for noise reduction
|  DIVERGENCE: Filament = analytical fog (no volumetric)
|              O3DE = height-based DeferredFog (disabled by default)
    |
    v
=== TRANSPARENT PASS ===                                             [UNIVERSAL]
|  Back-to-front sorted alpha blending
|  Same lighting resources as opaque (cluster/tile light lists, shadows)
|  No OIT in any engine's default pipeline
|  OPTIONAL: Screen-space refraction [Filament, Unity (color pyramid)]
|  OPTIONAL: Translucent lighting volume [Unreal (3D pyramid texture)]
    |
    v
+-- FRAMEBUFFER COPIES FOR TEMPORAL --+                              [COMMON: 3/5]
|  Copy current frame for next frame's SSR/SSIL                       Godot, Filament, Unity
    |
    v
=== TEMPORAL UPSCALE / TAA ===                                       [UNIVERSAL]
|  Jittered sub-pixel accumulation with history reprojection
|  DIVERGENCE: Unreal = TSR (history resurrection, temporal upscale)
|              Godot = FSR2 / TAA / MetalFX
|              Filament = TAA (camera-only reprojection, no MV)
|              O3DE = TAA (disabled by default, MSAA 2x is default)
|              Unity = TAA (incompatible with MSAA)
    |
    v
=== POST-PROCESSING (HDR) ===                                        [UNIVERSAL]
|  DOF -> [Motion Blur] -> Bloom -> Auto Exposure -> Tonemapping
|  DIVERGENCE: DOF placement:
|    Unreal: post-TSR (at output resolution)
|    Unity: post-TAA, pre-motion-blur
|    Godot: pre-bloom
|    O3DE: pre-motion-blur
|  Motion Blur: Unreal, O3DE, Unity (Godot/Filament: absent)
|  Auto Exposure: histogram (Unreal, Unity), mip reduction (Godot, O3DE),
|                 application-driven (Filament)
|  Tonemapping: ACES variants in all; Godot adds AgX; Filament adds GT7, PBR Neutral
    |
    v
=== POST-PROCESSING (LDR) ===                                        [COMMON]
|  FXAA / SMAA (spatial AA on LDR output)
|  OPTIONAL: Film grain [O3DE, Unity]
|  OPTIONAL: Chromatic aberration [O3DE, Unity]
|  OPTIONAL: Vignette [O3DE, Unity]
|  OPTIONAL: Spatial upscale (FSR1) [Godot, Filament]
    |
    v
=== UI / DEBUG / PRESENT ===                                         [UNIVERSAL]
|  UI overlay -> Debug visualization -> Swapchain present
    |
FRAME END
```

### Reading the Map

- **UNIVERSAL** stages are present in all five engines and represent the structural consensus of modern real-time rendering.
- **COMMON** stages are present in 3-4 engines and represent widely adopted but not universal practices.
- **OPTIONAL** stages are present in 1-2 engines or are disabled by default.
- **DIVERGENCE POINT** markers indicate where engines make fundamentally different architectural choices. These are not matters of implementation detail but reflect different design philosophies.

### The Three Fundamental Divergence Points

1. **Forward vs Deferred Geometry Path** -- This is the deepest architectural split. It determines G-buffer existence, lighting pass structure, transparency handling, bandwidth profile, and material evaluation model. The choice is made once during engine design and shapes everything downstream.

2. **CPU-driven vs GPU-driven Visibility** -- This determines the scalability ceiling. CPU-driven engines (Godot, Filament, O3DE) scale to thousands of instances. GPU-driven engines (Unreal, Unity GPU Resident Drawer) scale to millions. The GPU-driven path requires significantly more infrastructure (HZB, visibility buffers, compute-based culling) but removes the CPU as a bottleneck for scene complexity.

3. **IBL-only vs Dynamic GI** -- Filament uses IBL as its sole GI source [Filament:G]. The other four engines provide some form of dynamic or baked GI (SDFGI, Lumen, DiffuseProbeGrid, SSGI/APV). This is the single largest visual quality differentiator between engines. IBL-only produces correct ambient for uniform environments but incorrect ambient for spatially-varying scenes [Filament:P].

### What the Canonical Map Reveals

The canonical pipeline has a remarkably stable skeleton: **Cull -> Depth -> Shadow -> Light Cull -> Shade Opaques -> Sky -> Shade Transparents -> TAA -> Post**. This sequence is universal not because engines copied each other, but because it reflects the fundamental data dependencies of real-time rendering: you need depth before you can cull lights, you need shadow maps before you can shade, you need opaque results before you can composite transparents.

The variation is in what gets inserted into this skeleton: GI processing, screen-space effects, volumetric fog, motion vectors, temporal systems. These are the features that differentiate "good" from "great" visual quality, and engines make different tradeoffs based on their target hardware and content model.

The deepest lesson from the cross-engine analysis is that **temporal amortization is the dominant architectural trend**. Unreal's "temporal-everything" design [Unreal:S.1] is the most extreme expression, but all engines except Filament rely on temporal accumulation for at least TAA and shadow noise convergence. The renderer that produces the "correct" single frame is a fiction -- modern rendering is fundamentally multi-frame convergent.

---

*End of synthesis.*
