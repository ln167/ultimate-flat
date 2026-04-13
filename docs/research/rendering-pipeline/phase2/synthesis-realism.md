# Phase 2: Cross-Engine Realism Synthesis

```
Phase:          2 (Synthesis)
Focus:          Image Quality and Visual Realism
Sources:        Phase 1 reports for Godot 4.6.2, Filament v1.70.2, Unreal 5.7, O3DE 25.10.2, Unity HDRP 6.3 LTS
Terminology:    Normalized per docs/research/rendering-pipeline/glossary.md
Date:           2026-04-02
```

---

## 1. Cross-Engine Realism Decomposition by Bucket

### 1.1 Geometry Density / LOD / Silhouette Quality

| Engine | Investment | Technique | Visual Payoff |
|--------|-----------|-----------|---------------|
| Unreal | Massive | Nanite: virtual geometry, GPU-driven cluster DAG, 128-tri clusters, sub-pixel error LOD, software+hardware rasterization, two-pass HZB occlusion culling [Unreal:L:Nanite] | Eliminates manual LOD authoring entirely. Source-quality meshes at any distance. Silhouettes are pixel-perfect. No LOD pop. The highest geometric fidelity in real-time rendering. |
| Unity HDRP | Moderate | Standard LOD Group with dithered crossfade, GPU Resident Drawer for automatic BRG-based batching, GPU Occlusion Culling (two-phase, current+previous depth) [Unity:L:GPU-Resident-Drawer] | LOD crossfade eliminates pops. GPU Resident Drawer reduces CPU overhead for large scenes. Still requires manual LOD authoring. |
| Godot | Low | Distance-based mesh LOD with screen-size threshold, `lod_bias` per instance, no cross-fade mechanism [Godot:L:LOD-System] | Functional but basic. No dithered transitions. TAA partially masks transitions. Silhouette quality is limited by the manually authored LOD mesh. |
| O3DE | Low | Three LOD strategies (Default, Screen Coverage, Override), CPU octree-based culling, masked occlusion culling [O3DE:L:LOD-Selection] | Practical LOD with configurable selection. No GPU-driven geometry, no virtual geometry. |
| Filament | Low | Distance-based LOD via `FView::updatePrimitivesLod`, negative LOD bias for TAA/dynamic res, brute-force frustum culling [Filament:L:LOD-System] | Minimal. No cross-fade, no GPU-driven culling, no spatial acceleration structure. Mobile-oriented simplicity. |

**Summary:** Unreal is in a category of its own with Nanite. Unity HDRP is the only other engine making meaningful GPU-driven geometry investments. The remaining three engines rely on traditional CPU-driven distance LOD, which is adequate for moderate scene complexity but imposes a hard ceiling on geometric fidelity and artist productivity.

---

### 1.2 Material Fidelity

| Engine | BRDF Model | Energy Compensation | Specialized Lobes | Visual Payoff |
|--------|-----------|-------------------|-------------------|---------------|
| Unreal | Substrate: principled BSDF slabs with IOR-derived F0; legacy Cook-Torrance GGX+Smith+Schlick [Unreal:D:BRDF] | Yes (standard for GGX) [Unreal:D:BRDF] | Clear coat, SSS with diffusion profiles, hair, eye, cloth, two-sided foliage, thin translucent, fuzz, glint, anisotropy; Substrate enables arbitrary layered combinations [Unreal:D:Substrate] | Highest material expressiveness. Substrate allows physically correct layering (wet metal under clear coat, blood on skin) that fixed shading models cannot represent. |
| Unity HDRP | Multi-scattering GGX (Smith-GGX height-correlated) + Schlick F; Disney diffuse [Unity:D:BRDF] | Yes (multi-scattering GGX with BRDF LUT) [Unity:D:BRDF] | Lit, StackLit (dual-lobe specular), Hair (Marschner multi-scatter), Fabric (cotton/silk), Eye (cinematic caustics), AxF (measured materials), iridescence, anisotropy, clear coat, SSS with diffusion profiles [Unity:D:Material-Types] | Very broad. StackLit is the most expensive but most accurate single-shader. Material ID system in GBuffer constrains some combinations. |
| Filament | Cook-Torrance: GGX D + Smith-GGX Correlated V + Schlick F; Lambert diffuse (default) [Filament:D:BRDF] | Yes (Kulla-Conty via DFG LUT) [Filament:D:BRDF] | Clear coat (IOR 1.5, energy-conserving base attenuation), anisotropy (Kulla 2017), sheen (Charlie+Neubelt), cloth, subsurface (wrap diffuse + IBL), refraction (solid/thin sphere with 4-wavelength dispersion) [Filament:D:Additional-Lobes] | Exceptionally well-documented and precise. The reference PBR implementation for mobile-first engines. Spectral dispersion in refraction is uncommon. |
| Godot | Cook-Torrance: GGX D + Hammon V + Schlick F; Burley diffuse [Godot:D:BRDF] | Yes (DFG LUT 128x128, Kulla-Conty) [Godot:D:Multiscatter] | Clear coat (non-energy-conserving, TODO in source), anisotropy, SSS (screen-space blur), translucency, backlight, rim [Godot:D:Material-Model] | Strong PBR foundation matching Filament in many respects. Clear coat energy conservation is a known gap. |
| O3DE | Cook-Torrance (StandardPBR with BRDF LUT split-sum) [O3DE:D:Material-Type-System] | Yes (BRDF LUT split-sum) [O3DE:D:Material-Type-System] | Clear coat, parallax, SSS (screen-space compute), emissive, occlusion [O3DE:D:Material-Type-System] | Solid baseline PBR. Fewer specialized lobes than Unreal or Unity HDRP. |

**Summary:** All five engines implement Cook-Torrance with energy compensation -- this is now baseline. Unreal's Substrate and Unity HDRP's material type library push material expressiveness furthest. Filament's implementation is the most precisely documented. Godot's clear coat energy conservation gap is the only notable correctness deficit among the five.

---

### 1.3 Direct Lighting Quality

| Engine | Light Evaluation | Area Lights | Light Count | Physical Units | Visual Payoff |
|--------|-----------------|-------------|-------------|----------------|---------------|
| Unreal | Deferred light loop + MegaLights stochastic (Beta 5.7); one pass per shadowed light, batched simple lights [Unreal:E:Direct-Lighting] | Rect, Sphere/Disc (approximated), Source Radius/Length; MegaLights traces actual area [Unreal:E:Area-Lights] | Unlimited; MegaLights decouples cost from count [Unreal:E:MegaLights] | Yes (lux, candela, lumen) [Unreal:E:Direct-Lighting] | MegaLights is a paradigm shift: fixed ray budget per pixel makes thousands of shadow-casting lights feasible. Area lights produce physically correct soft highlights. |
| Unity HDRP | Compute shader per tile (deferred), clustered per-pixel for transparents [Unity:E:Tiled-Clustered] | Rectangle, Tube (real-time), Disk (baked only); LTC evaluation inferred [Unity:E:Area-Lights] | Unlimited (hybrid tile/cluster) [Unity:E:Tiled-Clustered] | Yes (lux, candela, lumen; EV100) [Unity:E:Light-Types] | Comprehensive area light support with shadow atlas management. Physical units + pre-exposure produce correct lighting ratios. |
| O3DE | Per-fragment tile light iteration in forward shader [O3DE:E:Forward-Lighting] | Disk, Capsule, Quad, Polygon [O3DE:E:Light-Types] | Unlimited per tile (practical limit from tile budget) [O3DE:E:Light-Culling] | Yes (per light type) [O3DE:E:Light-Types] | Widest area light type variety (polygon lights). Tile-based culling is practical. |
| Godot | Per-fragment light_compute() in forward, cluster-iterated [Godot:E:Direct-Lighting] | None [Godot:E:Punctual-vs-Area] | 512 per cluster (shared across types), 8 directional [Godot:E:Light-Count] | No (arbitrary intensity) [Godot:E:Direct-Lighting] | Good forward lighting with hundreds of punctual lights. Absence of area lights and physical units is the main gap. |
| Filament | Per-fragment froxel lookup + light loop [Filament:E:Direct-Lighting] | Sun-as-disc only [Filament:E:Area-Lights] | 256 hard limit (8-bit froxel indices) [Filament:E:Light-Count] | Yes (lux, candela, lumen; EV100) [Filament:E:Physical-Units] | Precise physical lighting with pre-exposure. Sun-as-disc provides correct specular highlight shape. Hard 256 light limit constrains large scenes. |

