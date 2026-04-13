# Filament v1.70.2 — Rendering Pipeline Deep Dive

```
Engine:           Filament
Release Tag:      v1.70.2
Commit SHA:       426db0a0 (tagged "Release Filament 1.70.2")
Docs Version:     Filament.md.html and Materials.md.html from docs_src/src_markdeep/ at same commit
Default Path:     Vulkan backend, FeatureLevel 1+, highest quality settings, post-processing enabled,
                  desktop (non-mobile) codepaths — note Filament is mobile-first so "desktop" means
                  TARGET_MOBILE is NOT defined, FILAMENT_QUALITY = FILAMENT_QUALITY_HIGH
Researcher:       Phase 1 Filament Agent
Date:             2026-04-02
Entry Points:     filament/src/details/Renderer.cpp, filament/src/RendererUtils.cpp,
                  filament/src/PostProcessManager.cpp, filament/src/PostProcessManager.h,
                  filament/src/RenderPass.h, filament/src/RenderPass.cpp,
                  filament/src/Froxelizer.h, filament/src/Froxelizer.cpp,
                  filament/src/ShadowMap.h, filament/src/ShadowMapManager.h,
                  filament/src/ShadowMapManager.cpp, filament/src/Exposure.cpp,
                  filament/src/DFG.cpp, filament/src/ToneMapper.cpp,
                  filament/src/fg/FrameGraph.h, filament/src/fg/FrameGraphTexture.h,
                  filament/include/filament/Options.h, filament/include/filament/ColorGrading.h,
                  filament/include/filament/ToneMapper.h, filament/include/filament/Engine.h,
                  shaders/src/surface_brdf.fs, shaders/src/surface_shading_model_standard.fs,
                  shaders/src/surface_lighting.fs, shaders/src/surface_light_directional.fs,
                  shaders/src/surface_light_punctual.fs, shaders/src/surface_light_indirect.fs,
                  shaders/src/surface_light_reflections.fs, shaders/src/surface_shadowing.fs,
                  shaders/src/surface_ambient_occlusion.fs, shaders/src/surface_fog.fs,
                  shaders/src/surface_shading_reflections.fs,
                  docs_src/src_markdeep/Filament.md.html, docs_src/src_markdeep/Materials.md.html
```

---

## Section A: Pipeline Overview

### Forward, Deferred, Hybrid, or Other?

Filament is a **forward renderer**. There is no G-buffer. All lighting (direct, indirect, IBL, SSAO, SSR) is evaluated in a single forward color pass per fragment. The engine uses a clustered forward approach with froxel-based light culling.

**Evidence:** The main render loop in `details/Renderer.cpp:683-1577` constructs a single "Color Pass" that evaluates all materials with full lighting. There is no deferred geometry pass, no G-buffer creation pass, and no lighting-only pass. The color pass outputs directly to an HDR color buffer. [SOURCE: details/Renderer.cpp:1293-1299]

**Why forward:** Filament was designed mobile-first where bandwidth is the primary bottleneck. A forward renderer avoids the bandwidth cost of writing and reading a full G-buffer. The design docs explicitly state mobile performance as the primary goal. [SOURCE: docs_src/src_markdeep/Filament.md.html:1-50]

### Complete Pass List in Execution Order

1. **Shadow Pass** — Renders shadow maps for directional + punctual lights into a texture atlas
2. **Structure Pass** — Depth-only pre-pass at potentially reduced resolution (default 0.5x); used by SSAO and contact shadows
3. **Picking Pass** — Optional object-ID pass for mouse picking (culled if unused)
4. **SSAO Pass** — Screen-space ambient occlusion (SAO or GTAO) + optional bent normals
5. **SSR Pass** — Screen-space reflections ray-march pass (renders reflection-enabled objects with special SSR variant)
6. **Prepare Color Passes** — CPU-side setup: color grading subpass config, froxelization sync, ancillary buffer clears
7. **Color Pass** — Main forward color pass: depth prepass (DEPTH sub-pass) + opaque color (COLOR sub-pass) + fog (optional post-process) + blended transparency (BLENDED sub-pass) + optional color-grading-as-subpass
8. **Refraction Pass** — Replaces color pass when screen-space refraction is active; splits into opaque pass, SSR mipchain generation, then refractive+blended pass
9. **Custom Resolve / Uncompress** — MSAA custom resolve with tonemapping, or uncompress pass
10. **SSR History Export** — Detaches the linear color buffer for next frame's SSR history
11. **Depth Resolve** — Resolves MSAA depth if needed (Vulkan/older Metal)
12. **TAA** — Temporal anti-aliasing with history reprojection, neighborhood clamping, upscaling
13. **Depth of Field** — Multi-pass bokeh DOF
14. **Bloom** — Multi-level downscale + gaussian blur + upsample; optional lens flare
15. **Color Grading** — Tonemapping + bloom compositing + vignette + dithering (if not done as subpass)
16. **FXAA** — Fast approximate anti-aliasing on LDR output
17. **Upscale** — Dynamic resolution upscaling (bilinear, SGSR, or FSR1)
18. **Final Blit** — Resolves padding/guard-band, handles translucent blending to swapchain
19. **Present** — Forward to view render target via `fg.forwardResource()`

[SOURCE: details/Renderer.cpp:683-1577, structured reading of renderJob()]

### High-Level Data Flow Diagram

```
                            Shadow Atlas (2D Array)
                                   |
  Scene Geometry ──> [Structure Pass] ──> Depth Buffer (half-res)
                           |                    |
                           |              [SSAO Pass] ──> SSAO Buffer (2D Array: AO + bent normals)
                           |                    |
                           |              [SSR Pass] ──> Reflections Buffer ──> SSR Mipchain
                           |                    |              |
                           v                    v              v
                     [Color Pass] <── Shadow Atlas, SSAO, SSR, Structure
                           |
                     HDR Color Buffer (R11G11B10F or RGBA16F)
                           |
                     [TAA] ──> History Buffer
                           |
                     [DoF] ──> [Bloom] ──> Bloom Mipchain
                           |                    |
                     [Color Grading] <──────────┘
                           |
                     LDR Output (RGBA8)
                           |
                     [FXAA] ──> [Upscale] ──> [Final Blit] ──> Swapchain
```

### Frame Graph System

Filament uses a **transient frame graph** (render graph) system implemented in `filament/src/fg/`. A new `FrameGraph` object is constructed each frame in `renderJob()`. [SOURCE: details/Renderer.cpp:885-886]

- **Pass declaration:** Passes are declared via `fg.addPass<Data>(name, setup_lambda, execute_lambda)`. The setup lambda declares resource reads/writes/creates via a `FrameGraph::Builder`. The execute lambda receives concrete handles and a `DriverApi&`.
- **Resource allocation:** Resources are virtual during setup. After `fg.compile()`, the frame graph performs dead-pass culling (unreferenced passes are removed), computes resource lifetimes, and allocates concrete textures/render-targets from a `TextureCache` (aliasing pool). [SOURCE: fg/FrameGraph.h:57-100]
- **Dependency resolution:** The `DependencyGraph` (a DAG) tracks read/write edges between pass nodes and resource nodes. `compile()` performs a topological sort, determines first/last usage, and sets up discard flags. [SOURCE: fg/DependencyGraph.cpp]
- **Transient resources:** Textures are allocated from a cache (`TextureCache`) and reused across frames when dimensions/format match. The cache runs garbage collection each frame via `mResourceAllocator->gc()`. [SOURCE: details/Renderer.cpp:510]

### CPU/GPU Division

- **CPU:** Scene traversal, frustum culling (AABB-based via `Culler`), command sorting (radix sort on 64-bit keys), froxelization (light-to-froxel assignment, done on job system in parallel with frame graph compilation), shadow map cascade computation, LOD selection, UBO updates, frame graph setup + compile.
- **GPU:** All rendering passes. Draw calls are recorded into a command stream (`CommandStream`) on the CPU thread and dispatched to the driver thread. The driver thread translates to Vulkan/GL/Metal API calls.
- **Threading model:** Filament uses a producer-consumer model. The main thread records commands into a `CircularBuffer`. A dedicated driver thread consumes and executes them. A `JobSystem` handles parallel CPU work (culling, froxelization, command generation). [SOURCE: details/Renderer.cpp:663-681]

**Confidence:** high. **Verification:** verified-in-source.

---

## Section A.5: Renderer Identity / Design Intent

Filament is optimized for **mobile-first PBR rendering** with a strong emphasis on visual quality per watt. The design docs explicitly list "real-time mobile performance" as the #1 principle, followed by quality, ease of use, familiarity (physical units), flexibility, and small deployment size. [SOURCE: docs_src/src_markdeep/Filament.md.html:1-80]

Key design consequences:
- **Forward rendering** to minimize bandwidth (no G-buffer)
- **Froxel-based** light culling (CPU-side, UBO-based, no compute shaders required)
- **Mobile-precision-aware** shader math (mediump paths, Lagrange identity for GGX, fp16 overflow prevention)
- **Single directional light** (the "sun") — not a limitation per se but a design simplification
- **IBL as the primary GI solution** — no probe-based GI, no voxel GI, no radiosity; diffuse GI is entirely spherical harmonics + pre-filtered cubemap
- **Conservative post-processing** — TAA, bloom, DOF, color grading, FXAA, fog, SSAO, SSR are all optional; when disabled the path is extremely lightweight
- **Shader permutation system** via `Variant` flags rather than uber-shaders — keeps shader complexity manageable

On desktop, Filament's "high quality" path enables: full Smith-GGX (not the fast approximation), sun-as-area-light, higher SSAO sample counts, higher-quality IBL diffuse irradiance (4-tap filtered roughness-one level), and DPCF/PCSS soft shadows.

**Confidence:** high. **Verification:** verified-in-source + verified-in-docs.

---

## Section B: Per-Pass Dataflow Artifact