**Summary:** Unreal's MegaLights and Unity HDRP's tiled/clustered deferred both handle many-light scenarios well, with Unreal gaining an edge through stochastic sampling that decouples cost from light count. O3DE has the widest area light type variety. Godot and Filament are constrained by their forward architectures and limited area light support.

---

### 1.4 Shadow Realism

| Engine | Primary Technique | Soft Shadows | Caching | Contact Shadows | Visual Payoff |
|--------|------------------|-------------|---------|-----------------|---------------|
| Unreal | Virtual Shadow Maps: demand-driven 128x128 pages, Nanite-rasterized, cached [Unreal:F:VSM] | SMRT/penumbra estimation via source radius; MegaLights RT shadows [Unreal:F:Filtering] | VSM page caching: static geometry cached indefinitely [Unreal:F:Page-Management] | Yes (depth buffer ray march) [Unreal:B:Shadow-Projection] | Per-pixel shadows at 16K virtual resolution. Cached static geometry makes shadows nearly free in stable scenes. The most advanced shadow system analyzed. |
| Unity HDRP | CSM (4 cascades default, atlas 4096x4096), separate punctual/area atlases [Unity:F:CSM] | PCSS at High quality (blocker search + variable PCF) [Unity:F:Shadow-Filtering] | Cached shadows for static geometry [Unity:F:Shadow-Atlas] | Yes (screen-space depth march, single light only) [Unity:F:Contact-Shadows] | PCSS provides natural contact-hardening penumbra. Dynamic resolution scaling per shadow. Micro shadows add fine-scale self-shadowing from normal/AO maps. |
| Godot | CSM (2 or 4 splits), positional shadow atlas (4-quadrant subdivided) [Godot:F:Technique] | PCSS (2-pass: blocker search + variable PCF) [Godot:F:PCSS] | Atlas-based: re-rendered when dirty for omni/spot [Godot:F:Technique] | None found [Godot:F:Technique] | CSM + PCSS is a strong combination. Temporal jitter + TAA reduces aliasing. No contact shadows is a gap for fine geometric self-shadowing. |
| O3DE | CSM (D32_FLOAT, configurable cascades), projected shadows; ESM applied to both [O3DE:F:Shadow-System] | ESM provides soft falloff; no PCSS found [O3DE:F:Shadow-System] | None found (fully recomputed) [O3DE:F:Shadow-Fallback] | None found [O3DE:F:Shadow-System] | ESM + fullscreen shadow buffer + depth-aware blur provides smooth directional shadows. No contact-hardening penumbra (ESM is fixed-width soft). |
| Filament | CSM (4 cascades), 2D array atlas (64 layers max) [Filament:F:Resolution] | DPCF (12-tap blocker, interpolated kernels) and PCSS (16+16 tap) [Filament:F:Techniques] | None (fully recomputed each frame) [Filament:F:Techniques] | SSCT (Screen-Space Cone Tracing for dominant-light ambient shadows) [Filament:H:SSCT] | DPCF and PCSS provide physically-plausible soft shadows. SSCT fills the contact shadow role for the dominant light. No caching means full cost each frame. |

**Summary:** Unreal's VSM is architecturally unique -- no other engine achieves virtual-resolution per-pixel shadows with demand-driven paging. Unity HDRP's PCSS + micro shadows provide the best conventional shadow quality. Filament's DPCF is an efficient middle ground. O3DE's ESM approach trades contact-hardening penumbra for simplicity. Godot lacks contact shadows entirely.

---

### 1.5 Indirect Lighting (Diffuse GI)

| Engine | Real-Time GI | Baked GI | Screen-Space GI | Visual Payoff |
|--------|-------------|----------|-----------------|---------------|
| Unreal | Lumen: screen probes + surface cache + SDF/HWRT tracing, multi-bounce, temporal accumulation [Unreal:G:Lumen] | Available but not default [Unreal:G:Fallback] | SSGI (available as Lumen fallback) [Unreal:G:Fallback] | The gold standard for real-time dynamic GI. Multi-bounce, responds to destruction and time-of-day. Transforms the look of dynamic scenes. |
| Unity HDRP | None dedicated (SSGI serves this role) | APV (4x4x4 bricks, streaming, per-pixel sampling), lightmaps, light probes [Unity:G:APV] | SSGI (screen-space + optional HWRT for off-screen; replaces all baked GI when active) [Unity:G:SSGI] | SSGI provides real-time indirect diffuse. APV is the most sophisticated baked probe system analyzed. The two systems do not blend -- SSGI replaces APV entirely when active. |
| Godot | SDFGI (cascaded SDF volumes with octahedral probes, incremental) [Godot:G:SDFGI]; VoxelGI (voxel cone tracing, 4+1 cones) [Godot:G:VoxelGI] | LightmapGI (SH directional, shadowmask) [Godot:G:LightmapGI] | SSIL (screen-space indirect lighting from previous frame color) [Godot:H:SSIL] | SDFGI is the standout capability for an open-source engine -- real-time dynamic GI without baking. SSIL adds colored indirect bounce. Layered system with three exclusive options. |
| O3DE | DiffuseProbeGrid (RTXGI-based, hardware RT probes with relocation/classification) [O3DE:G:DiffuseProbeGrid] | None in default pipeline [O3DE:G:Fallback] | None [O3DE:G:Fallback] | Production-quality when RT hardware is available. Hard RT dependency means no GI at all on non-RT hardware -- falls back to IBL ambient only. |
| Filament | None | None | None | IBL (single cubemap + SH) is the sole indirect lighting source. Excellent for uniform environments, completely inadequate for spatially-varying scenes. The most significant realism limitation of all five engines. [Filament:G:IBL-Only] |

**Summary:** This bucket shows the widest divergence across engines. Unreal's Lumen is a generation ahead. Godot's SDFGI is remarkably capable for its tier. Unity HDRP's SSGI + APV combination covers both dynamic and baked scenarios. O3DE has quality RT probes but zero fallback. Filament has no GI solution at all beyond a single IBL cubemap.

---

### 1.6 Specular Reflections