### Pass: Shadow

```
Pass: Shadow
  Inputs:              Scene geometry (shadow casters/receivers), light view-projection matrices
  Outputs:             Shadow atlas texture (sampler2DArray)
                       - PCF: DEPTH32F or DEPTH24 (comparison sampler)
                       - VSM: RG16F or RGBA16F (regular sampler, stores moments)
  Coordinate spaces:   Light space (per-cascade/per-light), clip space
  Temporal deps:       None (fully recomputed each frame)
  Resource formats:    2D array texture; atlas dimension configurable per-light
                       PCF default: DEPTH32F; VSM: RG16F (highPrecision=false) or RGBA32F (highPrecision=true)
                       Max layers: CONFIG_MAX_SHADOW_LAYERS = 64
                       Max shadow maps: CONFIG_MAX_SHADOWMAPS = 128 (with shadow allocator feature)
  Update frequency:    Per-frame
  Later consumers:     Color Pass (shadow sampling), Debug Shadow Cascade Visualization
  Cost driver:         Number of shadow-casting lights * number of cascades * scene triangle count in shadow frustum
                       Directional light: up to CONFIG_MAX_SHADOW_CASCADES = 4 cascades
  Evidence:            [SOURCE] ShadowMapManager.h:80, ShadowMapManager.cpp:119-120, ShadowMap.h:87-104
                       [SOURCE] details/Renderer.cpp:967-976
                       [SOURCE] libs/filabridge/include/private/filament/EngineEnums.h:116-128
```

### Pass: Structure (Depth Pre-Pass)

```
Pass: Structure
  Inputs:              Scene geometry (visible renderables), camera matrices
  Outputs:             Depth texture at reduced resolution (default 0.5x)
                       Optional: picking texture (RGBA32UI for object ID)
  Coordinate spaces:   View space, clip space
  Temporal deps:       None
  Resource formats:    DEPTH32F (or DEPTH24 on ES2), resolution = svp * aoOptions.resolution (default 0.5)
  Update frequency:    Per-frame
  Later consumers:     SSAO Pass, SSR Pass (ray marching), Contact Shadows, Fog (post-process depth)
  Cost driver:         Scene triangle count * resolution scale; depth-only so no fragment shading
  Evidence:            [SOURCE] details/Renderer.cpp:1072-1077
                       [SOURCE] PostProcessManager.h:104-111
```

### Pass: SSAO

```
Pass: SSAO
  Inputs:              Structure depth buffer (sampled)
  Outputs:             SSAO buffer: 2D array texture
                       Layer 0: AO value (R8 or RGB8)
                       Layer 1: Bent normals (RGB8, optional when bentNormals=true)
  Coordinate spaces:   Screen space (UV), view space (for depth reconstruction)
  Temporal deps:       None (no temporal accumulation in SSAO itself)
  Resource formats:    RGB8 (when bilateral filter or bent normals enabled), R8 otherwise
                       Resolution: structure pass resolution (default half-res)
  Update frequency:    Per-frame
  Later consumers:     Color Pass (sampled as sampler0_ssao in surface_ambient_occlusion.fs)
  Cost driver:         Sample count per pixel (7/11/16/32 depending on quality), bilateral filter kernel size
                       Two algorithms: SAO (default) and GTAO
  Evidence:            [SOURCE] PostProcessManager.cpp:823-943
                       [SOURCE] Options.h:441-534
                       [SOURCE] surface_ambient_occlusion.fs:1-232
```

### Pass: SSR (Screen-Space Reflections)

```
Pass: SSR
  Inputs:              Structure depth buffer, previous frame's color history (imported), scene geometry
  Outputs:             Reflections texture: RGBA16F (premultiplied alpha)
                       SSR mipchain: gaussian mipmap for roughness-based LOD
  Coordinate spaces:   View space (ray marching), screen space (UV), clip space (reprojection)
  Temporal deps:       YES — reads previous frame's color buffer as "SSR history"
                       Uses reprojection matrix: historyProjection * inverse(currentProjection)
  Resource formats:    RGBA16F for reflections, depth: DEPTH32F (transient)
                       SSR mipchain stored in 2D array texture layer 1
  Update frequency:    Per-frame, with one frame of latency (reads N-1, writes N)
  Later consumers:     Color Pass (sampled as sampler0_ssr in surface_light_indirect.fs)
                       SSR History Export pass (detaches for next frame)
  Cost driver:         Ray march steps (maxSteps = max(resX, resY)), number of reflection-enabled objects
                       Uses McGuire-Mara 2014 hierarchical ray marching
  Evidence:            [SOURCE] PostProcessManager.cpp:726-816
                       [SOURCE] surface_light_reflections.fs:1-265
                       [SOURCE] surface_light_indirect.fs:721-737
```

### Pass: Color Pass

```
Pass: Color Pass
  Inputs:              Shadow atlas (sampled), SSAO buffer (sampled), SSR mipchain (sampled),
                       Structure depth (for contact shadows + fog), scene geometry,
                       IBL cubemap + SH coefficients, DFG LUT, froxel buffers (UBO),
                       light data (UBO)
  Outputs:             HDR color buffer, depth buffer
                       Optional: tonemapped LDR buffer (when color-grading-as-subpass)
  Coordinate spaces:   World space (vertex), view space, clip space, screen space (fragment)
  Temporal deps:       TAA jitter applied to projection matrix
  Resource formats:    Color: R11F_G11F_B10F (medium quality) or RGB16F (high quality) or RGBA16F (translucent)
                       Depth: DEPTH32F (or DEPTH32F_STENCIL8 with stencil)
                       MSAA: 1x default, configurable up to hardware max
  Update frequency:    Per-frame
  Later consumers:     TAA, DoF, Bloom, Color Grading, SSR History Export, Final Blit
  Cost driver:         Scene triangle count * fragment shading cost (full PBR + all lights per froxel)
                       This is the most expensive pass by far
  Evidence:            [SOURCE] RendererUtils.cpp:57-200
                       [SOURCE] details/Renderer.cpp:1251-1311
```

### Pass: TAA

```
Pass: TAA
  Inputs:              HDR color buffer (current frame), depth buffer, TAA history (previous frame)
  Outputs:             Anti-aliased HDR buffer (same format as input, or upscaled dimensions)
                       Optional: tonemapped LDR buffer (when color-grading-as-subpass)
  Coordinate spaces:   Screen space (UV), clip space (reprojection)
  Temporal deps:       YES — reads previous frame's TAA output as history
                       Reprojection: historyProjection * inverse(currentProjection)
                       Jitter: Halton 2,3 sequence (default 16 samples), RGSS, or uniform helix
  Resource formats:    Same as color input (R11G11B10F or RGBA16F)
                       History: detached texture, persists across frames
  Update frequency:    Per-frame
  Later consumers:     DoF, Bloom, Color Grading
  Cost driver:         Full-screen pass with neighborhood clamping (AABB or variance), history sampling
                       Supports upscaling (taaOptions.upscaling > 1.0)
  Evidence:            [SOURCE] PostProcessManager.cpp:2999-3118
                       [SOURCE] Options.h:570-634
```

### Pass: Depth of Field

```
Pass: DoF
  Inputs:              HDR color buffer, depth buffer, camera info (focal distance, aperture)
  Outputs:             Color buffer with bokeh effect applied
  Coordinate spaces:   Screen space, view space (for CoC computation)
  Temporal deps:       None
  Resource formats:    Same as input HDR format
  Update frequency:    Per-frame (when enabled)
  Later consumers:     Bloom, Color Grading
  Cost driver:         Multiple passes: CoC computation, tile classification, gather, composite
                       Aspect ratio and bokeh scale configurable
  Evidence:            [SOURCE] PostProcessManager.cpp:1658
                       [SOURCE] Options.h:341-403
```

### Pass: Bloom

```
Pass: Bloom
  Inputs:              HDR color buffer (post-TAA, post-DoF)
  Outputs:             Bloom mipchain texture, optional flare texture
  Coordinate spaces:   Screen space (UV)
  Temporal deps:       None
  Resource formats:    R11F_G11F_B10F for bloom buffer
                       Resolution: configurable (bloomOptions.resolution), aspect-corrected
                       Levels: 3-12 (kMaxBloomLevels), clamped to texture size
  Update frequency:    Per-frame (when enabled)
  Later consumers:     Color Grading pass (bloom compositing)
  Cost driver:         Number of mip levels * 2 passes per level (downscale + blur)
                       Optional threshold pass, optional firefly reduction
                       Quality levels: LOW (9-sample filter), MEDIUM, HIGH/ULTRA (13-sample filter)
  Evidence:            [SOURCE] PostProcessManager.cpp:2240-2340
                       [SOURCE] Options.h:143-340
```

### Pass: Color Grading

```
Pass: Color Grading
  Inputs:              HDR color buffer, bloom texture, flare texture, dirt texture,
                       starburst texture, 3D color grading LUT
  Outputs:             LDR color buffer (RGBA8 or RGB8)
  Coordinate spaces:   Screen space (UV)
  Temporal deps:       None
  Resource formats:    Output: colorGradingConfig.ldrFormat (typically RGBA8)
                       3D LUT: 32x32x32 RGBA16F (generated by ColorGrading class)
  Update frequency:    Per-frame
  Later consumers:     FXAA, Upscale, Final Blit
  Cost driver:         Full-screen pass: LUT lookup + bloom composite + vignette + dithering
  Evidence:            [SOURCE] PostProcessManager.cpp:2688-2830
                       [SOURCE] ColorGrading.h
```

### Pass: FXAA

```
Pass: FXAA
  Inputs:              LDR color buffer (post color-grading or post-TAA if no grading)
  Outputs:             Anti-aliased LDR buffer
  Coordinate spaces:   Screen space
  Temporal deps:       None
  Resource formats:    RGBA8 (preserves alpha when needed for translucent or luminance channel)
  Update frequency:    Per-frame (when enabled)
  Later consumers:     Upscale, Final Blit
  Cost driver:         Full-screen pass, relatively cheap
  Evidence:            [SOURCE] PostProcessManager.cpp:2830
                       [SOURCE] Options.h:668-673
```

### Pass: Upscale

```
Pass: Upscale
  Inputs:              LDR color buffer at scaled resolution
  Outputs:             LDR color buffer at target resolution
  Coordinate spaces:   Screen space
  Temporal deps:       None
  Resource formats:    Output matches colorGradingConfig.ldrFormat
  Update frequency:    Per-frame (when dynamic resolution active and scale != 1.0)
  Later consumers:     Final Blit / Swapchain
  Cost driver:         Full-screen pass; cost depends on quality:
                       LOW = bilinear blit, MEDIUM = SGSR 1.0, HIGH = FSR1 mobile, ULTRA = FSR1 full
  Evidence:            [SOURCE] Options.h:81-109
                       [SOURCE] PostProcessManager.h:270+ (upscale method)
```

**Confidence:** high. **Verification:** verified-in-source.

---

## Section C: Resource Representations

### Framebuffer Layout (Forward Renderer)

Filament is a forward renderer with **no G-buffer**. The main color pass writes to:

- **Color attachment 0:** HDR color — `R11F_G11F_B10F` (medium quality, opaque), `RGB16F` (high quality, opaque), or `RGBA16F` (translucent). Selected in `FRenderer::getHdrFormat()`. [SOURCE: details/Renderer.cpp:207-221]
- **Color attachment 1 (optional):** LDR tonemapped output when color-grading-as-subpass is active — `colorGradingConfig.ldrFormat` (typically `RGBA8`). [SOURCE: RendererUtils.cpp:163-172]
- **Depth attachment:** `DEPTH32F` (FL1+) or `DEPTH24` (FL0/ES2). With stencil: `DEPTH32F_STENCIL8` or `DEPTH24_STENCIL8`. [SOURCE: RendererUtils.cpp:128-156]

### Depth Buffer

- **Format:** `DEPTH32F` on desktop (reversed-Z). `DEPTH24` on ES2.
- **Usage:** Written during color pass depth sub-pass. Read by: TAA (reprojection), DoF (CoC computation), depth resolve pass.
- **Structure pass** creates a separate depth texture at potentially reduced resolution (default 0.5x) for SSAO and contact shadows.

### Normal Encoding

Filament does **not** encode normals into a buffer. As a forward renderer, normals exist only as fragment shader interpolants (`shading_normal`). The SSAO bent normal output uses `RGB8` with the encoding `bn * 0.5 + 0.5` (standard [0,1] range mapping). [SOURCE: surface_ambient_occlusion.fs:137-139]

### Material Parameter Packing

Materials are compiled offline by `matc` into binary blobs. At runtime, parameters are set via `MaterialInstance::setParameter()` and packed into UBOs. The material system uses:

- **Per-Material UBO:** Material parameters (baseColor, roughness, metallic, etc.)
- **Per-View UBO:** Camera, lighting, time, SSAO/SSR config, fog params, shadow data
- **Per-Renderable UBO:** World transform, object flags, skinning/morphing data
- **Descriptor sets:** Organized by binding point (PER_VIEW, PER_RENDERABLE, PER_MATERIAL)

[SOURCE: docs_src/src_markdeep/Materials.md.html, ds/ directory]

### Lighting Caches / Probe Structures

- **Froxel buffer:** UBO-based. `froxelsUniforms.records[]` stores packed froxel data (record offset + light count per froxel as uint32). `froxelRecordUniforms.records[]` stores light indices packed 4 per uint32 (8 bits each). `lightsUniforms.lights[]` stores light data as `mat4` per light. Maximum 256 lights. [SOURCE: Froxelizer.h:62-83, surface_light_punctual.fs:69-91]
- **IBL:** Pre-filtered cubemap for specular + spherical harmonics (up to 3 bands / 9 coefficients) for diffuse irradiance. Stored as `frameUniforms.iblSH[0..8]`. [SOURCE: surface_light_indirect.fs:43-68]
- **DFG LUT:** 128x128 RGB16F lookup table, pre-computed and compressed with Zstd. Stores split-sum approximation terms. [SOURCE: DFG.cpp:41-80]

### Quality-Affecting Format Choices

- `R11F_G11F_B10F` for opaque HDR: no alpha channel, limited dynamic range, but saves bandwidth — a deliberate mobile-first choice. Falls back to `RGB8` if unsupported. [SOURCE: details/Renderer.cpp:99-170]
- Shadow maps use `DEPTH32F` for PCF, `RG16F` for VSM (or `RGBA32F` with `highPrecision`).
- SSAO uses `RGB8` (not `R11G11B10F`) to pack AO + depth for bilateral filtering.

**Confidence:** high. **Verification:** verified-in-source.

---

## Section D: Material / Shader System

### BRDF

Filament implements a Cook-Torrance microfacet BRDF:

**f = f_d + f_r** where f_d is diffuse and f_r is specular.

**Specular:**
- **Distribution (D):** GGX / Trowbridge-Reitz. `D_GGX()` uses the Walter et al. 2007 formulation with Lagrange's identity optimization on mobile. [SOURCE: surface_brdf.fs:54-79]
- **Geometry/Visibility (V):**
  - **High quality (desktop):** `V_SmithGGXCorrelated()` — Heitz 2014 height-correlated Smith. [SOURCE: surface_brdf.fs:102-113]
  - **Low/medium quality:** `V_SmithGGXCorrelated_Fast()` — Hammon 2017 approximation. [SOURCE: surface_brdf.fs:115-120]
- **Fresnel (F):** Schlick approximation. `f90` computed as `saturate(dot(f0, vec3(50.0 * 0.33)))` on medium+ quality. Simple `f90=1.0` on low quality. [SOURCE: surface_brdf.fs:145-192]
- **Multiscatter/Energy Compensation:** `pixel.energyCompensation` term applied to specular: `Fr * pixel.energyCompensation`. This is the Kulla-Conty multiscatter energy compensation, pre-computed via the DFG LUT's third channel. [SOURCE: surface_shading_model_standard.fs:122]

**Diffuse:**
- Default: **Lambertian** (`Fd_Lambert() = 1/PI`). Burley (Disney) diffuse is implemented but not the default (`BRDF_DIFFUSE = DIFFUSE_LAMBERT`). [SOURCE: surface_brdf.fs:29, 237-264]

**Additional lobes:**
- **Clear coat:** Separate GGX specular lobe with fixed IOR 1.5 (4% reflectance), Kelemen visibility, attenuation of base layer. [SOURCE: surface_shading_model_standard.fs:10-28]
- **Anisotropy:** Anisotropic GGX with Kulla 2017 roughness remapping, anisotropic Smith visibility. [SOURCE: surface_shading_model_standard.fs:30-58]
- **Sheen:** Charlie distribution (Estevez-Kulla 2017) + Neubelt visibility. Applied as a layer on top with energy-conserving scaling. [SOURCE: surface_shading_model_standard.fs:1-8]
- **Cloth:** Dedicated shading model with Charlie D + Neubelt V, optional subsurface color with wrap diffuse. [SOURCE: surface_shading_model_cloth.fs (referenced but separate file)]
- **Subsurface:** Wrap diffuse + view-dependent subsurface scattering via IBL sampling at modified roughness. [SOURCE: surface_light_indirect.fs:431-441]
- **Refraction:** Solid sphere and thin sphere models with absorption, spectral dispersion (4-wavelength). [SOURCE: surface_light_indirect.fs:443-708]

### Material Model Parameters

Standard lit material parameters:
- `baseColor` (linear RGB + alpha)
- `metallic` [0,1]
- `roughness` (perceptual roughness [0,1], squared for actual roughness)
- `reflectance` [0,1] (maps to f0 for dielectrics, default 0.5 = 4% reflectance)
- `clearCoat` [0,1], `clearCoatRoughness` [0,1]
- `anisotropy` [-1,1], `anisotropyDirection`
- `sheenColor`, `sheenRoughness`
- `ambientOcclusion` [0,1] (material-authored AO)
- `normal`, `clearCoatNormal`, `bentNormal`
- `emissive` (HDR)
- `transmission`, `absorption`, `thickness`, `ior`, `dispersion`

[SOURCE: surface_lighting.fs:16-74, docs_src/src_markdeep/Materials.md.html]

### Shader Organization

Filament uses a **variant/permutation** system, not an uber-shader and not a node graph:

- **Variant bits** (`Variant` class in `libs/filabridge/include/private/filament/Variant.h`): directional lighting, dynamic lighting, fog, shadow sampler type (2D vs comparison), stereo, depth variant, SSR variant. Each combination produces a distinct shader binary.
- **Material-level defines:** `MATERIAL_HAS_CLEAR_COAT`, `MATERIAL_HAS_ANISOTROPY`, `MATERIAL_HAS_SHEEN_COLOR`, `MATERIAL_HAS_REFRACTION`, `SHADING_MODEL_CLOTH`, `SHADING_MODEL_SUBSURFACE`, etc. These are set by the material compiler (`matc`).
- **Quality defines:** `FILAMENT_QUALITY_LOW`, `FILAMENT_QUALITY_HIGH`, `TARGET_MOBILE`. Set at engine build time.

### Shader Language and Compilation

- **Source language:** GLSL (used directly for OpenGL ES and Vulkan via SPIRV-Cross, and for Metal via SPIRV-Cross transpilation).
- **Compilation pipeline:** `matc` (material compiler) takes `.mat` files -> generates GLSL with defines -> compiles to SPIR-V (via glslang) -> cross-compiles to target backend (GLSL ES, GLSL Desktop, MSL, SPIR-V).
- **Specialization constants:** `ProgramSpecialization` class enables runtime variant selection without full recompilation. [SOURCE: ProgramSpecialization.cpp]