| Engine | SSR | Probes | Hardware RT | Fallback Chain | Visual Payoff |
|--------|-----|--------|-------------|----------------|---------------|
| Unreal | Lumen screen traces (depth buffer march) [Unreal:G.5:Screen-Traces] | Reflection Capture actors (static cubemaps, 128x128 default, max 341) [Unreal:I:Reflection-Captures] | Lumen Hit Lighting (HWRT): full material evaluation at hit point [Unreal:G.5:Hit-Lighting] | Lumen Hit Lighting -> Surface Cache -> SSR -> Reflection Captures -> Sky Light [Unreal:G.5:Fallback] | Lumen reflections with Hit Lighting provide the highest reflection quality. Surface Cache mode is cheaper but loses material accuracy at hit points. |
| Unity HDRP | Two algorithms: Approximation (simple) and PBR Accumulation (temporal) [Unity:G.5:SSR]; Mixed mode: screen-space + RT for off-screen [Unity:G.5:SSR] | Cubemap Reflection Probes (realtime/baked), Planar Reflection Probes (2D render texture) [Unity:G.5:Probes] | SSR Mixed mode (screen-space + RT for off-screen) [Unity:G.5:SSR] | SSR PBR Accumulation -> SSR Approximation -> Reflection Probes -> Planar Probes -> Sky [Unity:G.5:Fallback] | PBR Accumulation with temporal stability is strong for screen-space content. Planar probes are unique among these engines for flat reflectors (mirrors, wet floors). |
| Godot | Hi-Z ray marching (previous frame color, roughness < 0.7 fade) [Godot:G.5:SSR] | ReflectionProbe nodes (cubemap, box/sphere parallax correction, cluster-indexed) [Godot:G.5:Probes] | None [Godot:G.5:HWRT] | SSR -> Probes -> VoxelGI specular -> SDFGI specular -> Sky radiance [Godot:G.5:Fallback] | SSR + GI specular provides a layered fallback. SDFGI/VoxelGI specular fills gaps that SSR cannot reach. Roughness cutoff at 0.7 leaves very rough surfaces to probes/GI. |
| O3DE | Multi-pass SSR (disabled by default): trace -> blur -> filter -> composite; can use HWRT [O3DE:G.5:SSR] | Multi-layer: Global IBL -> Outer probes -> Inner probes (stencil-based) [O3DE:G.5:Probes] | ReflectionScreenSpaceRayTracingPass (when enabled, uses TLAS) [O3DE:G.5:SSR] | SSR -> Inner probes -> Outer probes -> Global IBL -> Sky [O3DE:G.5:Fallback] | Sophisticated multi-layer probe system with stencil-based priority. SSR is available but off by default, leaving probes as the primary reflection source. |
| Filament | McGuire-Mara 2014 hierarchical ray march (previous frame, roughness < 0.707) [Filament:G.5:SSR] | None (single global IBL cubemap) [Filament:G.5:Probes] | None [Filament:G.5:Probes] | SSR -> IBL cubemap [Filament:G.5:Fallback] | SSR provides dynamic reflections for smooth surfaces. The absence of reflection probes means SSR miss = IBL only, with no spatial blending. Severe limitation for indoor scenes. |

**Summary:** Unreal's Lumen reflections with Hit Lighting represent the quality ceiling. Unity HDRP's PBR Accumulation SSR + Planar Probes is the strongest conventional approach. Godot benefits from GI specular as a unique intermediate fallback. O3DE's multi-layer probe system is well-designed but SSR being disabled by default limits dynamic reflection quality. Filament's single-IBL-only fallback is a hard ceiling.

---

### 1.7 Atmospheric Effects / Volumetrics

| Engine | Volumetric Fog | Sky System | Visual Payoff |
|--------|---------------|-----------|---------------|
| Unreal | Froxel-based (3D textures, temporal reprojection, particle injection) [Unreal:B.15:Volumetric-Fog] | Sky Atmosphere (LUT-based atmospheric scattering), Volumetric Clouds [Unreal:B.15:Sky] | Full volumetric pipeline with local fog volumes, particle injection, and temporal reprojection. Volumetric clouds add significant atmospheric realism. |
| Unity HDRP | Froxel-based (240x135x64 default), Volume Voxelization, Fog Volume materials via Shader Graph [Unity:B:Volumetric-Lighting] | Physically Based Sky (Bruneton & Neyret), HDRI Sky, Gradient Sky; Volumetric Clouds [Unity:I:Sky] | Comparable volumetric quality to Unreal. Shader Graph integration for fog materials is unique. Physically based sky with full atmospheric scattering. |
| Godot | Froxel-based compute (128^3 3D texture, temporal filtering, light/shadow/GI integration) [Godot:B:Volumetric-Fog] | Procedural and panoramic sky; no volumetric clouds found [Godot:B:Sky-Draw] | Good froxel-based volumetric fog with temporal filtering. Integrates with lights, shadows, and GI. No volumetric clouds is a gap. |
| O3DE | DeferredFogPass (height-based, disabled by default; no volumetric ray march) [O3DE:M:Volumetrics] | SkyAtmosphere (physically-based atmospheric scattering with LUTs) [O3DE:I:Sky-Systems] | Height-based fog only. No volumetric lighting or froxel-based fog. The physically-based sky atmosphere is sophisticated (transmittance/view/volume LUTs). |
| Filament | Distance-based + height-based fog (no volumetric ray march) [Filament:M:Volumetrics] | N/A (application-provided sky) | Analytic fog with sun inscattering. No volumetric lighting, no 3D fog volumes. Mobile-appropriate simplicity. |

**Summary:** Unreal and Unity HDRP are closely matched with full froxel-based volumetric pipelines and volumetric clouds. Godot provides surprisingly capable volumetric fog for its tier. O3DE and Filament rely on simpler fog models without volumetric ray marching.

---

### 1.8 Post-Processing / Exposure / Tonemapping

| Engine | Auto Exposure | Tonemapping | Bloom | Pre-Exposure | DOF | Motion Blur |
|--------|--------------|------------|-------|--------------|-----|-------------|
| Unreal | Histogram-based (64-bin) with temporal adaptation [Unreal:K:Auto-Exposure] | Filmic (custom ACES-inspired) [Unreal:K:Tonemapping] | Standard Gaussian + FFT Convolution [Unreal:K:Bloom] | Yes [Unreal:K:Auto-Exposure] | Cinematic DOF (procedural bokeh) [Unreal:K:DOF] | Per-object + camera [Unreal:K:Motion-Blur] |
| Unity HDRP | Histogram (64-bin, percentile), Curve Mapping, Physical Camera [Unity:K:Exposure] | None, Neutral, ACES (Filmic), Custom, External LUT [Unity:K:Tonemapping] | Energy-conserving mip pyramid + Lens Dirt + screen-space lens flares [Unity:K:Bloom] | Yes (previous frame exposure applied before storing lighting) [Unity:K:Pre-Exposure] | After TAA, before motion blur [Unity:K:DOF] | Per-object + camera [Unity:K:Motion-Blur] |
| Godot | Log-average luminance reduction, temporal adaptation [Godot:K:Auto-Exposure] | Linear, Reinhard, Filmic, ACES (fitted), AgX [Godot:K:Tonemapping] | Gaussian glow (7 mip levels) [Godot:K:Bloom] | No [Godot:K:Auto-Exposure] | Bokeh DOF (compute or raster) [Godot:K:DOF] | None found [Godot:K:Motion-Blur] |
| O3DE | Eye adaptation (1x1x1 compute, persistent buffer) [O3DE:K:Tonemapping] | ACES Output Transform, Reinhard, ACES Fitted, ACES Filmic, Filmic, Passthrough, sRGB [O3DE:K:Tonemapping] | Multi-pass (Downsample -> Blur -> Composite) [O3DE:K:Bloom] | Not found [O3DE:K:Tonemapping] | Tile-based DOF (new implementation) [O3DE:K:DOF] | Tile-based motion blur [O3DE:K:Post-Processing] |
| Filament | None built-in (application-driven EV100 utilities) [Filament:K:Auto-Exposure] | ACESLegacy (default), ACES, Filmic, PBR Neutral, AgX, GT7, Generic, Linear [Filament:K:Tonemapping] | Multi-level progressive downscale + Gaussian + upsample (3-12 levels) [Filament:K:Bloom] | Yes (previous frame exposure applied to light intensities) [Filament:K:Pre-Exposure] | Multi-pass physically-based DOF (anamorphic bokeh) [Filament:K:DOF] | None found [Filament:K:Motion-Blur] |