**Confidence:** high. **Verification:** verified-in-source.

---

## Section E: Lighting

### Direct Light Evaluation

- **Directional light ("sun"):** Single directional light evaluated per-fragment. On high quality, the sun is treated as a disc area light (`SUN_AS_AREA_LIGHT`), modifying the specular reflection vector based on the sun's angular radius. [SOURCE: surface_light_directional.fs:1-33]
- **Punctual lights (point + spot):** Evaluated per-fragment from froxel data. Each light stored as a `mat4` in `lightsUniforms.lights[]`. Intensity is pre-exposed. [SOURCE: surface_light_punctual.fs:126-171]

### Light Culling

**Froxel-based clustered forward shading:**

The view frustum is subdivided into a 3D grid of froxels (frustum voxels). Each froxel stores an offset into a record buffer and a light count.

- **X/Y division:** `frameUniforms.froxelCountXY` (screenspace subdivision)
- **Z division:** Logarithmic slicing: `sliceZ = log2(viewSpaceNormalizedZ) * zParams.z + zSliceCount`
- **CPU-side assignment:** `Froxelizer` class bins lights into froxels on CPU using the job system (parallelized). Results uploaded as UBOs.
- **Max 256 lights** (8-bit indices per record entry, 4 packed per uint32). [SOURCE: Froxelizer.h:82, surface_light_punctual.fs:6-91]
- **Attenuation:** Inverse-square with smooth falloff: `smoothFactor = saturate(1 - (d^2 * falloff)^2)^2`. Spot lights add angular attenuation. Far-plane attenuation prevents popping. [SOURCE: surface_light_punctual.fs:93-115]

### Punctual vs Area Light Support

- **Punctual lights:** Fully supported (point + spot).
- **Area lights:** The directional light can be treated as a disc area light (`SUN_AS_AREA_LIGHT`). No general rectangle/sphere/tube area light support was found in the examined sources.

**Assumption:** True area light support beyond the sun disc was not found in the examined source files. This may exist in newer versions or experimental branches, but is not present in the default path at v1.70.2.

### Light Count Scalability

- Hard limit: 256 punctual lights (limited by 8-bit light index encoding in froxel records).
- Practical limit is lower due to per-froxel overhead. Each froxel stores a count (lower 8 bits of packed uint32) so max 255 lights per froxel.
- Froxelization is CPU-bound; adding more lights linearly increases CPU cost.

**Confidence:** high. **Verification:** verified-in-source.

---

## Section F: Shadows

### Techniques

Filament supports four shadow types, selectable per-view:

1. **PCF** (default): Hardware-assisted percentage-closer filtering. Two quality modes:
   - `SHADOW_SAMPLING_PCF_HARD`: Single hardware comparison sample. [SOURCE: surface_shadowing.fs:19-27]
   - `SHADOW_SAMPLING_PCF_LOW`: 4-tap optimized 3x3 Gaussian PCF (Castano 2013). [SOURCE: surface_shadowing.fs:30-81]

2. **VSM** (Variance Shadow Maps): EVSM with optional ELVSM (4-component). Chebyshev upper bound with light bleed reduction. Dynamic variance from depth derivatives. [SOURCE: surface_shadowing.fs:350-430]

3. **DPCF** (PCF with contact hardening): Based on "Shadow of Cold War" (Kevin Myers). 12-tap Poisson disk blocker search, then interpolates between hardened and soft PCF kernels based on penumbra ratio. [SOURCE: surface_shadowing.fs:256-305]

4. **PCSS** (Percentage-Closer Soft Shadows): 16-tap blocker search + 16-tap filtered PCF with variable filter radius based on penumbra ratio. Uses 2x2 hardware PCF within each tap. [SOURCE: surface_shadowing.fs:307-345]

### Resolution and Atlas Management

- Shadow maps are stored in a **2D array texture** (atlas-style with layers).
- `CONFIG_MAX_SHADOW_LAYERS = 64` layers maximum. `CONFIG_MAX_SHADOWMAPS = 128` with shadow allocator feature.
- `ShadowMapInfo` tracks: `atlasDimension`, `textureDimension`, `shadowDimension` (minus 1-texel border).
- Each shadow map gets a scissor rect within its layer (`scissorNormalized`).
- Directional light: up to `CONFIG_MAX_SHADOW_CASCADES = 4` cascades (CSM).

[SOURCE: ShadowMap.h:87-104, ShadowMapManager.h, EngineEnums.h:116-128]

### Filtering

- **PCF:** Hardware 2x2 bilinear comparison (hard) or optimized 3x3 Gaussian (low).
- **DPCF:** Poisson disk with random rotation via interleaved gradient noise + TAA temporal noise offset.
- **PCSS:** Poisson disk blocker search + variable-radius PCF with 2x2 gather-based filtering.
- **VSM:** Hardware bilinear + optional anisotropic filtering + optional mipmapping.

### Bias Strategy

- **Normal bias:** Applied during shadow map rendering (separate for PCF and VSM variants).
- **Receiver plane depth bias:** `computeReceiverPlaneDepthBias()` uses screen-space derivatives (`dFdx`, `dFdy`) of the shadow-space position to compute a per-sample bias. Used by DPCF and PCSS. [SOURCE: surface_shadowing.fs:137-146]
- **Shadow far attenuation:** Shadows fade out at distance via `shadowFarAttenuationParams`. [SOURCE: surface_light_directional.fs:64-71]
- **VSM minimum variance:** Dynamic variance floor computed from depth derivative and exponential warp. [SOURCE: surface_shadowing.fs:371-403]

### Temporal Shadow Stability

- DPCF/PCSS use `frameUniforms.temporalNoise` to offset the interleaved gradient noise jitter when TAA is active. This effectively distributes shadow noise across frames for temporal accumulation. [SOURCE: surface_shadowing.fs:150-151]
- CSM cascade splits use stable computation (LiSPSM).

### Cost Model

- PCF: Very cheap (1 or 4 texture samples per shadow-receiving fragment).
- DPCF: Moderate (12 samples blocker search, reused for filtering).
- PCSS: Expensive (16 blocker search + 16 filter = 32 samples, each with 2x2 gather = effectively 128 depth comparisons).
- VSM: Cheap at runtime (single texture fetch with filtering) but expensive setup (requires rendering depth moments, optional MSAA, optional mipmap generation).

### Fallback Ladder

PCF (cheapest) -> DPCF (moderate) -> PCSS (expensive) -> VSM (different tradeoff: cheap lookup but extra shadow pass cost + memory). No automatic fallback; selected by API.

**Confidence:** high. **Verification:** verified-in-source.

---

## Section G: Diffuse Global Illumination

### Technique

Filament uses **Image-Based Lighting (IBL)** as its sole global illumination solution. There is no probe-based GI, no light propagation volumes, no voxel cone tracing, no screen-space GI (SSGI), and no real-time radiosity.

**Diffuse irradiance** is provided by:
1. **Spherical Harmonics (SH):** Up to 3 bands (9 coefficients), stored in `frameUniforms.iblSH[0..8]`. This is the default path when SH data is available. [SOURCE: surface_light_indirect.fs:43-63]
2. **Roughness-one cubemap fallback:** When SH data is not available (sentinel value `iblSH[0].x == 65504.0`), diffuse irradiance is sampled from the highest mip level of the specular cubemap. On high quality, a 4-tap cross filter is applied. [SOURCE: surface_light_indirect.fs:64-109]

### Scene Constraints

- Requires a pre-computed IBL (cubemap + SH). Without it, there is no ambient/indirect lighting at all.
- The IBL represents a single environment. Multiple environments are not blended (no reflection probe system with spatial blending).
- `IndirectLight` object must be set on the `Scene`.

### Integration Point

IBL evaluation happens in the color pass fragment shader, in `evaluateIBL()` (surface_light_indirect.fs:711). Diffuse and specular IBL are computed, multiplied by AO, and added to the direct lighting result.

### Fallback Ladder

SH irradiance -> roughness-one cubemap (4-tap on HIGH quality, single tap otherwise) -> no fallback (scene is dark without IBL).

### Quality vs Cost at Scale

IBL is **constant cost** regardless of scene complexity — it is a per-fragment operation reading from a cubemap/SH, not dependent on scene size. The main quality limitation is that a single IBL cannot represent spatially varying indirect lighting. Scenes with diverse lighting environments (indoor/outdoor transitions, multiple rooms) will have incorrect ambient lighting in many areas.

**Confidence:** high. **Verification:** verified-in-source.

---

## Section G.5: Specular Reflections

### SSR Method

Screen-space reflections use the **McGuire-Mara 2014** hierarchical ray marching algorithm ("Efficient GPU Screen-Space Ray Tracing"). [SOURCE: surface_light_reflections.fs:19-25]

- Ray marching is performed in screen-space UV coordinates with perspective-correct interpolation.
- Stride is configurable (`ssrOptions.stride`, default 2 texels).
- Jitter: interleaved gradient noise + TAA temporal noise offset.
- Maximum steps: `max(resX, resY)`.
- Hit is validated by depth comparison with configurable thickness.

**Quality:**
- Reflections fade at screen edges (12x edge factor).
- Reflections fade at maximum ray distance.
- Reflections fade when ray points toward camera (backface avoidance: `1 - max(0, vsDirection.z)`).
- Roughness-based LOD: SSR output is mipmapped with gaussian blur, sampled at roughness-dependent LOD in the color pass.
- Limited to `perceptualRoughness < sqrt(0.5)` (~0.707) — very rough surfaces skip SSR entirely.

**Failure cases:**
- Anything behind the camera or off-screen: no data.
- Backface geometry: fade by view direction z-component.
- Thin objects: thickness parameter controls miss tolerance.

### Reflection Probes

Not found in examined sources. Filament does not appear to have a built-in reflection probe system with spatial blending and parallax correction at v1.70.2. IBL cubemap is the sole probe-like system and it is a single global environment.

**Assumption:** No reflection probe placement/blending system was found. This is stated with medium confidence as it may exist in a separate module not examined, but no references to "reflection probe" or "probe blending" were found in the core rendering paths.

### Reprojection / Temporal Denoising

SSR uses **temporal reprojection** by reading the previous frame's color buffer. The hit point is reprojected using `frameUniforms.ssrReprojection` matrix. The color pass samples the SSR mipchain (with gaussian blur) at runtime. No dedicated temporal denoising filter was found for SSR specifically; TAA applied later may help denoise the SSR contribution.

### Fallback Ladder

SSR (screen-space) -> IBL cubemap (always active as fallback). The `ssrFr.a` value (SSR opacity) is used to blend: when SSR has full contribution (`alpha == 1.0`), IBL specular sampling is skipped. When SSR has partial or no contribution, IBL fills in. [SOURCE: surface_light_indirect.fs:748-753]

**Confidence:** high (SSR), medium (reflection probes absence). **Verification:** verified-in-source.

---

## Section H: Ambient Occlusion

### Technique

Two algorithms are supported:

1. **SAO** (Scalable Ambient Obscurance) — default. Spiral-pattern sampling in screen space.
2. **GTAO** (Ground Truth-Based Ambient Occlusion) — optional. With configurable slice count, steps per slice, thickness heuristic, and optional visibility bitmasks mode.

Quality levels control sample count: LOW=7, MEDIUM=11, HIGH=16, ULTRA=32 samples.
[SOURCE: PostProcessManager.cpp:823-865, Options.h:441-534]

Optional **SSCT** (Screen-Space Cone Tracing) for dominant-light ambient shadows. [SOURCE: Options.h:484-506]

### Integration Point

SSAO modifies **both diffuse and specular** indirect lighting:

- **Diffuse AO:** `diffuseAO = min(material.ambientOcclusion, ssao)`. Applied as a multiplier on diffuse IBL. [SOURCE: surface_light_indirect.fs:762-763]
- **Specular AO:** Three modes:
  - `SPECULAR_AO_OFF`: No specular AO.
  - `SPECULAR_AO_SIMPLE`: Lagarde 2014 approximation (`SpecularAO_Lagarde`). [SOURCE: surface_ambient_occlusion.fs:85-88]
  - `SPECULAR_AO_BENT_NORMALS`: Jimenez 2016 cone-based specular AO (`SpecularAO_Cones`). Uses bent normal (material-authored or SSAO-computed). [SOURCE: surface_ambient_occlusion.fs:116-132]
- **Multi-bounce AO:** Optional Jimenez 2016 multi-bounce approximation using albedo. [SOURCE: surface_ambient_occlusion.fs:197-231]
- **Micro-shadowing:** Chan 2018 technique applied to directional light visibility. [SOURCE: surface_lighting.fs:76-81]

### Temporal Filtering

SSAO itself has **no temporal filtering**. It uses spatial bilateral filtering (separable gaussian with depth-aware weights). The blur kernel size depends on `lowPassFilter` quality: MEDIUM=11, HIGH/ULTRA=23. [SOURCE: PostProcessManager.cpp:867-886]

When TAA is enabled, the temporal accumulation naturally smooths SSAO noise to some degree.

### Fallback Ladder

SSAO (SAO or GTAO) -> material-authored AO only -> no AO. SSAO is disabled by default (`enabled = false`).

**Confidence:** high. **Verification:** verified-in-source.

---

## Section I: IBL / Environment Lighting

### Pre-filtered Environment Maps