**Summary:** Unreal and Unity HDRP have the most complete post-processing stacks. Pre-exposure (Unreal, Unity, Filament) is critical for physical light unit precision. Godot's AgX and Filament's PBR Neutral/GT7 tonemappers are modern alternatives to ACES. Motion blur is absent from Godot and Filament.

---

### 1.9 Temporal Stability

| Engine | Primary AA | Motion Vectors | Temporal Upscaling | Key Weakness |
|--------|-----------|----------------|-------------------|--------------|
| Unreal | TSR (custom temporal upscaler) [Unreal:J:TSR] | Per-pixel from base pass / Nanite; skeletal via GPU skin cache; WPO opt-in [Unreal:J:Motion-Vectors] | TSR with history resurrection [Unreal:J:TSR] | Deep temporal dependency means all systems degrade simultaneously on motion vector failure [Unreal:S:Temporal-Everything] |
| Unity HDRP | TAA (history reprojection, neighborhood clamping) [Unity:J:TAA] | Per-Object (prepass) + Camera (fullscreen) [Unity:J:Motion-Vectors] | DLSS (three injection points) [Unity:J:TAA] | TAA incompatible with MSAA and Dynamic Resolution. Ghosting in extreme motion. [Unity:J:TAA] |
| Godot | TAA (custom) / FSR2 / MetalFX Temporal [Godot:J:AA-Methods] | Per-object in RENDER_LIST_MOTION; camera-only via depth reprojection for static [Godot:J:Motion-Vectors] | FSR2, MetalFX Temporal [Godot:J:FSR2] | SDFGI needs multiple frames to converge; camera cuts cause visible reconvergence [Godot:J:Known-Instability] |
| O3DE | MSAA 2x (default), TAA disabled by default [O3DE:J:AA-Methods] | Camera MV (fullscreen) + Mesh MV (DrawListTag "motion") [O3DE:J:Motion-Vectors] | None found [O3DE:J:AA-Methods] | No temporal upscaling. TAA disabled by default means no subpixel sampling. MSAA 2x is minimal edge AA only. [O3DE:J:AA-Methods] |
| Filament | TAA (optional), MSAA, FXAA [Filament:J:AA-Methods] | None (camera-only reprojection) [Filament:J:Motion-Vectors] | TAA with upscaling option [Filament:J:TAA] | No per-pixel motion vectors. All dynamic objects ghost. The engine's most significant temporal artifact. [Filament:J:Ghosting-Mitigation] |

**Summary:** Unreal's TSR with history resurrection is the most advanced temporal system but creates deep temporal coupling. Unity HDRP's TAA is solid with proper motion vectors. Godot's FSR2 integration partially compensates for simpler infrastructure. O3DE's default MSAA-only configuration is the weakest temporal setup. Filament's absence of per-pixel motion vectors makes TAA fundamentally unreliable on dynamic scenes.

---

### 1.10 Scene Composition Dependencies

Every engine's realism ceiling depends on scene setup, but the severity varies:

**Unreal:** Least setup-dependent. Nanite eliminates LOD authoring. Lumen provides dynamic GI without baking. VSM provides automatic shadow coverage. TSR is always-on. The main composition dependency is ensuring motion vectors are correct (WPO materials need opt-in velocity). [Unreal:S:Temporal-Everything]

**Unity HDRP:** Moderate setup. Physical light units require correct values. Volume framework configures all environmental settings spatially. APV requires baking. SSGI replaces probes when active but is screen-space-limited. [Unity:A.5:Design-Intent]

**Godot:** High setup dependency. SDFGI requires explicit enable and cascade configuration. VoxelGI nodes need manual placement and bounds. Reflection probes require manual placement. Without any GI setup, scenes fall back to flat environment ambient. [Godot:P:Scene-Composition]

**O3DE:** High setup dependency. DiffuseProbeGrid requires RT hardware and explicit configuration. SSR disabled by default. TAA disabled by default. The default pipeline is conservative -- users must opt into most quality features. [O3DE:S:Conservative-Defaults]

**Filament:** Requires a pre-computed IBL. Without it, there is no ambient/indirect lighting at all. Single IBL cannot represent spatially varying environments. Scene quality is entirely dependent on IBL quality and suitability. [Filament:G:Scene-Constraints]

---

## 2. Three-Dimensional Analysis

### 2.1 Feature Presence

Does the engine have this capability at all?

| Capability | Unreal | Unity HDRP | Godot | O3DE | Filament |
|-----------|--------|------------|-------|------|----------|
| Virtual Geometry (Nanite-class) | Yes | No | No | No | No |
| GPU-Driven Rendering | Yes (Nanite) | Yes (GPU Resident Drawer) | No | No | No |
| Real-Time Dynamic GI | Yes (Lumen) | Partial (SSGI) | Yes (SDFGI, VoxelGI) | Yes (DiffuseProbeGrid, RT only) | No |
| Baked GI (Probes/Lightmaps) | Yes | Yes (APV, lightmaps) | Yes (LightmapGI) | No (default pipeline) | No |
| Hardware RT Reflections | Yes (Lumen HWRT) | Yes (SSR Mixed mode) | No | Yes (optional TLAS-based) | No |
| Area Lights (real-time) | Yes | Yes (Rectangle, Tube) | No | Yes (Disk, Capsule, Quad, Polygon) | No (sun-disc only) |
| Virtual Shadow Maps | Yes | No | No | No | No |
| Contact Shadows | Yes | Yes (1 light) | No | No | Yes (SSCT) |
| Volumetric Fog (froxel-based) | Yes | Yes | Yes | No | No |
| Temporal Upscaling | Yes (TSR) | Yes (DLSS) | Yes (FSR2) | No | Partial (TAA upscaling) |
| Per-Pixel Motion Vectors | Yes | Yes | Yes | Yes | No |
| Motion Blur | Yes | Yes | No | Yes | No |
| Order-Independent Transparency | No (default) | No | No | No | No |
| Stochastic Light Sampling | Yes (MegaLights) | No | No | No | No |
| Physical Light Units | Yes | Yes | No | Yes | Yes |
| Pre-Exposure | Yes | Yes | No | No | Yes |
| Camera-Relative Rendering | Yes (LWC) | Yes (default) | No | No | No |
| Decal System | Yes (DBuffer) | Yes (DBuffer + Surface Gradients) | Yes (cluster-indexed) | Yes (tile-culled) | No |
| Subsurface Scattering | Yes (screen-space, diffusion profiles) | Yes (screen-space, diffusion profiles) | Yes (screen-space) | Yes (screen-space compute) | Partial (wrap diffuse + IBL) |