- **Generation:** Pre-filtered at asset time using `cmgen` tool (Filament's cubemap generator). The cubemap is stored with multiple mip levels, each filtered for increasing roughness.
- **LOD mapping:** `perceptualRoughnessToLod()` uses a quadratic fit: `lod = iblRoughnessOneLevel * perceptualRoughness * (2.0 - perceptualRoughness)`. This was empirically tuned for a 256px cubemap with 5 levels. [SOURCE: surface_light_indirect.fs:115-119]
- **Dominant direction:** Specular reflection vector is adjusted toward the normal based on roughness via `getSpecularDominantDirection()`: `mix(r, n, roughness * roughness)`. [SOURCE: surface_light_indirect.fs:131-133]

### Split-Sum Approximation

Filament uses the **Epic/Karis split-sum approximation**:

1. **Pre-filtered radiance:** Cubemap LOD based on roughness.
2. **DFG LUT:** Pre-computed 128x128 RGB16F texture. `x = NoV`, `y = perceptualRoughness`.
   - `.r` = scale factor for f0
   - `.g` = bias factor for f0
   - `.b` = cloth DFG / energy compensation term
   The LUT is compressed with Zstd in the binary and decompressed at engine init. [SOURCE: DFG.cpp:41-80]

Specular DFG application:
```glsl
vec3 E = specularDFG(pixel); // mix(dfg.xxx, dfg.yyy, f0)
Fr = E * prefilteredRadiance(r, lod);
```
[SOURCE: surface_light_indirect.fs:135-145, 748-753]

### Diffuse Irradiance Method

- **Primary:** 3-band spherical harmonics (9 coefficients in `frameUniforms.iblSH[0..8]`). [SOURCE: surface_light_indirect.fs:43-63]
- **Fallback:** Roughness-one cubemap level. On HIGH quality, 4-tap cross filter for smoother diffuse. [SOURCE: surface_light_indirect.fs:64-109]

### IBL Blends with Dynamic GI

There is no dynamic GI system. IBL is the only indirect lighting. The `iblLuminance` uniform scales the IBL contribution. SSAO modulates the IBL diffuse and specular contributions as described in Section H. SSR blends with IBL specular via the SSR alpha channel.

### Relationship to Specular Reflection Fallback Chain

The chain is: **SSR (screen-space, optional) -> IBL cubemap (always)**. When SSR is active and has a hit, `ssrFr.a` represents the SSR contribution weight. The IBL specular fetch is skipped entirely when `ssrFr.a >= 1.0`. Otherwise, both are blended. [SOURCE: surface_light_indirect.fs:748-758]

**Confidence:** high. **Verification:** verified-in-source.

---

## Section J: Temporal Infrastructure

### AA Method

**TAA (Temporal Anti-Aliasing):** Optional, disabled by default. When enabled, provides sub-pixel jitter-based anti-aliasing with history accumulation. Also supports temporal upscaling.

**FXAA:** Optional, post-TAA. Applied to LDR output.

**MSAA:** Optional hardware MSAA with configurable sample count. Custom resolve path available for color-grading-during-MSAA-resolve.

### Jitter Pattern

Configurable via `TemporalAntiAliasingOptions::JitterPattern`:
- `RGSS_X4`: 4-sample rotated grid
- `UNIFORM_HELIX_X4`: 4-sample uniform grid helix
- `HALTON_23_X8`: 8-sample Halton(2,3)
- **`HALTON_23_X16`** (default): 16-sample Halton(2,3)
- `HALTON_23_X32`: 32-sample Halton(2,3)

Jitter is applied to the projection matrix via `ppm.TaaJitterCamera()` for the color pass. The structure pass uses the non-jittered camera. [SOURCE: details/Renderer.cpp:876-879, Options.h:600-611]

### Motion Vector Generation

Filament does **not** generate per-pixel motion vectors. TAA reprojection uses a **camera-only reprojection matrix**: `historyProjection * inverse(currentProjection)`. This means static geometry is correctly reprojected, but **dynamic objects produce ghosting** since their motion is not tracked.

[SOURCE: PostProcessManager.cpp:3060-3065, 3097-3099]

### History Buffer Management

- TAA history is stored in a `FrameHistoryEntry::TemporalAA` structure containing: texture handle, descriptor, projection matrix, jitter offset.
- History is **detached** from the frame graph at the end of each frame via `resources.detach()` and persisted in `FrameHistory`.
- On the first frame (no history), the current color buffer is used as history. [SOURCE: PostProcessManager.cpp:3010-3018]
- Frame history has a current + previous entry, rotated each frame via `view.commitFrameHistory()`. [SOURCE: details/Renderer.cpp:1572]

### Reprojection Method

**View-projection reprojection only.** The TAA material computes:
```
reprojection = historyProjection * inverse(currentProjection) * normalizedToClip
```
This is a 4x4 matrix that maps current screen-space coordinates to previous screen-space coordinates, assuming the geometry is static. [SOURCE: PostProcessManager.cpp:3060-3099]

### Temporal Denoising

- **TAA** denoises the color buffer with configurable neighborhood clamping:
  - `boxType`: AABB or AABB_VARIANCE
  - `boxClipping`: ACCURATE (clip to box), CLAMP, or NONE
  - `useYCoCg`: Optional YCoCg color space for rejection
  - `feedback`: History weight (default 0.12 = 88% history retention)
  - `varianceGamma`: Controls variance clamping aggressiveness
  - `preventFlickering`: Adaptive feedback to reduce flicker
  - `filterHistory`: Optional history buffer filtering
  - `filterInput`: Optional input reconstruction filter
  - `hdr`: HDR-aware processing (default true)

- **DPCF/PCSS shadows** use temporal noise offset for per-frame jitter, relying on TAA for accumulation.
- **SSR** uses temporal reprojection of the previous frame's color.
- **SSAO** has no dedicated temporal filtering.

### Ghosting Mitigation

- Neighborhood clamping/clipping is the primary ghosting mitigation.
- `BoxClipping::ACCURATE` clips the history sample to the current frame's AABB.
- `varianceGamma` (default 1.0, range [0.75, 1.25]) controls how aggressive the clamping is.
- No per-pixel motion vectors means dynamic objects will ghost. This is the primary weakness.

### Known Temporal Instability

- **Dynamic objects:** No motion vectors = guaranteed ghosting on moving geometry.
- **Disocclusion:** Newly revealed areas have no valid history, causing brief instability.
- **Specular highlights:** Can cause firefly artifacts; `preventFlickering` option helps.
- **Camera cuts:** History is invalid; engine handles this by falling back to current frame as history when `previous.color.handle` is null, but detection of camera cuts is left to the application.

### Systems Depending on Temporal Accumulation

- **TAA** itself (obviously)
- **DPCF/PCSS shadow noise:** Tolerable only with TAA temporal accumulation
- **SSR noise:** Per-pixel jitter noise relies on TAA for convergence
- **Temporal dithering** in color grading

[SOURCE: Options.h:570-634, PostProcessManager.cpp:2999-3118]

**Confidence:** high. **Verification:** verified-in-source.

---

## Section K: Tonemapping and Post-Process

### Tonemapping Operator

Filament offers multiple tone mappers, selectable at runtime:

- **ACESLegacyToneMapper** (default): ACES with brightness modifier to match Filament's legacy look
- **ACESToneMapper**: Standard ACES (RRT + ODT)
- **FilmicToneMapper**: ACES-like curve applied in sRGB space
- **PBRNeutralToneMapper**: Khronos PBR Neutral tone mapper
- **AgxToneMapper**: AgX with configurable look (NONE, GOLDEN, PUNCHY)
- **GT7ToneMapper**: Gran Turismo 7 tone mapper (Hajime Uchimura)
- **GenericToneMapper**: User-configurable curve (contrast, midGrey, hdrMax, shadows, highlights)
- **LinearToneMapper**: No tonemapping (passthrough)
- **DisplayRangeToneMapper**: Clamps to display range

The default tone mapper (ACESLegacy) is used when no explicit `ColorGrading` is configured. Tonemapping is applied via a **3D LUT** (32x32x32 RGBA16F) that bakes the entire color grading pipeline. [SOURCE: ToneMapper.h, ToneMapper.cpp, ColorGrading.h:130-135]

### Bloom Method

Multi-level progressive downscale + gaussian blur:

1. **Downscale chain:** Input is downscaled to bloom resolution (configurable, default 384 height). Optional threshold at 1.0 for artistic bloom. Optional firefly reduction (skipped when TAA is active).
2. **Quality levels:**
   - LOW/MEDIUM: 9-sample filter, dimensions rounded to power-of-2-friendly sizes
   - HIGH/ULTRA: 13-sample filter, bloom buffer upsized for quality
3. **Gaussian blur:** Separable gaussian on each mip level.
4. **Upsample:** Progressive upsampling with additive or interpolation blending.
5. **Lens flare:** Optional post-bloom flare pass with starburst texture. [SOURCE: PostProcessManager.cpp:2240-2340]
6. **Compositing:** Bloom is composited during the color grading pass (not a separate blit). Supports bloom dirt texture overlay. Strength per level = `bloomStrength / levels`. [SOURCE: PostProcessManager.cpp:2800-2810]

Bloom resolution is fixed to prevent strength variation with dynamic resolution.

### Auto-Exposure / Adaptation

Filament's exposure model is **physically based** using camera parameters:

- `EV100 = log2(N^2 / t * 100 / S)` where N=aperture, t=shutter speed, S=sensitivity
- `exposure = 1 / (1.2 * 2^EV100)`
- All light intensities are **pre-exposed** in the shader: `light.colorIntensity.w = computePreExposedIntensity(intensity, exposure)`.

[SOURCE: Exposure.cpp:26-136]

Auto-exposure is **not built into the engine**. The application must set camera parameters (aperture, shutter speed, sensitivity) each frame. The `Exposure` utility class provides conversion functions between EV100, luminance, and illuminance.

**Assumption:** No automatic histogram-based or average-luminance-based auto-exposure was found in the examined rendering code. The engine provides the math but expects the application to drive exposure values.

### Color Grading Pipeline

The `ColorGrading` object bakes the entire grading pipeline into a 3D LUT:

1. **White balance** (temperature + tint)
2. **Channel mixer** (3x3 matrix)
3. **Shadows/Midtones/Highlights** (color adjustments per range)
4. **Slope/Offset/Power** (ASC CDL)
5. **Contrast**
6. **Vibrance + Saturation**
7. **Curves** (per-channel gamma, midpoint, scale)
8. **Tone mapping** (selected operator)
9. **Luminance scaling + gamut mapping**
10. **Night adaptation** (scotopic vision simulation)
11. **Output color space** (sRGB, Display P3, etc.)

All baked into a 32^3 RGBA16F LUT at creation time (not per-frame). [SOURCE: ColorGrading.h]

### DOF and Motion Blur

**Depth of Field:**
- Multi-pass physically-based DOF with configurable focal distance, aperture, CoC calculation.
- Supports near and far DOF with tile-based classification.
- `cocAspectRatio` for anamorphic bokeh.
- Options: `focusDistance`, `blurScale`, `maxApertureDiameter`, `enabled`, `filter`, `nativeResolution`, `foregroundRingCount`, `backgroundRingCount`, `fastGatherRingCount`, `maxForegroundCOC`, `maxBackgroundCOC`.
[SOURCE: Options.h:341-403, PostProcessManager.cpp:1658]

**Motion Blur:** Not found in examined sources. No motion blur pass or motion vector generation was identified.

**Assumption:** Motion blur does not appear to be implemented at v1.70.2. No motion vector generation system was found, which is consistent with the absence of motion blur.

### Post-Process Ordering

Complete order (from `renderJob()` in details/Renderer.cpp):
1. Depth resolve (MSAA -> single sample)
2. Debug shadow cascade visualization (debug only)
3. TAA
4. DOF
5. Bloom (downscale + blur + upsample)
6. Color Grading (includes bloom composite, vignette, dithering)
7. FXAA
8. Upscale (dynamic resolution)
9. Final blit (if needed for padding/blending)

[SOURCE: details/Renderer.cpp:1360-1537]

**Confidence:** high. **Verification:** verified-in-source.

---

## Section L: Geometry Pipeline and Visibility

### Mesh Representation and Submission

- **Vertex buffers:** `VertexBuffer` objects with configurable attributes (position, normal, tangent, UV, color, bone indices/weights, custom).
- **Index buffers:** `IndexBuffer` objects (16-bit or 32-bit indices).
- **Render primitives:** `RenderPrimitive` links a vertex buffer, index buffer, material, and draw range.
- **Renderables:** `RenderableManager` component system. Each renderable entity can have multiple primitives (sub-meshes), each with its own material instance.

### Instancing Strategy

- **Hardware instancing:** Supported. `RenderableManager::Builder::instances(count)` enables instancing. Instance transforms provided via `InstanceBuffer`. [SOURCE: filament/include/filament/RenderableManager.h]
- **Auto-instancing:** The command sort key includes `material-id` which naturally groups identical materials for state change minimization. The `RenderPass` comment mentions: "TODO: we need to add a 'primitive id' in the low-bits of material-id, so that auto-instancing can work better". [SOURCE: RenderPass.h:80-81]
- **Stereoscopic instancing:** `IS_INSTANCED_STEREOSCOPIC` flag for VR/AR multiview rendering. [SOURCE: details/Renderer.cpp:1255-1259]

### LOD System

- `FView::updatePrimitivesLod()` selects LOD levels based on camera distance. Called before command generation. [SOURCE: details/Renderer.cpp:1059-1061]
- LOD bias is adjustable: `view.prepareLodBias(bias, derivativeScale)`. TAA upscaling and dynamic resolution both apply negative LOD bias to maintain texture quality. [SOURCE: details/Renderer.cpp:265-282, 899-901]

### Culling

- **Frustum culling:** CPU-side AABB-vs-frustum test using SIMD-friendly batch processing. `Culler::intersects()` processes 8 AABBs at a time (`MODULO = 8`). Separate visibility bits for camera frustum, directional shadow frustum, and dynamic shadow frustum. [SOURCE: Culler.h:37-92, ShadowMap.h:50-66]
- **Froxel culling:** Lights are culled against froxels on CPU. Per-fragment, the froxel index determines which lights affect the fragment.
- **No GPU-driven culling:** No compute-shader-based occlusion culling, no HiZ culling.

### Scene Representation / Acceleration Structures

- **Entity-Component System (ECS):** Scene contains entities with `RenderableManager`, `TransformManager`, `LightManager` components.
- **SoA (Structure of Arrays):** Renderable data stored as parallel arrays for cache-friendly traversal (world-space AABB centers + extents, transforms, visibility flags).
- **No spatial hierarchy for rendering:** Frustum culling is brute-force over all renderables. No octree, BVH, or spatial hash for renderable lookup.

**Assumption:** No spatial acceleration structure for renderables was found. The Culler processes all renderables linearly. This is stated with high confidence based on examining Culler.h, Scene.h, and the rendering paths.

**Confidence:** high. **Verification:** verified-in-source.

---

## Section M: Stressed Scene Categories

### Foliage
- **Handling:** Standard alpha-masked materials. Alpha masking uses the `a` bit in the sort key for correct ordering within the opaque pass. No specialized foliage shading (e.g., subsurface transmission through leaves) in the standard model, though the cloth/subsurface models could be adapted.
- **Artifacts:** Alpha-to-coverage requires MSAA. Without MSAA, alpha-masked foliage suffers from aliasing. TAA helps but causes ghosting on wind-animated foliage due to missing motion vectors.
- **Fallback:** FXAA + temporal dithering for the no-MSAA, no-TAA path.

### Translucency / Transparency
- **Handling:** Blended objects are sorted back-to-front by distance (`BLENDED` pass sub-key uses `~distanceBits`). Sorted per-object, not per-triangle. `blendOrder` (15-bit) and `t` (1-bit two-pass flag) provide additional ordering control. [SOURCE: RenderPass.h:100-105]
- **Artifacts:** Classic painter's algorithm artifacts for intersecting transparent objects. No OIT (Order-Independent Transparency).
- **Screen-space refraction:** Supported via a separate refraction pass that captures the opaque scene and generates mipmaps for roughness-based refraction lookup.

### Particles / Volumetrics
- **Handling:** Particles rendered as blended geometry in the standard pipeline. No dedicated particle system in the engine — expected to be handled by the application.
- **Volumetrics:** Fog system provides distance-based, height-based, and sun-inscattering volumetric fog. No volumetric lighting (no ray-marched light shafts). [SOURCE: surface_fog.fs:1-130]

### Decals
- Not found in examined sources. No dedicated decal projection or deferred decal system was identified.

**Assumption:** Decal support was not found. Medium confidence — it may exist in an extension or application-level feature not examined.

### Emissives
- **Handling:** Materials can output `emissive` (vec4, HDR). Emissive values contribute to bloom when above threshold. No emissive light bouncing or screen-space emissive GI.
- **Artifacts:** Very bright emissives can cause bloom artifacts and TAA instability (fireflies). Bloom threshold and TAA firefly reduction mitigate this.

### Skinned Meshes
- **Handling:** Hardware skinning via `SkinningBuffer` (bone matrices) and `MorphTargetBuffer`. Supported in all pass variants.
- **Artifacts:** No special LOD or culling consideration. Performance scales with bone count * vertex count.

### Terrain / Large Scenes
- **Handling:** No built-in terrain system. Large scenes use standard renderable submission. No clipmap, no virtual texturing, no streaming mesh LOD, no impostor system.
- **Artifacts:** Brute-force frustum culling may become CPU-bound with very large renderable counts. Shadow cascade split positions may need tuning for large outdoor scenes.

### Nighttime / High-Contrast
- **Handling:** Physical camera exposure model handles wide luminance range well. IBL + SH can represent low-light environments. Night adaptation available in color grading. DPCF/PCSS shadows work well in high-contrast.
- **Artifacts:** Low-precision HDR formats (`R11F_G11F_B10F`) may clip in extreme contrast scenarios. `RGB16F` (high quality) setting avoids this.

**Confidence:** medium-high. **Verification:** verified-in-source where found; "not found" claims verified by systematic search.

---

## Section N: Failure Modes and Artifact Prevention

### Shimmer
- **Mitigation:** TAA with sub-pixel jitter (default Halton 23x16). Negative LOD bias during dynamic resolution. Guard band padding (16px alignment) to prevent edge artifacts.
- **Fails when:** TAA disabled and MSAA disabled — no sub-pixel anti-aliasing. Thin geometry (fences, wires) in motion.

### Ghosting
- **Mitigation:** Neighborhood clamping (AABB or AABB_VARIANCE). `varianceGamma` controls aggressiveness. `boxClipping = ACCURATE` clips history to current neighborhood.
- **Fails when:** Dynamic objects move significantly between frames. No per-pixel motion vectors means all dynamic object motion produces ghosting. This is the engine's most significant temporal artifact.

### Shadow Acne
- **Mitigation:** Normal bias (applied during shadow rendering). Receiver plane depth bias (`dFdx`/`dFdy` based). VSM uses minimum variance floor with depth-derivative-based dynamic calculation. PCF scissor clamping prevents sampling outside shadow map bounds.
- **Fails when:** Very thin geometry, extreme light angles, insufficient bias (application must tune).

### LOD Pop
- **Mitigation:** `updatePrimitivesLod()` per frame. LOD bias adjustable. No built-in cross-fade / dithered LOD transition found in examined sources.
- **Fails when:** Abrupt LOD transitions without blending. Application must handle LOD transition smoothing.

### Transparency Sorting
- **Mitigation:** Back-to-front sorting by distance. `blendOrder` (15-bit) for manual ordering. Two-pass transparency flag for objects needing front-then-back rendering.
- **Fails when:** Intersecting transparent objects. Complex transparency scenes with many overlapping layers. No OIT solution.

### Temporal Instability
- **Mitigation:** TAA with history clamping. `preventFlickering` option for adaptive feedback. Bloom threshold + firefly reduction. Temporal noise offset for shadow sampling.
- **Fails when:** Specular highlights on rough surfaces (fireflies), highly animated scenes, particle effects, rapid camera motion.

### Engine-Specific Issues
- **Single directional light:** Only one "sun" supported. Scenes requiring multiple directional lights (e.g., stage lighting) cannot be represented.
- **Single IBL:** No spatial blending between multiple environment probes. Indoor/outdoor transitions produce incorrect ambient lighting.
- **256 punctual light limit:** Hard-coded in froxel record encoding. Large scenes may hit this.
- **No motion vectors:** Fundamental limitation for TAA quality on dynamic scenes.

**Confidence:** high. **Verification:** verified-in-source.

---

## Section O: Cost Models

### BRDF Evaluation
- **GPU:** 1 GGX NDF + 1 Smith visibility + 1 Schlick Fresnel per light per fragment. ~15-20 ALU ops per light (isotropic). Anisotropy adds ~10 ops. Clear coat adds a second GGX lobe.
- **Memory:** Material UBOs + per-renderable UBOs (small, constant per material).
- **Scaling:** Linear with visible light count per froxel.

### Froxel Light Culling
- **CPU:** O(lights * froxels_in_light_volume). Parallelized across job system. Main bottleneck is light-to-froxel intersection.
- **GPU:** Single froxel lookup per fragment (constant time).
- **Memory:** `froxelsUniforms` + `froxelRecordUniforms` UBOs, bounded by 256 lights * froxel count.
- **Scaling:** CPU cost linear with light count. GPU cost linear with lights-per-froxel.

### Shadows
- **GPU (rendering):** Linear with shadow caster triangle count * number of shadow maps.
- **GPU (sampling):** PCF: 1-4 taps. DPCF: 12 taps. PCSS: 32 taps (with gather = ~128 comparisons). VSM: 1 tap.
- **Memory:** Shadow atlas layers * dimension^2 * format bytes. At 2048x2048 DEPTH32F, 4 cascades = ~64MB.
- **Quality cliff:** PCF (hard) -> DPCF (moderate, noisy without TAA) -> PCSS (expensive, noisy without TAA).

### SSAO
- **GPU:** Structure pass (depth-only, half-res) + SSAO pass (7-32 samples per pixel) + bilateral blur (11-23 kernel).
- **Memory:** Structure depth + SSAO buffer (half-res, RGB8 or R8).
- **Scaling:** Cost proportional to `resolution * sampleCount * blurKernelSize`.
- **Quality cliff:** Noticeable quality drop from HIGH (16 samples) to LOW (7 samples).

### SSR
- **GPU:** SSR pass (renders reflection objects with ray marching) + mipchain generation.
- **Memory:** RGBA16F reflection buffer + DEPTH32F transient + SSR mipchain + previous frame history.
- **Hidden prerequisite:** Structure pass must be enabled. Requires one frame of history (first frame has no reflections).
- **Scaling:** Cost proportional to reflection-object pixel count * ray march steps.

### TAA
- **GPU:** Full-screen pass with history sampling + neighborhood clamping. ~10-15 texture samples.
- **Memory:** History buffer (same format/size as color buffer, persists).
- **Hidden prerequisite:** Jitter in projection matrix. Negative LOD bias needed to avoid blurriness.

### Bloom
- **GPU:** N downscale passes + N blur passes + N upsample passes (N = levels, typically 4-8).
- **Memory:** Bloom mipchain texture (R11G11B10F at bloom resolution).
- **Scaling:** Cost linear with level count. Independent of scene complexity.

### Color Grading
- **GPU:** Single full-screen pass with 3D LUT lookup.
- **Memory:** 32^3 RGBA16F LUT = 256KB. Recomputed only when grading parameters change.
- **Scaling:** Constant cost.

**Confidence:** high (relative costs). **Verification:** verified-in-source (implementation details); cost magnitudes are inferred from algorithm complexity.

---

## Section P: Image Quality — Realism Drivers

### Per Realism Bucket Analysis

**Material/Surface quality:**
Filament's PBR material model is exceptionally well-implemented. The Cook-Torrance BRDF with height-correlated Smith GGX, energy compensation (Kulla-Conty), clear coat, anisotropy, sheen, subsurface, and refraction with spectral dispersion provides a comprehensive and physically accurate surface appearance. The DFG LUT and split-sum IBL approximation are state of the art. **Rating: Excellent.**

**Direct lighting:**
Single directional light with disc-area approximation. Froxel-based punctual lighting with physically-based attenuation and pre-exposed intensities. Physical camera exposure model. Limited to 256 punctual lights. No area lights beyond the sun disc. **Rating: Good for moderate scenes, limited for large/complex lighting.**

**Indirect lighting / GI:**
IBL-only (single cubemap + SH). No real-time GI, no probe blending, no voxel-based solutions. This is the engine's biggest realism limitation for spatially-varying environments. Excellent for uniform outdoor or studio lighting; poor for multi-room interiors or mixed indoor/outdoor. **Rating: Limited for spatially-complex scenes.**

**Shadows:**
Comprehensive shadow solution with PCF/DPCF/PCSS/VSM, CSM for directional light, contact shadows. Good quality when tuned. PCSS provides physically-plausible soft shadows with contact hardening. **Rating: Good to excellent.**

**Ambient occlusion:**
Solid SAO/GTAO implementation with specular AO (Lagarde, bent normals), multi-bounce AO, micro-shadowing. Applied to both diffuse and specular indirect lighting. **Rating: Good.**

**Anti-aliasing:**
TAA with comprehensive controls. MSAA support. FXAA fallback. However, missing motion vectors severely limits TAA quality on dynamic scenes. **Rating: Good for static, moderate for dynamic.**

**Post-processing:**
Physically-based DOF, multi-level bloom, comprehensive color grading, fog with height/inscattering, dynamic resolution with FSR1. No motion blur. **Rating: Good.**

### Top 3-5 Systems Carrying Most Perceptual Realism

1. **PBR Material Model (BRDF + energy compensation + clear coat + sheen)** — The foundation of visual quality. Filament's material system is one of the best-documented and most physically accurate in open source.

2. **IBL + SH Diffuse Irradiance** — In environments where a single IBL is appropriate (outdoor, studio), this produces excellent ambient lighting with correct energy balance.

3. **Shadow System (PCSS + CSM + contact shadows)** — Physically-plausible soft shadows with contact hardening ground objects convincingly in the scene.

4. **SSAO with Specular AO** — The combination of diffuse AO, specular AO (Lagarde or bent normals), multi-bounce AO, and micro-shadowing provides subtle but important grounding and material definition.

5. **Color Grading Pipeline** — The comprehensive 3D LUT-based pipeline with multiple tone mappers, night adaptation, and gamut mapping enables cinematic output quality.

### Biggest Strength

Filament's **material model documentation and implementation** is its crown jewel. The Filament PBR design document (Filament.md.html) is one of the most comprehensive publicly available references for real-time PBR, and the shader code faithfully implements every described equation with careful attention to numerical precision (mediump safety, fp16 overflow prevention, Lagrange identity).

### Most Visible Weakness

**Single IBL / No spatial GI variation.** Any scene with spatially varying indirect lighting (rooms, corridors, indoor-outdoor transitions, caves) will have incorrect ambient lighting across most of its volume. Combined with the absence of reflection probes with blending, this limits Filament's realism in architecturally complex environments.

**Confidence:** high. **Verification:** verified-in-source + verified-in-docs.

---

## Section Q: Unresolved Questions and Assumptions

1. **Reflection probes:** No built-in reflection probe system with spatial blending was found. It is possible this exists in an application-level layer, a newer version, or an extension not examined. **What would falsify:** Finding a `ReflectionProbe` or `LightProbe` class with spatial blending logic.

2. **Motion blur:** No motion blur implementation was found. **What would falsify:** Finding a motion blur post-process pass or motion vector generation system.

3. **Decals:** No decal system was found. **What would falsify:** Finding a decal projection material or deferred decal pass.

4. **Auto-exposure:** The engine provides exposure math utilities but no automatic histogram/average-luminance-based auto-exposure was found in the rendering pipeline. **What would falsify:** Finding an automatic exposure adaptation system that reads back luminance and adjusts camera parameters.

5. **Area lights beyond sun disc:** No general area light (rectangle, sphere, tube, IES profile as area) was found in the default lighting path. The froxel system stores IES-related data fields but only point and spot lights were identified in the evaluation loop. **What would falsify:** Finding an area light evaluation function in the punctual light loop.

6. **LOD cross-fade:** No dithered or blended LOD transition was found. **What would falsify:** Finding a LOD blending mechanism in the renderable or material system.

7. **SSR temporal stability:** The SSR system reads previous frame color as history and the SSR output is mipmapped for roughness, but no dedicated temporal denoising filter for SSR was identified. SSR noise relies on TAA for convergence. **What would falsify:** Finding a dedicated SSR temporal accumulation/denoising pass.

---

## Section R: Debuggability / Observability

### Debug Registry

Filament exposes a `DebugRegistry` with runtime-settable properties:
- `d.renderer.doFrameCapture`: Triggers GPU frame capture (RenderDoc/Xcode/etc.)
- `d.renderer.disable_buffer_padding`: Disables 16-pixel alignment padding
- `d.renderer.disable_subpasses`: Disables color-grading-as-subpass and custom resolve
- `d.shadowmap.display_shadow_texture`: Visualizes shadow atlas (with scale, layer, level, channel, power controls)
- `d.stereo.combine_multiview_images`: Debug multiview rendering

[SOURCE: details/Renderer.cpp:113-137]

### Frame Graph Viewer

`FILAMENT_ENABLE_FGVIEWER` compile flag enables a frame graph debug server (`fgviewer::DebugServer`) that provides the frame graph structure for external visualization tools. [SOURCE: details/Renderer.cpp:1558-1563]

### Frame Graph Export

Commented-out but available: `fg.export_graphviz()` exports the frame graph as a GraphViz DOT file. [SOURCE: details/Renderer.cpp:1565-1567]

### Froxel Visualization

`CONFIG_DEBUG_FROXEL_VISUALIZATION` enables a color-coded overlay showing light count per froxel (black=0 to white=16+). Controlled by `frameUniforms.enableFroxelViz`. [SOURCE: surface_light_punctual.fs:249-272]

### Shadow Cascade Visualization

Debug pass `ppm.debugShadowCascades()` overlays cascade assignments on the scene. [SOURCE: details/Renderer.cpp:1363-1366]

### Frame Timing

`FrameInfoManager` tracks per-frame timing with display present latency, vsync timing, and configurable history size. Accessible via `Renderer::getFrameInfoHistory()`. [SOURCE: details/Renderer.cpp:98-99, 122-127]

### Tracing

`FILAMENT_TRACING_CALL` / `FILAMENT_TRACING_FRAME_ID` macros for systrace/Tracy integration. [SOURCE: details/Renderer.cpp:285-286]

**Confidence:** high. **Verification:** verified-in-source.

---

## Section S: Narrative Insights

### 1. The Forward Renderer Bet Pays Off for Mobile

Filament's decision to avoid deferred rendering entirely is unusual for a PBR engine in 2024-2026. Most modern engines use some form of deferred or hybrid approach. By staying pure forward, Filament avoids the bandwidth cost of G-buffers (critical on mobile where bandwidth is often the bottleneck), at the cost of re-evaluating all material properties per light. The froxel system makes this viable by limiting per-fragment light iteration to a small, spatially-coherent set.

The 256-light hard limit from 8-bit froxel record encoding is a concrete architectural constraint that flows directly from this decision — with a deferred approach, light count would be limited only by the per-tile data structure size. [SOURCE: Froxelizer.h:82, surface_light_punctual.fs:86-91]

### 2. The "As-Subpass" Color Grading Path is Architecturally Elegant

Filament can perform color grading as a subpass of the main color pass (when supported by the backend and when bloom/DOF/TAA are disabled). This eliminates a full-screen pass and the associated bandwidth of writing HDR then reading it back. The conditions are checked in `renderJob()`:

```
isSubpassPossible = msaaSampleCount <= 1 && hasColorGrading &&
                    !bloomOptions.enabled && !dofOptions.enabled && !taaOptions.enabled;
```

This is a sophisticated optimization that trades post-processing flexibility for bandwidth efficiency — exactly the kind of decision a mobile-first renderer makes. [SOURCE: details/Renderer.cpp:757-761]

### 3. Energy Compensation is Implemented but Diffuse Energy Conservation is Not

The comment in `surfaceShading()` reads: `// TODO: attenuate the diffuse lobe to avoid energy gain`. The specular lobe has proper Kulla-Conty energy compensation (`pixel.energyCompensation`), but the diffuse lobe is not reduced to compensate for the energy added back to the specular. This means at high roughness, the total reflected energy may slightly exceed the incident energy. The effect is typically small and difficult to perceive, but it is technically an energy conservation violation. [SOURCE: surface_shading_model_standard.fs:118-122]

### 4. The SSR Implementation is Temporal but Not Accumulative

SSR reads the previous frame's *color buffer* (not a dedicated SSR accumulation buffer). This means reflections always show what was visible in the previous frame, creating a one-frame latency. There is no dedicated temporal accumulation or denoising for reflections. The quality relies on: (a) the gaussian mipchain providing roughness-based blur, and (b) TAA smoothing the noise from per-pixel jitter. This is simpler and cheaper than a dedicated SSR denoiser (like SSSR in AMD FidelityFX) but produces noisier results, especially on surfaces with moderate roughness. [SOURCE: PostProcessManager.cpp:726-816, surface_light_reflections.fs:203-262]

### 5. The Frame Graph is Recreated Every Frame

Unlike some engines where the render graph persists and is re-executed, Filament creates a completely new `FrameGraph` object every frame in `renderJob()`. This means the graph structure can change dynamically (e.g., SSR pass is only added when `ssReflectionsOptions.enabled`), but it also means the compilation cost (dependency analysis, resource allocation) is paid every frame. The `TextureCache` amortizes the actual GPU allocation cost by reusing textures across frames. [SOURCE: details/Renderer.cpp:885-886, 1556]

### 6. Guard Band is a Subtle Quality Feature

Filament optionally adds a 16-pixel guard band around the rendering viewport. This prevents SSAO and other screen-space effects from producing artifacts at screen edges. The guard band works by scaling the camera's field of view to cover the extra pixels, then cropping during post-processing. This is a thoughtful detail that many engines omit, leading to visible edge darkening in SSAO. [SOURCE: details/Renderer.cpp:814-870, Options.h:658-660]

### 7. The Material Documentation Sets a Standard

Filament's `Filament.md.html` design document is not just documentation — it is a comprehensive PBR reference work that derives every equation from first principles, explains every design decision with alternatives considered, and includes inline code. This is cited as a primary reference by many other engines and tutorials. The fact that the shader code (`surface_brdf.fs`, `surface_shading_model_standard.fs`) matches the document equation-for-equation makes this codebase unusually transparent. [SOURCE: docs_src/src_markdeep/Filament.md.html]

### 8. Spectral Dispersion is Surprisingly Sophisticated

The refraction system includes a 4-wavelength spectral dispersion model with pre-computed color-matching matrices (K0-K3) generated by a custom `specgen` tool. This produces chromatic aberration in refractive materials (glass, gems) with physically-meaningful spectral behavior, not just a simple RGB offset. This level of sophistication in a mobile-first engine is notable. [SOURCE: surface_light_indirect.fs:552-577]

**Confidence:** high. **Verification:** verified-in-source for all findings.

---

*End of Phase 1 Report: Filament v1.70.2*