---

### 2.2 Quality Contribution

How much does each feature actually improve perceived realism? Ranked within each bucket by perceptual impact.

**Geometry:** Nanite (Unreal) has the single highest quality contribution of any feature across all engines. It eliminates the most universal visual compromise in real-time rendering: manual LOD degradation. No other engine matches this. [Unreal:P:Geometric-Detail]

**Materials:** Energy-compensated Cook-Torrance is baseline across all five. The incremental quality from Substrate layering (Unreal) or StackLit dual-lobe (Unity) is visible but narrower than the GI gap. Material fidelity differences are most apparent in close-up character rendering. [Unreal:P:Material-Quality] [Unity:D:BRDF]

**Direct Lighting:** Area lights (Unreal, Unity, O3DE) contribute noticeably. The difference between a point light and a rectangle area light is visible in highlight shapes and falloff patterns. Physical light units (all except Godot) improve consistency across lighting conditions. [Unity:E:Area-Lights] [O3DE:E:Light-Types]

**Shadows:** PCSS contact-hardening penumbra (Unreal, Unity, Godot, Filament) transforms shadows from "game-looking" to "cinematic." VSM per-pixel shadows (Unreal only) add further realism for high-detail geometry. Contact shadows (Unreal, Unity, Filament) ground small objects convincingly. [Unity:P:Realism-Drivers] [Unreal:P:Shadow-Quality]

**Diffuse GI:** The highest-impact bucket after geometry. The difference between IBL-only and multi-bounce GI is dramatic -- it transforms flat-lit scenes into believable spaces. Lumen (Unreal) > SDFGI (Godot) > SSGI (Unity) > DiffuseProbeGrid (O3DE, when available) >>> IBL-only (Filament). [Godot:P:Indirect-Lighting] [Filament:P:GI-Limitation]

**Reflections:** SSR is universally high-impact for smooth surfaces. The quality gap between engines narrows for rough surfaces where reflections fade into diffuse GI. Lumen Hit Lighting (Unreal) provides the most noticeable quality jump for mirror-like surfaces. [Unreal:G.5:Roughness-Quality]

**Atmosphere:** Volumetric fog (Unreal, Unity, Godot) adds significant depth perception and mood. Its absence (O3DE, Filament) is noticeable in any outdoor or atmospheric scene. [Godot:P:Atmospheric-Effects]

**Post-Processing:** Pre-exposure (Unreal, Unity, Filament) prevents highlight clamping that would otherwise undermine physical lighting. Tonemapping choice is visible but less impactful than lighting. Bloom and DOF contribute to "cinematic" quality perception. [Unity:K:Pre-Exposure]

---

### 2.3 Robustness Under Stressed Scenes

Does the feature hold up under difficult conditions?

**Foliage:**
- Unreal: Nanite Foliage (experimental, 5.7) with voxelization for distance, skeletal animation for wind. Best handling. TSR thin geometry detection mitigates shimmer. [Unreal:M:Foliage]
- Unity HDRP: Alpha-tested with TAA smoothing, LOD crossfade. Standard approach, competent. [Unity:M:Foliage]
- Godot: Alpha-test with MSAA/TAA. No specialized foliage path. Sorting issues with transparent foliage. [Godot:M:Foliage]
- O3DE: Standard forward rendering with alpha-test. MSAA edge shimmer without TAA (which is off by default). [O3DE:M:Foliage]
- Filament: Alpha-masked with MSAA. TAA ghosting on wind-animated foliage due to missing motion vectors. [Filament:M:Foliage]

**Translucency:**
- All five engines use back-to-front per-object sorting without OIT in the default path. Sorting failures are universal. [Unreal:M:Translucency] [Unity:M:Translucency] [Godot:M:Translucency] [O3DE:M:Translucency] [Filament:M:Translucency]
- Unreal: Translucent Lighting Volume provides approximate lighting. MegaLights adds translucent shadowing in 5.7. [Unreal:B.16:Translucency]
- Unity HDRP: Color pyramid for refraction, low-res transparent pass, separate water system. [Unity:B:Transparent-Rendering]

**Fast Motion:**
- Unreal: TSR handles well with correct motion vectors; degrades when WPO lacks velocity output. [Unreal:J:Failure-Cases]
- Unity HDRP: TAA ghosting in extreme motion. SSR speed rejection (PBR Accumulation mode) helps. [Unity:J:TAA]
- Godot: TAA/FSR2 handles typical motion. SDFGI reconvergence on camera cuts. [Godot:J:Known-Instability]
- O3DE: MSAA-only default means no temporal artifacts but also no temporal quality improvements. [O3DE:J:AA-Methods]
- Filament: Fundamental ghosting on all dynamic objects due to missing motion vectors. [Filament:J:Ghosting-Mitigation]

**Nighttime / High-Contrast:**
- Unreal: Lumen noise increases in low light. MegaLights enables many small shadow-casting lights. Auto exposure adapts. [Unreal:M:Nighttime]
- Unity HDRP: Physical units naturally handle nighttime. Histogram exposure with percentile clipping handles high contrast. Pre-exposure prevents clamping. [Unity:M:Nighttime]
- Godot: Auto-exposure handles adaptation. Low-light stresses SDFGI convergence visibility. AgX tonemapper handles high contrast best. [Godot:M:Nighttime]
- O3DE: Eye adaptation with PQ transfer function for HDR displays. Low-light may show SSAO banding (R8_UNORM precision). [O3DE:M:Nighttime]
- Filament: Physical exposure model handles wide luminance range well. R11F_G11F_B10F may clip in extreme contrast; RGB16F avoids this. [Filament:M:Nighttime]

**Large Worlds:**
- Unreal: Large World Coordinates + World Partition + Nanite streaming + Lumen clipmaps. Best large-world support. [Unreal:M:Terrain]
- Unity HDRP: Camera-relative rendering eliminates precision loss. APV streaming for probes. [Unity:N:Large-World]
- Godot: No camera-relative rendering. SDFGI cascades centered on camera. Linear scene cull may bottleneck at high instance counts. [Godot:M:Terrain]
- O3DE: No camera-relative rendering found. D32_FLOAT depth mitigates some precision issues. [O3DE:M:Terrain]
- Filament: No camera-relative rendering. No terrain system. Brute-force frustum culling. Not designed for large worlds. [Filament:M:Terrain]

---

## 3. What Is Doing the Heavy Lifting?

Across engines, the top systems carrying the most perceptual realism cluster into a consistent hierarchy, though engines achieve realism through different combinations:

### Universal Heavy Lifters (all engines that have them)

1. **Diffuse GI / Indirect Lighting** -- The single largest quality differentiator. The gap between IBL-only and multi-bounce GI is larger than any other single feature difference. Engines without real-time GI (Filament) have a hard realism ceiling regardless of how good their other systems are. [Filament:P:GI-Limitation] [Godot:P:Indirect-Lighting] [Unreal:P:Lighting-Realism]

2. **PBR BRDF with energy compensation** -- The universal foundation. All five engines implement this at a high level. The quality difference between engines is in the details (specialized lobes, layering) rather than the fundamentals. [Filament:P:Material-Model] [Godot:P:Material-Fidelity]

3. **Shadow system (especially contact-hardening penumbra)** -- PCSS/DPCF transforms shadow quality. Engines with only PCF or ESM (O3DE default) lack the distance-dependent penumbra that grounds objects in the scene. [Godot:P:Shadow-System] [Unity:P:Realism-Drivers]

### Engine-Specific Strategies

**Unreal achieves realism through temporal-everything:**
Nanite + Lumen + VSM + TSR + MegaLights form a tightly coupled temporal system. Each subsystem is incomplete per-frame but converges over time. The strategy is: invest everything in temporal amortization, sacrifice single-frame quality. [Unreal:S:Temporal-Everything]

**Unity HDRP achieves realism through physical correctness:**
Physical light units + pre-exposure + multi-scattering GGX + histogram exposure + ACES color grading in ACES color spaces. The strategy is: get the physics right at every stage, compensate for screen-space limitations with RT fallbacks. [Unity:P:Realism-Drivers]

**Godot achieves realism through layered GI:**
SDFGI + VoxelGI + SSIL + volumetric fog. The strategy is: provide multiple GI tiers that trade quality for cost, plus atmospheric effects to add depth. Material and shadow quality are solid but not differentiating. [Godot:P:Top-Systems]

**O3DE achieves realism through area lights and modularity:**
The widest area light type variety (including polygon lights) combined with RT-based probe GI when available. The strategy is: modular features via Gems, strong direct lighting, rely on scene setup. [O3DE:P:Realism-Contributors]

**Filament achieves realism through material precision:**
The most rigorously documented PBR implementation with careful attention to numerical precision. The strategy is: make what you do render look perfect per-pixel, accept that ambient/indirect quality is limited. [Filament:P:Material-Model]

---

## 4. Failure Mode Comparison

### 4.1 Universal Concerns (all engines)

| Artifact | Prevalence | Root Cause | Common Mitigation |
|----------|-----------|-----------|-------------------|
| **Transparency sorting failures** | Universal | Per-object sort only, no OIT in any default path | Back-to-front sort, manual priority, avoid intersecting transparent meshes [Unreal:M:Translucency] [Unity:M:Translucency] [Godot:M:Translucency] [O3DE:M:Translucency] [Filament:M:Translucency] |
| **Shadow acne / peter-panning** | Universal | Depth bias too low/high | Normal bias, receiver plane bias, per-cascade tuning [Unreal:N:Shadow-Acne] [Unity:F:Shadow-Bias] [Godot:N:Shadow-Acne] [Filament:F:Bias-Strategy] |
| **Screen-space effect edge artifacts** | Universal (where SS effects present) | No data beyond screen edges | Fallback chains (probes, IBL), RT for off-screen [Unity:N:SS-Edge-Artifacts] |
| **LOD popping** | All except Unreal (Nanite) | Discrete LOD switch without crossfade | Dithered crossfade (Unity), hysteresis (Godot), none (O3DE, Filament) [Unity:L:LOD] [Godot:N:LOD-Pop] |
| **Alpha-test foliage aliasing** | Universal | Binary alpha threshold creates hard edges | TAA/MSAA, alpha-to-coverage [Godot:M:Foliage] [Unity:M:Foliage] |

### 4.2 Engine-Specific Concerns

| Engine | Unique Failure Mode | Cause | Severity |
|--------|-------------------|-------|----------|
| **Unreal** | Compounding temporal failure: bad motion vectors corrupt TSR + Lumen + MegaLights simultaneously [Unreal:S:Temporal-Everything] | Deep temporal coupling across all subsystems | High -- no single-system isolation |
| **Unreal** | Lumen light leaking through thin geometry (SDF limitation) [Unreal:N:Light-Leaking] | SDF cannot represent sub-resolution geometry | Medium -- HWRT path solves it |
| **Unreal** | VSM page pool overflow causes shadow loss [Unreal:N:VSM-Pool] | Too many invalidated pages from dynamic geometry | Medium -- tunable pool size |
| **Unity HDRP** | Single contact shadow light limitation [Unity:N:Contact-Shadow] | Architecture allows only one light for screen-space shadow | Low -- use shadow maps for other lights |
| **Unity HDRP** | GBuffer normal compression losing angular precision [Unity:N:GBuffer-Compression] | 8-bit (12-12 octahedral) encoding | Low -- High Precision Normal Buffer option available |
| **Unity HDRP** | TAA incompatible with MSAA and Dynamic Resolution [Unity:J:TAA] | Architectural constraint | Medium -- forces choice between AA strategies |
| **Godot** | SDFGI reconvergence visible on camera cuts [Godot:N:Temporal-Instability] | Multi-frame convergence required for clean probes | Medium -- no reset mechanism in base TAA |
| **Godot** | SSS, SSR, DOF not supported with transparent backgrounds [Godot:N:Engine-Specific] | Forward renderer limitation with background transparency | Low -- niche scenario |
| **O3DE** | No GI at all without RT hardware (falls to IBL ambient) [O3DE:G:Fallback] | Hard RT dependency with no software fallback | High -- large hardware gap |
| **Filament** | All dynamic objects ghost in TAA (no motion vectors) [Filament:N:Ghosting] | Fundamental architectural omission | High -- unfixable without motion vector system |
| **Filament** | Single IBL means incorrect ambient in spatially-varying environments [Filament:N:Single-IBL] | No probe blending or spatial GI | High -- architectural limitation |

---

## 5. Fallback Ladder Comparison

### 5.1 GI Fallback Chains

| Engine | Chain | Graceful? |
|--------|-------|-----------|
| Unreal | Lumen HWRT -> Lumen SWRT (deprecated) -> SSGI -> DFAO -> Baked lightmaps [Unreal:G:Fallback] | Yes -- each tier maintains some indirect lighting |
| Unity HDRP | SSGI -> APV -> Light Probes -> Lightmaps -> Ambient/Sky [Unity:G:Fallback] | Partially -- SSGI replaces APV entirely (not additive); below SSGI the chain is baked-only |
| Godot | SDFGI -> VoxelGI -> LightmapGI -> Environment ambient [Godot:G:Fallback] | Yes -- each tier is exclusive per object; environment ambient is always available |
| O3DE | DiffuseProbeGrid (RT) -> IBL ambient only [O3DE:G:Fallback] | No -- single jump from full RT GI to ambient-only. No intermediate. |
| Filament | SH irradiance -> roughness-one cubemap -> dark [Filament:G:Fallback] | No -- terminal fallback is "dark." Without IBL, there is no ambient light. |

### 5.2 Reflection Fallback Chains

| Engine | Chain | Graceful? |
|--------|-------|-----------|
| Unreal | Lumen Hit Lighting -> Surface Cache -> SSR -> Reflection Captures -> Sky Light [Unreal:G.5:Fallback] | Yes -- five tiers with progressive quality reduction |
| Unity HDRP | SSR PBR Accumulation -> SSR Approximation -> Reflection Probes -> Planar Probes -> Sky [Unity:G.5:Fallback] | Yes -- graceful with spatial fallback through probes |
| Godot | SSR -> Probes -> VoxelGI specular -> SDFGI specular -> Sky radiance [Godot:G.5:Fallback] | Yes -- GI specular as intermediate fallback is unique and effective |
| O3DE | SSR (disabled by default) -> Inner probes -> Outer probes -> Global IBL -> Sky [O3DE:G.5:Fallback] | Yes structurally -- but SSR off by default means probes are the primary source |
| Filament | SSR -> IBL cubemap [Filament:G.5:Fallback] | Poor -- SSR miss goes directly to single global IBL. No spatial interpolation. |

### 5.3 Shadow Fallback Chains

| Engine | Chain | Graceful? |
|--------|-------|-----------|
| Unreal | VSM full cache -> VSM aggressive invalidation -> DF soft shadows -> Traditional CSM -> No shadows [Unreal:F:Fallback] | Yes -- multiple tiers with different cost/quality tradeoffs |
| Unity HDRP | PCSS (High) -> PCF (Medium/Low) -> No filtering; Screen-space shadows -> Shadow atlas -> Contact shadows -> Micro shadows -> None [Unity:F:Fallback] | Yes -- fine-grained quality levels plus complementary SS effects |
| Godot | PCSS -> PCF multi-sample -> PCF few samples -> Hard shadow -> No shadows [Godot:F:Fallback] | Yes -- progressive PCF sample count reduction |
| O3DE | CSM + ESM + Fullscreen buffer + blur -> CSM only -> No shadows [O3DE:F:Fallback] | Coarse -- only three levels, no per-light scaling |
| Filament | PCSS -> DPCF -> PCF -> Hard -> No shadow; VSM as separate tradeoff [Filament:F:Fallback] | Yes -- four quality tiers for conventional shadows plus VSM alternative |

### 5.4 Temporal Fallback Chains

| Engine | Chain | Graceful? |
|--------|-------|-----------|
| Unreal | TSR -> SMAA (experimental 5.7) [Unreal:K:SMAA] | Poor -- TSR is expected; SMAA is a spatial-only emergency fallback |
| Unity HDRP | TAA -> SMAA -> FXAA [Unity:J:TAA] | Yes -- three tiers from temporal to spatial |
| Godot | FSR2 -> TAA -> FXAA + SMAA; MSAA orthogonal [Godot:J:AA-Methods] | Yes -- multiple options including combinable paths |
| O3DE | MSAA 2x (default) -> TAA (disabled) -> SMAA (disabled) [O3DE:J:AA-Methods] | No -- MSAA is the only default; temporal options are opt-in and disabled |
| Filament | TAA -> MSAA -> FXAA [Filament:J:AA-Methods] | Yes structurally -- but TAA quality severely limited without motion vectors |

---

## 6. Quality Cliffs

A quality cliff is where a small change in conditions causes a disproportionately large degradation. Cross-engine comparison:

### 6.1 GI Quality Cliffs

| Condition | Unreal | Unity HDRP | Godot | O3DE | Filament |
|-----------|--------|------------|-------|------|----------|
| RT hardware absent | SWRT fallback (deprecated), then SSGI/DFAO [Unreal:G:Fallback] | SSGI screen-space only; no off-screen indirect [Unity:G:SSGI] | SDFGI unaffected (no RT needed) [Godot:G:SDFGI] | **Cliff: full GI -> ambient only** [O3DE:G:Fallback] | N/A (no GI regardless) |
| Camera cut / teleport | All temporal GI requires reconvergence [Unreal:M:Nighttime] | SSGI history invalid [Unity:G:SSGI] | SDFGI visible multi-frame reconvergence [Godot:N:Temporal-Instability] | Probes accumulate from scratch [O3DE:G:DiffuseProbeGrid] | N/A |
| Indoor/outdoor transition | Lumen handles dynamically [Unreal:G:Lumen] | SSGI handles; APV requires baked transition [Unity:G:SSGI] | SDFGI blends at cascade boundary with environment ambient [Godot:G:SDFGI-Details] | Probes must cover both; ambient-only gap possible [O3DE:G:Fallback] | **Cliff: single IBL incorrect for one environment** [Filament:P:GI-Limitation] |

### 6.2 Shadow Quality Cliffs

| Condition | Unreal | Unity HDRP | Godot | O3DE | Filament |
|-----------|--------|------------|-------|------|----------|
| Many dynamic shadow casters | VSM page pool pressure; can overflow [Unreal:N:VSM-Pool] | Shadow atlas contention; dynamic resolution scaling helps [Unity:F:Shadow-Atlas] | Shadow atlas subdivision limits resolution per light [Godot:F:Resolution] | Linear cost scaling with lights [O3DE:O:Shadow-Maps] | Linear cost scaling; no caching [Filament:O:Shadows] |
| Shadow resolution below threshold | VSM: distant pages drop to coarse clipmap level [Unreal:F:Directional-Clipmaps] | **Cliff: visible cascade boundary** when cascade count too low [Unity:F:CSM] | Visible cascade transition; no smooth blending [Godot:F:Technique] | Low cascade count = visible transitions [O3DE:O:Shadow-Maps] | Shadow far attenuation fades out [Filament:F:Bias-Strategy] |

### 6.3 Temporal Quality Cliffs

| Condition | Unreal | Unity HDRP | Godot | O3DE | Filament |
|-----------|--------|------------|-------|------|----------|
| TSR/TAA render percentage below ~50% | **Cliff: TSR quality noticeably degrades; thin geometry shimmers** [Unreal:O:TSR] | N/A (no native temporal upscaling) | FSR2 handles; TAA-only cannot upscale aggressively [Godot:J:FSR2] | N/A | N/A |
| WPO / UV animation without velocity | **Cliff: TSR + Lumen + MegaLights all degrade** [Unreal:J:Failure-Cases] | TAA ghosts locally [Unity:J:TAA] | TAA ghosts locally [Godot:J:Known-Instability] | MSAA unaffected [O3DE:J:AA-Methods] | All objects ghost regardless [Filament:J:Ghosting-Mitigation] |

### 6.4 Material Quality Cliffs

| Condition | Unreal | Unity HDRP | Godot | O3DE | Filament |
|-----------|--------|------------|-------|------|----------|
| Complex layered materials | Substrate adaptive GBuffer: 10-30% overhead for complex layers [Unreal:O:Substrate] | StackLit: most expensive shader, not default [Unity:D:Material-Types] | No layered material system | No layered material system | No layered material system |
| GBuffer precision limit | Substrate adaptive per-pixel; legacy 8-bit [Unreal:C:Substrate-GBuffer] | **Cliff: 12-12 octahedral normal loses precision for fine normal detail** [Unity:N:GBuffer-Compression] | N/A (forward, no GBuffer) | N/A (forward, split outputs) | N/A (forward, no GBuffer) |

---

## 7. Stressed Scene Categories

### 7.1 Foliage

| Engine | Handling Quality | Key Weakness |
|--------|-----------------|--------------|
| Unreal | Best. Nanite Foliage (experimental) with voxelization, skeletal wind, proper motion vectors. TSR thin geometry detection. [Unreal:M:Foliage] | Experimental status; incomplete physics/collision/wind. |
| Unity HDRP | Good. TAA smooths alpha edges. LOD crossfade. GPU Resident Drawer batches identical plants. [Unity:M:Foliage] | Shadow map aliasing on fine geometry. |
| Godot | Adequate. Alpha-test + TAA/MSAA. No specialized foliage path. [Godot:M:Foliage] | Sorting issues with transparent foliage. No crossfade. |
| O3DE | Weak. Standard forward, MSAA 2x only by default. [O3DE:M:Foliage] | No TAA by default means shimmer on alpha-tested edges. |
| Filament | Weak. Alpha-masked + MSAA. TAA ghosting on wind animation (no motion vectors). [Filament:M:Foliage] | Animated foliage guaranteed to ghost. |

### 7.2 Translucency / Particles

| Engine | Handling Quality | Key Weakness |
|--------|-----------------|--------------|
| Unreal | Best. Translucent Lighting Volume, MegaLights translucent shadowing (5.7), Niagara GPU particles with volumetric fog injection. [Unreal:M:Translucency] [Unreal:M:Particles] | Coarse Translucent Lighting Volume. No default OIT. |
| Unity HDRP | Good. Color pyramid refraction, separate water system, VFX Graph with full HDRP shaders, volumetric particle output. [Unity:M:Translucency] [Unity:M:Particles] | Low-res transparent rendering introduces edge artifacts. |
| Godot | Adequate. Forward transparency with cluster lighting. GPU particles. Volumetric fog. [Godot:M:Translucency] [Godot:M:Particles] | Per-emitter particle sort, not global. |
| O3DE | Weak. Same forward lighting as opaque (consistent). No volumetric fog. No built-in particle system. [O3DE:M:Translucency] [O3DE:M:Particles] | No dedicated particle renderer found in default pipeline. |
| Filament | Weak. Blended pass with refraction support (4-wavelength dispersion). No volumetric lighting. No particle system. [Filament:M:Translucency] [Filament:M:Particles] | Application must provide particle system. No volumetric effects. |

### 7.3 Decals

| Engine | Handling Quality | Key Weakness |
|--------|-----------------|--------------|
| Unreal | Best. DBuffer decals after PrePass, modify G-buffer properties. [Unreal:B:DBuffer-Decals] | Require depth prepass. Bandwidth pressure from layering. |
| Unity HDRP | Best. DBuffer + Surface Gradients for normal accumulation. Rendering Layers for selective application. [Unity:M:Decals] | Additive normal blending 45-degree constraint (unless High Precision Normal Buffer). |
| Godot | Good. Cluster-indexed projected decals, per-fragment in forward. [Godot:M:Decals] | Stretching on near-parallel surfaces. Cluster element limit. |
| O3DE | Good. Tile-culled decals (treated as light type). [O3DE:M:Decals] | Bounded by tile light budget. |
| Filament | None. No decal system found. [Filament:M:Decals] | Complete absence. |

### 7.4 Emissives (as GI contributors)

| Engine | Handling Quality | Key Weakness |
|--------|-----------------|--------------|
| Unreal | Best. Emissive materials contribute to Lumen Surface Cache. Light propagated as GI without placed lights. Demonstrated at scale (Matrix Awakens). [Unreal:M:Emissives] | Small bright emissive areas cause Lumen noise. Surface Cache resolution limits. |
| Unity HDRP | Good. Emission supported with physical units. SSGI captures emissive contribution (excludes from AO combination). [Unity:M:Emissives] | SSGI screen-space limitation for emissive bounce. Bloom required to sell brightness. |
| Godot | Good. SDFGI captures emission via voxelization for indirect lighting. [Godot:M:Emissives] | SDFGI resolution limits emissive bounce precision. |
| O3DE | Adequate. Emissive material property. Bloom picks up bright pixels. No GI propagation from emissives unless DiffuseProbeGrid captures them. [O3DE:M:Emissives] | No dedicated emissive GI path. |
| Filament | Adequate. HDR emissive contributes to bloom. No emissive GI bounce. [Filament:M:Emissives] | Emissive surfaces cannot illuminate surroundings. |

### 7.5 Skinned Meshes

| Engine | Handling Quality | Key Weakness |
|--------|-----------------|--------------|
| Unreal | Best. GPU Skin Cache, Nanite Skinned Meshes (experimental 5.5+), bone-driven motion vectors. [Unreal:M:Skinned] | Nanite skinned still experimental. WPO on Nanite poorly supported. |
| Unity HDRP | Good. GPU vertex skinning, per-object motion vectors in prepass. [Unity:M:Skinned] | SSGI Mixed mode cannot capture deformed geometry. |
| Godot | Good. Compute shader skinning (skeleton.glsl) pre-pass. Participates in all passes. [Godot:M:Skinned] | Standard pipeline, no specialized treatment. |
| O3DE | Good. Compute-based MorphTarget + Skinning pre-passes. [O3DE:M:Skinned] | Potential frame-behind for motion vectors. |
| Filament | Good. Hardware skinning via SkinningBuffer + MorphTargetBuffer. [Filament:M:Skinned] | No motion vectors = skinned animation ghosts in TAA. |

### 7.6 Terrain / Large Worlds

| Engine | Handling Quality | Key Weakness |
|--------|-----------------|--------------|
| Unreal | Best. World Partition streaming, HLOD, Nanite terrain/rocks, LWC for arbitrary world size. [Unreal:M:Terrain] | Streaming pop-in at cell boundaries. Lumen Surface Cache struggles with very large vistas. |
| Unity HDRP | Good. Camera-relative rendering, Terrain Lit (8 layers), APV streaming, GPU Resident Drawer. [Unity:M:Terrain] | 8-layer terrain limit. Terrain LOD transitions visible without crossfade. |
| Godot | Adequate. No built-in terrain. SDFGI cascades scale with camera. [Godot:M:Terrain] | Linear scene cull may bottleneck. No camera-relative rendering. |
| O3DE | Adequate. Terrain Gem exists but integrates through standard Forward. D32_FLOAT depth. [O3DE:M:Terrain] | No camera-relative rendering. No virtual geometry for terrain. |
| Filament | Poor. No terrain system, no streaming, no camera-relative rendering. Brute-force culling. [Filament:M:Terrain] | Not designed for large worlds. |

### 7.7 Nighttime / High-Contrast

| Engine | Handling Quality | Key Weakness |
|--------|-----------------|--------------|
| Unreal | Best. Lumen + MegaLights handles emissive-driven night lighting. Auto-exposure adapts. [Unreal:M:Nighttime] | Lumen noise increases in low light. Stochastic variance visible. |
| Unity HDRP | Good. Physical units + pre-exposure + histogram exposure + metering masks. [Unity:M:Nighttime] | Auto-exposure temporal "pumping" in high contrast. Volumetric fog noise at low light. |
| Godot | Adequate. Auto-exposure. AgX handles high contrast well. [Godot:M:Nighttime] | SDFGI convergence more visible in low light. Shadow bias more noticeable. |
| O3DE | Adequate. Eye adaptation + PQ for HDR. [O3DE:M:Nighttime] | Eye adaptation lag. R8_UNORM SSAO banding in dark areas. |
| Filament | Adequate. Physical exposure model. Night adaptation in color grading. [Filament:M:Nighttime] | R11F_G11F_B10F may clip in extreme contrast (RGB16F avoids). |

---

## Appendix: Traceability Key

All claims in this document reference Phase 1 reports using the format `[Engine:Section:topic]`:
- `Engine` = Godot, Filament, Unreal, O3DE, Unity
- `Section` = Phase 1 report section letter/number (A through S)
- `topic` = specific subsection or topic within that section

When a claim synthesizes across multiple engines, all supporting references are listed.

---

*End of synthesis.*
