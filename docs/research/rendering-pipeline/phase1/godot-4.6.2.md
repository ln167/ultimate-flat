# Godot 4.6.2 Rendering Pipeline Deep Dive

```
Engine:           Godot
Release Tag:      4.6.2-stable
Commit SHA:       001aa128b1cd80dc4e47e823c360bccf45ed6bad
Docs Version:     https://docs.godotengine.org/en/4.6/ (accessed 2026-04-02)
Default Path:     Forward+ (Forward Clustered) via RenderingDevice (Vulkan backend)
Researcher:       Phase 1 Godot Agent
Date:             2026-04-02
Entry Points:     servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.cpp
                  servers/rendering/renderer_rd/renderer_scene_render_rd.cpp
                  servers/rendering/renderer_rd/shaders/forward_clustered/scene_forward_clustered.glsl
                  servers/rendering/renderer_rd/shaders/scene_forward_lights_inc.glsl
                  servers/rendering/renderer_rd/shaders/scene_forward_gi_inc.glsl
                  servers/rendering/renderer_rd/effects/ (all effect implementations)
                  servers/rendering/renderer_rd/environment/ (gi.cpp, sky.cpp, fog.cpp)
                  servers/rendering/renderer_rd/cluster_builder_rd.cpp
                  servers/rendering/renderer_scene_cull.cpp
                  servers/rendering/rendering_device_graph.h
```

---

## Section A: Pipeline Overview

### Forward, Deferred, Hybrid, or Other?

Godot 4.6.2's high-fidelity desktop path is **Forward+ (Forward Clustered)**. It is a single-pass forward renderer that uses a clustered light culling structure to index lights, decals, and reflection probes per-fragment. It is NOT deferred -- there is no G-buffer in the classic sense. However, the depth pre-pass optionally writes a normal+roughness buffer and VoxelGI indices that feed into screen-space and GI compute passes, giving it some characteristics of a light pre-pass system.

**Evidence:** The class hierarchy is `RenderForwardClustered : RendererSceneRenderRD`. The main pass mode is `PASS_MODE_COLOR` with all lighting evaluated inline in the fragment shader. [SOURCE: `render_forward_clustered.h:77-83`, `render_forward_clustered.cpp:1674-2534`]

**Confidence:** high | verified-in-source

### Complete Pass List in Execution Order

1. **SDFGI Update** -- cascade updates, light injection, probe processing (compute)
2. **VoxelGI Setup** -- assign render indices, prepare GI instances
3. **VRS Update** -- variable rate shading texture generation (if enabled)
4. **Render List Fill** -- CPU-side: fill opaque, motion, alpha lists; sort; fill instance data
5. **Sky Setup** -- radiance cubemap update, half/quarter res sky buffers
6. **Depth Pre-Pass** -- opaque geometry depth (optionally normal+roughness+voxelGI)
7. **MSAA Depth Resolve** -- resolve MSAA depth/normal if needed
8. **Compositor Effects: Pre-Opaque** -- user compositor effects callback
9. **Shadow Rendering** -- omni cubemap shadows, directional CSM shadows, spot shadows (parallel with GI)
10. **GI Processing** -- `gi.process_gi()` merges SDFGI + VoxelGI into ambient/reflection textures (compute)
11. **SSAO** -- screen-space ambient occlusion (compute, from depth pre-pass)
12. **SSIL** -- screen-space indirect lighting (compute, from depth pre-pass)
13. **SSR** -- screen-space reflections (compute, from previous frame)
14. **Cluster Build** -- light/decal/reflection-probe cluster bake (raster + compute)
15. **Volumetric Fog Update** -- froxel volume compute passes
16. **Opaque Color Pass** -- main forward+ shading pass (all direct + indirect lighting)
17. **Motion Vector Pass** -- re-render objects with motion for upscaler/TAA
18. **Compositor Effects: Post-Opaque**
19. **Sky Draw** -- draw sky into color buffer (after opaque, before transparent)
20. **MSAA Resolve** -- resolve color/depth/normal/specular
21. **Compositor Effects: Post-Sky**
22. **Sub-Surface Scattering** -- screen-space SSS pass (if separate specular enabled)
23. **Specular Merge** -- merge separate specular back into color buffer
24. **Screen Texture Copy** -- copy color for screen_texture reads in transparent shaders
25. **Depth Texture Copy** -- copy depth for depth_texture reads
26. **Compositor Effects: Pre-Transparent**
27. **Transparent Color Pass** -- alpha-sorted transparent objects (forward+)
28. **Final MSAA Resolve** -- resolve all remaining MSAA buffers
29. **Framebuffer Copy for SSIL/SSR** -- copy current frame for next frame's SS effects
30. **Compositor Effects: Post-Transparent**
31. **Temporal Upscaling / TAA** -- FSR2, MetalFX Temporal, or TAA resolve
32. **Depth of Field** -- bokeh DOF (compute or raster)
33. **Auto Exposure** -- luminance reduction + adaptation
34. **Glow / Bloom** -- Gaussian glow mip chain
35. **Tonemapping** -- tonemapper + FXAA + debanding + color correction + sRGB conversion
36. **SMAA** -- morphological AA (if selected, after tonemap)
37. **Spatial Upscaling** -- FSR1 or MetalFX Spatial (if selected)

**Evidence:** `render_forward_clustered.cpp:1674-2534`, `renderer_scene_render_rd.cpp:453-884` (RENDER_TIMESTAMP markers and draw_command labels). [SOURCE]

**Confidence:** high | verified-in-source

### High-Level Data Flow Diagram (ASCII)

```
CPU Cull (frustum + occlusion)
         |
         v
+-- Render Lists (opaque, motion, alpha) --+
|                                          |
v                                          |
[Depth Pre-Pass]---depth/normal/roughness  |
    |        |                             |
    |        +-->  [SSAO]  --> ao_texture  |
    |        +-->  [SSIL]  --> ssil_buf    |
    |        +-->  [GI process] ---------->|----> gi_ambient + gi_reflection
    |                                      |
    +------> [Shadow Maps]                 |
    |             |                        |
    v             v                        |
[Cluster Build] <-- lights/decals/probes   |
         |                                 |
         v                                 |
[Volumetric Fog] --> fog_volume_3d         |
         |                                 |
         v                                 v
    [Opaque Color Pass] <-- cluster + shadows + GI + fog + SSAO + SSIL
         |
         v
    [Motion Pass] (objects with per-object motion)
         |
         v
    [Sky Draw]
         |
         v
    [SSS + Specular Merge]
         |
         v
    [Screen/Depth Copy for Transparent shaders]
         |
         v
    [Transparent Pass]
         |
         v
    [SSR copy for next frame] + [SSIL copy for next frame]
         |
         v
    [FSR2 / TAA / MetalFX Temporal]
         |
         v
    [DOF] --> [Auto Exposure] --> [Glow] --> [Tonemap + FXAA + Color Correction]
         |
         v
    [SMAA] --> [Spatial Upscale (FSR1)] --> Final Output
```

### Frame Graph / Render Graph System

Godot 4.6.2 does NOT use a modern frame graph / render graph for pass scheduling. Instead, it uses `RenderingDeviceGraph` (`rendering_device_graph.h`) which is a **command recording and barrier insertion system**, not a declarative render graph. Passes are recorded imperatively via `draw_list_begin`/`draw_list_end` and `compute_list_begin`/`compute_list_end`. The graph tracks resource usage (textures, buffers) and automatically inserts Vulkan pipeline barriers between commands. Dependencies are inferred from resource access patterns rather than being declared upfront.

Transient resources are managed through `RenderSceneBuffersRD`, which uses a scoped texture cache (`create_texture` with scope/name pairs). Textures are lazily allocated on first access and persist until explicitly freed or the render buffer is reconfigured. There is no automatic transient aliasing.

**Evidence:** `rendering_device_graph.h:45-100` shows `RecordedCommand` types including `TYPE_DRAW_LIST`, `TYPE_COMPUTE_LIST`, `TYPE_TEXTURE_RESOLVE`, etc. The graph handles barriers via tracked resource access. [SOURCE]

**Confidence:** high | verified-in-source

### CPU/GPU Division

- **CPU:** Scene culling (frustum + software occlusion), render list sorting, instance data upload, shadow setup, light buffer updates, cluster element setup
- **GPU (Raster):** Depth pre-pass, shadow map rendering, opaque/transparent color passes, sky draw, tonemapping, SMAA
- **GPU (Compute):** SDFGI processing, GI compositing, SSAO, SSIL, SSR, volumetric fog, glow, luminance reduction, FSR2/TAA, DOF (when storage available), cluster store

Draw calls are submitted via `RD::get_singleton()->draw_list_begin/end()`. Each pass opens a draw list (which maps to a Vulkan render pass), then iterates over the sorted render list calling `_render_list` which binds pipelines and uniform sets per-material and issues indexed draws.

**Evidence:** `render_forward_clustered.cpp:680-684` shows draw list creation; `renderer_scene_cull.cpp:2816-2920` shows CPU culling. [SOURCE]

**Confidence:** high | verified-in-source

---

## Section A.5: Renderer Identity / Design Intent

Godot's Forward+ renderer is optimized for **broad scalability and authoring convenience across a wide range of game types**. It is designed as a general-purpose renderer that must serve both simple 3D games and more complex scenes, running on hardware from integrated GPUs to high-end discrete cards.

Key design priorities:
1. **Wide hardware compatibility** -- the RenderingDevice abstraction targets Vulkan, D3D12, and Metal
2. **Shader authoring simplicity** -- Godot's own shading language compiles to GLSL/SPIR-V, with user code injected into uber-shaders via `#CODE` blocks
3. **Scalable quality** -- GI has three tiers (LightmapGI, VoxelGI, SDFGI); shadows have quality levels; SS effects are optional
4. **Single-pass forward** -- avoids G-buffer bandwidth at the cost of per-fragment light loop; clustered indexing keeps light count manageable

This informs later choices: the lack of a G-buffer means all material parameters must be available in the forward pass; the optional depth pre-pass exports normal+roughness specifically for SS effects; GI results are composited in the fragment shader rather than in a deferred lighting pass.

**Evidence:** Architecture visible throughout the codebase; optional depth pre-pass modes in `render_forward_clustered.h:194-203`; GI fallback chain in fragment shader `scene_forward_clustered.glsl:1802-1977`. [SOURCE]

**Confidence:** high | verified-in-source

---

## Section B: Per-Pass Dataflow Artifact

### Pass: SDFGI Update

```
Pass: SDFGI Update
  Inputs:              Scene geometry (rendered into SDF volumes), light data, previous cascade state
  Outputs:             SDFGI cascade 3D textures (lightprobe octahedral maps, SDF distance fields)
  Coordinate spaces:   World space (cascades centered on camera)
  Temporal deps:       Reads previous cascade state; incremental update over multiple frames
  Resource formats:    Lightprobe textures: octahedral maps in 3D textures; SDF: R8 3D textures
  Update frequency:    Incremental per-frame (configurable frames_to_converge, frames_to_update_light)
  Later consumers:     GI Processing pass, fragment shader GI integration
  Cost driver:         Number of cascades (up to 8), probe count per cascade, ray count setting
  Evidence:            [SOURCE] gi.h:40-44 (SDFGI shaders), render_forward_clustered.cpp:1702-1729
```

### Pass: Depth Pre-Pass

```
Pass: Depth Pre-Pass
  Inputs:              Opaque geometry (from RENDER_LIST_OPAQUE), transforms, material alpha-test textures
  Outputs:             Depth buffer (D24/D32), optional normal+roughness (RGBA8_UNORM), optional VoxelGI indices (RG8_UINT)
  Coordinate spaces:   View/clip space
  Temporal deps:       None (pure geometry pass)
  Resource formats:    Depth: DATA_FORMAT_D24_UNORM_S8_UINT or DATA_FORMAT_D32_SFLOAT_S8_UINT
                       Normal+Roughness: DATA_FORMAT_R8G8B8A8_UNORM (RGB=normal*0.5+0.5, A=roughness encoded)
                       VoxelGI: DATA_FORMAT_R8G8_UINT
  Update frequency:    Per-frame
  Later consumers:     SSAO, SSIL, SSR, GI processing, cluster build, shadow filtering
  Cost driver:         Vertex count of opaque geometry; overdraw minimal (depth-only unless normal needed)
  Evidence:            [SOURCE] render_forward_clustered.cpp:2081-2127, .h:253-270 (format functions)
```

### Pass: Shadow Maps (Directional CSM)

```
Pass: Shadow Maps (Directional CSM)
  Inputs:              Geometry instances culled to light frustum, light projection matrices
  Outputs:             Directional shadow atlas (single 2D depth texture, subdivided into cascade rects)
  Coordinate spaces:   Light space (per cascade)
  Temporal deps:       None (re-rendered each frame for dynamic objects)
  Resource formats:    Depth texture in shadow atlas
  Update frequency:    Per-frame (all visible cascades)
  Later consumers:     Opaque and transparent color passes (shadow sampling), volumetric fog
  Cost driver:         Number of splits (2 or 4), shadow atlas resolution, geometry complexity
  Evidence:            [SOURCE] render_forward_clustered.cpp:2569-2700 (_render_shadow_pass)
```

### Pass: Shadow Maps (Omni/Spot)

```
Pass: Shadow Maps (Omni/Spot)
  Inputs:              Geometry instances per light, light parameters
  Outputs:             Shadow atlas regions (quadrant-subdivided atlas for spot; cubemap for omni)
  Coordinate spaces:   Light space (dual paraboloid for omni point, or cubemap)
  Temporal deps:       Cached in atlas; re-rendered when dirty
  Resource formats:    Shadow atlas depth texture (shared across all positional lights)
  Update frequency:    Per-frame for visible/dirty lights
  Later consumers:     Opaque/transparent passes
  Cost driver:         Number of shadow-casting lights, cubemap faces for omni, atlas subdivision
  Evidence:            [SOURCE] render_forward_clustered.cpp:2569-2850
```

### Pass: GI Processing (Compute)

```
Pass: GI Processing
  Inputs:              Normal+roughness texture, depth, VoxelGI 3D textures, SDFGI cascades,
                       camera matrices, voxel GI instance data
  Outputs:             GI ambient texture (RGBA16F), GI reflection texture (RGBA16F)
  Coordinate spaces:   Screen space (outputs), world space (GI lookups)
  Temporal deps:       SDFGI cascades accumulate over frames; VoxelGI is persistent
  Resource formats:    Output: RGBA16F at internal resolution (half-res optional)
  Update frequency:    Per-frame (reads persistent GI data)
  Later consumers:     Opaque color pass fragment shader (when not using forward GI path)
  Cost driver:         Resolution, number of VoxelGI instances, SDFGI cascade count
  Evidence:            [SOURCE] gi.cpp (process_gi function), render_forward_clustered.cpp:1576-1578
```

### Pass: SSAO

```
Pass: SSAO
  Inputs:              Linearized depth (downsampled), normal+roughness buffer
  Outputs:             SSAO final texture (R8 at internal res, via deinterleaved processing)
  Coordinate spaces:   Screen space (view-space depth)
  Temporal deps:       None (single-frame)
  Resource formats:    Linear depth: R16F multi-level; SSAO: R8; intermediate deinterleaved buffers
  Update frequency:    Per-frame
  Later consumers:     Opaque color pass (ambient occlusion modulation in fragment shader)
  Cost driver:         Resolution, quality setting (LOW/MEDIUM/HIGH/ULTRA), half-size option
  Evidence:            [SOURCE] ss_effects.h:119-142, render_forward_clustered.cpp:1593-1607
```

### Pass: SSIL

```
Pass: SSIL
  Inputs:              Linearized depth (downsampled), normal+roughness buffer, previous frame color
  Outputs:             SSIL final texture (RGBA at internal res)
  Coordinate spaces:   Screen space
  Temporal deps:       Reads previous frame's color buffer for indirect bounce color
  Resource formats:    SSIL output: same as color format; intermediate deinterleaved buffers
  Update frequency:    Per-frame (uses temporal previous frame)
  Later consumers:     Fragment shader ambient light modulation
  Cost driver:         Resolution, quality setting, half-size option
  Evidence:            [SOURCE] ss_effects.h:96-117, render_forward_clustered.cpp:1604-1606
```

### Pass: SSR

```
Pass: SSR (Screen-Space Reflections)
  Inputs:              Previous frame color (mipmapped), normal+roughness, depth, camera matrices
  Outputs:             SSR color buffer (half or full res, mipmapped), SSR mip level buffer
  Coordinate spaces:   Screen space (ray march in view space)
  Temporal deps:       Reads previous frame's color buffer (NOT current frame)
  Resource formats:    SSR output: base data format (RGBA16F typically); HiZ for ray march
  Update frequency:    Per-frame
  Later consumers:     Fragment shader specular reflection blending
  Cost driver:         Resolution, max ray steps, half-size option
  Evidence:            [SOURCE] ss_effects.h:144-154, render_forward_clustered.cpp:1609-1611
```

### Pass: Cluster Build

```
Pass: Cluster Build
  Inputs:              Light/decal/reflection probe transforms and bounds, depth buffer, camera
  Outputs:             Cluster buffer (SSBO), cluster element counts
  Coordinate spaces:   Screen space tiles (32x32 pixel clusters)
  Temporal deps:       None
  Resource formats:    Cluster buffer: uint32 SSBO with bitmasks per element type per cluster
  Update frequency:    Per-frame
  Later consumers:     Opaque and transparent color passes (per-fragment light/decal/probe lookup)
  Cost driver:         Number of lights/decals/probes, screen resolution (cluster count)
  Evidence:            [SOURCE] cluster_builder_rd.h:140-210, render_forward_clustered.cpp:1616-1644
```

### Pass: Volumetric Fog

```
Pass: Volumetric Fog
  Inputs:              Light data, shadow atlas, directional shadow, fog volume shapes, GI probes,
                       camera matrices, previous frame fog volume (temporal filtering)
  Outputs:             3D fog texture (RGBA16F froxel volume, default 128x128x128)
  Coordinate spaces:   Froxel space (view-aligned 3D grid)
  Temporal deps:       Temporal filtering with previous frame's fog volume
  Resource formats:    RGBA16F 3D texture
  Update frequency:    Per-frame (with temporal accumulation)
  Later consumers:     Fragment shader fog application (opaque + transparent)
  Cost driver:         Volume resolution, number of fog volumes, light count
  Evidence:            [SOURCE] fog.h:298-372, render_forward_clustered.cpp:1648-1651
```

### Pass: Opaque Color Pass

```
Pass: Opaque Color Pass
  Inputs:              Opaque geometry, cluster buffer, shadow atlas(es), GI textures (ambient+reflection),
                       SSAO, SSIL, SSR, volumetric fog, radiance octmap, lightmaps, environment,
                       camera/scene UBOs, material textures
  Outputs:             Color buffer (RGBA16F), optional separate specular (RGBA16F),
                       optional motion vectors (RG16F)
  Coordinate spaces:   View/clip (vertex), screen space (fragment cluster lookup)
  Temporal deps:       SSR reads previous frame; SSIL reads previous frame
  Resource formats:    Color: DATA_FORMAT_R16G16B16A16_SFLOAT (default)
                       Specular: DATA_FORMAT_R16G16B16A16_SFLOAT
                       Motion: DATA_FORMAT_R16G16_SFLOAT
  Update frequency:    Per-frame
  Later consumers:     Sky draw (depth test), SSS, specular merge, transparent pass, TAA/FSR2, post-process
  Cost driver:         Fragment count * (light count per cluster + GI lookups + shadow samples);
                       this is THE dominant pass in most scenes
  Evidence:            [SOURCE] render_forward_clustered.cpp:2152-2218, scene_forward_clustered.glsl:1205-2999
```

### Pass: Motion Vector Pass

```
Pass: Motion Vector Pass
  Inputs:              Objects with per-object motion (RENDER_LIST_MOTION), previous transforms
  Outputs:             Motion vector buffer (RG16F), color buffer updates
  Coordinate spaces:   Clip space (current and previous)
  Temporal deps:       Previous frame camera and object transforms
  Resource formats:    DATA_FORMAT_R16G16_SFLOAT
  Update frequency:    Per-frame (only for objects with motion when using upscaling)
  Later consumers:     FSR2, TAA, MetalFX Temporal
  Cost driver:         Number of moving objects
  Evidence:            [SOURCE] render_forward_clustered.cpp:2193-2217
```

### Pass: Sky Draw

```
Pass: Sky Draw
  Inputs:              Sky material, radiance cubemap, half/quarter res sky buffers, environment settings
  Outputs:             Writes into color buffer at depth=1.0
  Coordinate spaces:   View/clip space
  Temporal deps:       None
  Resource formats:    Writes to existing color framebuffer
  Update frequency:    Per-frame
  Later consumers:     MSAA resolve, transparent pass
  Cost driver:         Sky shader complexity (custom sky shaders supported), resolution
  Evidence:            [SOURCE] render_forward_clustered.cpp:2260-2270, sky.h:49-100
```

### Pass: Sub-Surface Scattering

```
Pass: Sub-Surface Scattering
  Inputs:              Color buffer (diffuse channel), depth, camera projection
  Outputs:             Modified color buffer (blurred diffuse for SSS)
  Coordinate spaces:   Screen space
  Temporal deps:       None
  Resource formats:    Operates on internal color texture (RGBA16F)
  Update frequency:    Per-frame (when SSS materials present)
  Later consumers:     Specular merge pass
  Cost driver:         Resolution, SSS quality setting
  Evidence:            [SOURCE] render_forward_clustered.cpp:2299-2305, ss_effects.h:156-161
```

### Pass: Transparent Color Pass

```
Pass: Transparent Color Pass
  Inputs:              Alpha-sorted geometry (RENDER_LIST_ALPHA), same lighting resources as opaque
  Outputs:             Color buffer (blended)
  Coordinate spaces:   View/clip space
  Temporal deps:       None within pass
  Resource formats:    Writes to existing RGBA16F color buffer; no motion vector output
  Update frequency:    Per-frame
  Later consumers:     MSAA resolve, TAA/FSR2, post-process
  Cost driver:         Transparent object count * overdraw * (light count per cluster)
  Evidence:            [SOURCE] render_forward_clustered.cpp:2375-2393
```

### Pass: TAA Resolve

```
Pass: TAA Resolve
  Inputs:              Current frame color, previous frame history, depth, velocity, previous velocity
  Outputs:             Anti-aliased color (written back to internal texture)
  Coordinate spaces:   Screen space
  Temporal deps:       Previous frame color history, previous velocity buffer
  Resource formats:    Base data format (RGBA16F)
  Update frequency:    Per-frame
  Later consumers:     Post-processing chain (DOF, glow, tonemap)
  Cost driver:         Resolution
  Evidence:            [SOURCE] taa.h:38-58, render_forward_clustered.cpp:2501-2506
```

### Pass: FSR2

```
Pass: FSR2
  Inputs:              Internal-res color, depth, velocity, reactive mask, exposure, jitter, camera data
  Outputs:             Upscaled color at target resolution
  Coordinate spaces:   Screen space (internal -> target)
  Temporal deps:       FSR2 context maintains multi-frame accumulation
  Resource formats:    Input: RGBA16F at internal res; Output: RGBA16F at target res
  Update frequency:    Per-frame
  Later consumers:     Post-processing chain
  Cost driver:         Target resolution, internal resolution ratio
  Evidence:            [SOURCE] render_forward_clustered.cpp:2426-2471, fsr2.h
```

### Pass: Depth of Field

```
Pass: Depth of Field (Bokeh DOF)
  Inputs:              Color texture, depth texture, camera attributes (focal length, aperture)
  Outputs:             Modified color texture with DOF blur
  Coordinate spaces:   Screen space
  Temporal deps:       None
  Resource formats:    Uses blur textures (same base format); half-res intermediates
  Update frequency:    Per-frame (when DOF enabled via CameraAttributes)
  Later consumers:     Auto exposure, glow, tonemap
  Cost driver:         Resolution, bokeh quality setting
  Evidence:            [SOURCE] renderer_scene_render_rd.cpp:498-547, bokeh_dof.h
```

### Pass: Auto Exposure (Luminance Reduction)

```
Pass: Auto Exposure
  Inputs:              Internal color texture
  Outputs:             1x1 luminance buffer (R32F)
  Coordinate spaces:   Screen space (reduction)
  Temporal deps:       Previous luminance value (temporal adaptation)
  Resource formats:    Luminance chain: R32F mipmaps; final: R32F 1x1
  Update frequency:    Per-frame (with temporal smoothing via adjust_speed)
  Later consumers:     Glow threshold, tonemapping, FSR2 exposure
  Cost driver:         Minimal (log-average reduction)
  Evidence:            [SOURCE] renderer_scene_render_rd.cpp:549-573, luminance.h
```

### Pass: Glow (Bloom)

```
Pass: Glow
  Inputs:              Internal color texture, auto-exposure luminance, environment glow settings
  Outputs:             Glow mip chain texture (up to 7 levels)
  Coordinate spaces:   Screen space (progressive downsample)
  Temporal deps:       None
  Resource formats:    Base data format (RGBA16F), mipchain in blur textures
  Update frequency:    Per-frame
  Later consumers:     Tonemapping pass
  Cost driver:         Number of glow levels, resolution, bicubic upscale option
  Evidence:            [SOURCE] renderer_scene_render_rd.cpp:575-668
```

### Pass: Tonemapping

```
Pass: Tonemapping
  Inputs:              Color texture, glow texture, auto-exposure, color correction LUT,
                       environment settings (tonemapper, BCS, white point)
  Outputs:             Final LDR framebuffer (render target) or intermediate for SMAA/spatial upscale
  Coordinate spaces:   Screen space
  Temporal deps:       None
  Resource formats:    Input: RGBA16F; Output: RGBA8 (sRGB) or render target format
  Update frequency:    Per-frame
  Later consumers:     SMAA, spatial upscaler, or final display
  Cost driver:         Resolution (full-screen quad); FXAA applied here if enabled
  Evidence:            [SOURCE] renderer_scene_render_rd.cpp:670-807, tonemap.glsl
```

### Pass: SMAA

```
Pass: SMAA
  Inputs:              Tonemapped color
  Outputs:             Anti-aliased color
  Coordinate spaces:   Screen space
  Temporal deps:       None (morphological, single-frame)
  Resource formats:    Same as tonemap output
  Update frequency:    Per-frame
  Later consumers:     Spatial upscaler or final display
  Cost driver:         Resolution (3 sub-passes: edge detection, weight calculation, blending)
  Evidence:            [SOURCE] smaa.h, renderer_scene_render_rd.cpp:809-852
```

---

## Section C: Resource Representations

### G-Buffer Layout

Godot Forward+ does **not** have a traditional G-buffer. However, the depth pre-pass optionally writes auxiliary buffers:

| Buffer | Format | Channels | Purpose |
|--------|--------|----------|---------|
| Normal + Roughness | `R8G8B8A8_UNORM` | RGB = normal * 0.5 + 0.5 (best-fit encoded), A = roughness (encoded, see below) | SSAO, SSIL, SSR, GI |
| VoxelGI Indices | `R8G8_UINT` | R = voxelGI index 1, G = voxelGI index 2 | GI compositing |

Normal encoding: Normals are stored as `encode24(normal) * 0.5 + 0.5` in RGB channels. The `encode24` function uses the best-fit normal technique (Kaplanyan, CryEngine3 SIGGRAPH 2010) where normal components are scaled by a factor looked up from a precomputed 1024x1024 R8 texture to minimize quantization error when stored in 8-bit per component. [SOURCE: `best_fit_normal.glsl`, `scene_forward_clustered.glsl:2904-2913`]

Roughness encoding in the normal buffer packs dynamic/static information: values 0-0.498 indicate static objects, 0.502-1.0 indicate dynamic objects (the roughness value is mapped to half-range and flipped for dynamic). [SOURCE: `scene_forward_clustered.glsl:2907-2913`]

**Confidence:** high | verified-in-source

### Depth Buffer Format

Depth uses `DATA_FORMAT_D24_UNORM_S8_UINT` (preferred when storage not needed) or `DATA_FORMAT_D32_SFLOAT_S8_UINT` (when storage access required, e.g., Forward+). The selection logic tries D24 first for non-storage paths, D32 first for storage paths. [SOURCE: `render_scene_buffers_rd.cpp:732-743`]

Godot uses **Vulkan-style [0,1] depth range** with depth correction applied. The `set_depth_correction` function remaps from OpenGL-style [-1,1] to Vulkan [0,1]. Depth clears to `0.0f` throughout the codebase, which combined with the depth correction suggests **reverse-Z** is used (near=1.0, far=0.0, clear=0.0). [SOURCE: `render_forward_clustered.cpp:2097,2109` showing `0.0f` depth clear; `projection.cpp:787-807`]

**Assumption:** Reverse-Z is in use. Evidence: depth clears to 0.0 rather than 1.0, and `set_depth_correction` supports `p_reverse_z` parameter. Multiple call sites pass `true` for reverse_z. Would be falsified if depth test were configured for GREATER rather than LESS.

**Confidence:** high | verified-in-source

### Color Buffer Format

Default: `DATA_FORMAT_R16G16B16A16_SFLOAT` (RGBA16F). This is returned by `_render_buffers_get_preferred_color_format()` in `renderer_scene_render_rd.cpp:1128-1129`. On mobile, `A2B10G10R10_UNORM_PACK32` may be used (limited to 2.0 max value, which affects tonemapper white). [SOURCE]

### Velocity / Motion Vector Format

`DATA_FORMAT_R16G16_SFLOAT` (RG16F). [SOURCE: `render_scene_buffers_rd.cpp:767-769`]

### Specular Buffer Format

`DATA_FORMAT_R16G16B16A16_SFLOAT` (RGBA16F). Used for separate specular when SSS or SSR are active. [SOURCE: `render_forward_clustered.cpp:253-254`]

### GI Output Textures

Ambient and reflection GI textures are stored as named textures `"ambient"` and `"reflection"` in scope `"rbgi"`. Format is RGBA16F at internal resolution. [SOURCE: `gi.h:52-56`]

**Confidence:** high | verified-in-source

---

## Section D: Material / Shader System

### BRDF

**Distribution (D):** GGX (Trowbridge-Reitz). Implementation is `D_GGX(NoH, roughness, n, h)` using the optimized form `roughness / (dot(NxH,NxH) + a*a)` squared, divided by PI. Anisotropic variant `D_GGX_anisotropic` also available. [SOURCE: `scene_forward_lights_inc.glsl:16-40`]

**Geometry/Visibility (G/V):** Height-correlated Smith GGX from Earl Hammon Jr. (GDC 2017 "PBR Diffuse Lighting for GGX+Smith Microsurfaces"). Formula: `0.5 / mix(2*NdotL*NdotV, NdotL+NdotV, alpha)`. This is V_GGX (combined visibility term, not separate G). [SOURCE: `scene_forward_lights_inc.glsl:28-32`]

**Fresnel:** Schlick approximation `(1-u)^5`. F0 computed from metallic, specular, and albedo: `mix(0.16 * specular^2, albedo, metallic)`. f90 is clamped: `clamp(dot(f0, vec3(50.0 * 0.33)), metallic, 1.0)` following Filament's specular occlusion approach. [SOURCE: `scene_forward_lights_inc.glsl:49-60`, `scene_forward_clustered.glsl:2208-2223`]

**Multiscatter Correction:** Yes. A DFG LUT (128x128 RGBA16F) is precomputed via `integrate_dfg.glsl` using 1024 Hammersley samples per texel. The LUT stores (A, B, cloth_brdf) where A and B are the LDFG multiscattering terms from Filament. Energy compensation is computed as: `(1 + f0 * (1/envBRDF.y - 1))`. [SOURCE: `integrate_dfg.glsl:97-155`, `scene_forward_clustered.glsl:2216-2223`]

**Diffuse BRDF:** Default is Burley diffuse (Disney). Also available: Lambert, Lambert wrap, and Toon. Selected via shader defines (`DIFFUSE_BURLEY`, `DIFFUSE_LAMBERT_WRAP`, `DIFFUSE_TOON`). The Burley implementation uses `FD90_minus_1 = 2 * cLdotH^2 * roughness - 0.5`. [SOURCE: `scene_forward_lights_inc.glsl:203-213`]

**Clearcoat:** Supported via `LIGHT_CLEARCOAT_USED` define. Uses separate GGX with simplified visibility (`0.25 / (cLdotH^2 + 1e-4)`) and fixed F0 of 0.04. Note: currently non-energy-conserving (TODO comment in source). [SOURCE: `scene_forward_lights_inc.glsl:173-188`]

**Confidence:** high | verified-in-source

### Material Model

Parameters: albedo (RGB), metallic [0,1], roughness [0,1], specular [0,1], emission (RGB + energy), normal map, AO, anisotropy, anisotropy flow, clearcoat, clearcoat roughness, SSS strength, SSS transmittance, backlight, rim, rim tint. Material data is uploaded per-instance via `MATERIAL_UNIFORM_SET` (set=3).

**Confidence:** high | verified-in-source

### Shader Organization

Godot uses a **hybrid uber-shader + specialization** system. The main scene shader (`scene_forward_clustered.glsl`) is a large uber-shader with feature toggles via:

1. **Preprocessor defines** -- `NORMAL_USED`, `LIGHT_CLEARCOAT_USED`, `DIFFUSE_BURLEY`, etc., compiled as shader variants
2. **Specialization constants** -- `sc_directional_soft_shadow_samples()`, `sc_use_forward_gi()`, `sc_use_lightmap_bicubic_filter()`, etc., set per-frame via Vulkan specialization constants
3. **Uber-shader mode** -- when `UBERSHADER` is defined, cull mode is handled dynamically in fragment shader; used as fallback while specialized pipelines compile
4. **Shader groups** -- `SHADER_GROUP_BASE`, `SHADER_GROUP_ADVANCED` (SSS, lightmaps, motion vectors), `SHADER_GROUP_MULTIVIEW` -- groups are enabled on-demand to reduce variant count

The `ShaderSpecialization` struct packs bitfields into `packed_0/packed_1/packed_2` uint32s for pipeline cache hashing. [SOURCE: `scene_shader_forward_clustered.h:45-100`]

User materials inject code into the uber-shader via `#CODE : VERTEX`, `#CODE : FRAGMENT`, `#CODE : LIGHT` injection points. The `ShaderCompiler` (`shader_compiler.h`) translates Godot's shading language into GLSL, which is then compiled to SPIR-V via glslang. [SOURCE: `rendering_device.h:1011`]

### Shader Language and Compilation Pipeline

1. User writes in **Godot Shading Language** (similar to GLSL but with Godot-specific features)
2. `ShaderCompiler` translates to GLSL 450 with appropriate defines
3. GLSL is compiled to SPIR-V via `shader_compile_spirv_from_source()` (using glslang internally)
4. SPIR-V is compiled to backend-specific binary via `shader_compile_binary_from_spirv()`
5. Pre-compiled shader binaries can be cached via `RenderingShaderContainer`

**Confidence:** high | verified-in-source

---

## Section E: Lighting

### Direct Light Evaluation

All direct lighting is evaluated in the fragment shader of the forward color pass. The `light_compute()` function evaluates one light at a time, accumulating into `diffuse_light` and `specular_light` accumulators. Directional lights are processed in a fixed-size loop (up to 8), punctual lights are iterated from the cluster buffer. [SOURCE: `scene_forward_lights_inc.glsl:62-271`]

### Light Culling Method

**Clustered shading** with screen-space 32x32 pixel clusters. The `ClusterBuilderRD` rasterizes light proxy volumes (spheres for omni, cones for spot, boxes for decals/reflection probes) into a screen-space grid. Each cluster stores a bitmask per element type indicating which elements affect that cluster.

Process:
1. **Raster pass** (`cluster_render.glsl`) -- renders proxy geometry into cluster grid, writing element indices
2. **Store pass** (`cluster_store.glsl`) -- compacts the cluster data into bitmask representation in an SSBO

Element types: OMNI_LIGHT, SPOT_LIGHT, DECAL, REFLECTION_PROBE (4 types). The cluster offset is `cluster_type_size * type_index` per cluster. Subgroup operations (`subgroupBroadcastFirst`, `subgroupOr`, `subgroupMin`, `subgroupMax`) are used in the fragment shader to reduce divergence when iterating cluster elements. [SOURCE: `cluster_builder_rd.h:140-175`, `scene_forward_clustered.glsl:2040-2090`]

### Punctual vs Area Light Support

Only **punctual lights** (point/omni and spot) are supported as native light types. There is no built-in area light support. The `softshadow_angle` parameter on directional lights creates PCSS-like soft shadows but this is not the same as area light evaluation. [SOURCE: verified by absence of area light types in `light_data_inc.glsl` and `rendering_server.h`]

**Confidence:** high | verified-in-source

### Light Count Scalability

Maximum elements per cluster: 512 (default `max_cluster_elements`). This is shared across all types. The cluster uses bitmask representation where each uint32 holds 32 element flags, so `max_cluster_elements / 32` uint32s per type per cluster. Directional lights have a hard limit of 8 (fixed loop in shader).

Practical scalability: The forward+ approach handles hundreds of punctual lights well due to clustering. The main bottleneck shifts to shadow map rendering for shadow-casting lights. [SOURCE: `renderer_scene_render_rd.h:163`, `scene_forward_clustered.glsl:2274`]

**Confidence:** high | verified-in-source

---

## Section F: Shadows

### Technique

**Directional lights:** Cascaded Shadow Maps (CSM) with 2 or 4 splits (`LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS` / `LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS`). [SOURCE: `render_forward_clustered.cpp:2612-2630`]

**Omni lights:** Dual paraboloid shadow maps (default) or cubemap shadow maps (`LIGHT_OMNI_SHADOW_CUBE`). Cubemaps are rendered to an intermediate cubemap texture then copied to the shadow atlas. [SOURCE: `render_forward_clustered.cpp:2675-2700`]

**Spot lights:** Standard perspective shadow maps in the shadow atlas. [SOURCE: `render_forward_clustered.cpp:2700-2850`]

### Resolution and Atlas Management

**Directional shadow atlas:** Dedicated texture; each directional light gets a rect, subdivided for cascades. Atlas size configurable via project settings.

**Positional shadow atlas:** 2D texture divided into 4 quadrants, each with configurable subdivision. Resolution per shadow = `(atlas_size/2) / subdivision`. Key structure: `(quadrant << QUADRANT_SHIFT) | shadow_index`. [SOURCE: `render_forward_clustered.cpp:2644-2700`]

### Filtering

**PCF (Percentage Closer Filtering):** Default shadow filtering. Uses rotated Poisson disk sampling with Interleaved Gradient Noise (`quick_hash` based on `gl_FragCoord + taa_frame_count * 5.588238`). Sample count controlled by specialization constant `sc_soft_shadow_samples()` / `sc_directional_soft_shadow_samples()`. [SOURCE: `scene_forward_lights_inc.glsl:276-335`]

**PCSS (Percentage Closer Soft Shadows):** Implemented as `sample_directional_soft_shadow()`. Two-pass: (1) blocker search using `sc_directional_penumbra_shadow_samples()` samples, (2) PCF with penumbra-scaled kernel. Activated when `softshadow_angle > 0`. [SOURCE: `scene_forward_lights_inc.glsl:381-430`]

Quality levels: `RS::SHADOW_QUALITY_HARD` through `RS::SHADOW_QUALITY_ULTRA_SOFT`. Controls number of PCF/PCSS samples. [SOURCE: `renderer_scene_render_rd.h:133-147`]

### Bias Strategy

Per-cascade normal bias and depth bias applied in the fragment shader:
```glsl
m_var.xyz += light_dir * shadow_bias[cascade];
vec3 normal_bias = geo_normal * (1 - max(0, dot(light_dir, -geo_normal))) * shadow_normal_bias[cascade];
normal_bias -= light_dir * dot(light_dir, normal_bias);
m_var.xyz += normal_bias;
```

Shadow pancaking for directional lights: `shadow_pancake_size` parameter allows flattening shadow casters toward the light. [SOURCE: `scene_forward_clustered.glsl:2293-2299`, `render_forward_clustered.cpp:2606`]

### Temporal Shadow Stability

Shadow PCF disk rotation is jittered using TAA frame count (`taa_frame_count * 5.588238`), providing temporal variation that is resolved by TAA. Split blending uses `smoothstep` for cascade transitions. [SOURCE: `scene_forward_lights_inc.glsl:294,347`]

### Fallback Ladder

1. PCSS (soft shadows with blocker search) -- highest quality
2. PCF with multiple samples (SOFT/ULTRA_SOFT quality)
3. PCF with fewer samples (MEDIUM quality)
4. Single-sample hard shadows (HARD quality, `sc_soft_shadow_samples() == 0`)
5. No shadows (shadows disabled on light or globally)

**Confidence:** high | verified-in-source

---

## Section G: Diffuse Global Illumination

### Techniques Available

Godot offers three GI techniques, used exclusively (not simultaneously per object):

1. **SDFGI (Signed Distance Field Global Illumination)** -- Godot's proprietary real-time GI system. Uses cascaded 3D SDF volumes with octahedral lightprobe encoding. Dynamic, updates incrementally over multiple frames. [SOURCE: `gi.h:40-44`, `scene_forward_gi_inc.glsl:126-250`]

2. **VoxelGI** -- Voxel cone tracing in pre-baked or runtime-updated 3D textures. Uses 4 diffuse cones (45-degree aperture) and 1 specular cone. Up to 8 VoxelGI instances globally, 2 per object. [SOURCE: `scene_forward_gi_inc.glsl:1-109`]

3. **LightmapGI** -- Baked lightmaps stored as texture arrays. Supports SH (spherical harmonics) directional mode or flat lightmaps. Bicubic filtering option. Shadowmask support. [SOURCE: `scene_forward_clustered.glsl:1826-1869`]

### SDFGI Details

SDFGI uses up to 8 cascades (`SDFGI_MAX_CASCADES = 8`). For each cascade:
- Scene geometry is rendered into SDF + albedo/emission grids
- Light is injected directly into probes
- Probes are octahedral-encoded (configurable `SDFGI_OCT_SIZE`)
- Cascades are blended based on position (inner cascade preferred, outer used for blend regions)

GI integration in fragment shader:
1. Find innermost cascade containing the fragment
2. Call `sdfgi_process()` which trilinearly interpolates 8 surrounding probes using octahedral lookups
3. If near cascade boundary, blend with next cascade
4. If at outermost cascade boundary, blend with environment ambient

[SOURCE: `scene_forward_clustered.glsl:1872-1941`, `scene_forward_gi_inc.glsl:126-250`]

### VoxelGI Details

Voxel cone tracing with 4 diffuse cones at 45-degree aperture (`cone_angle_tan = 0.98269`) evenly distributed around the surface normal using a tangent-space basis. One specular cone uses `tan(roughness * 0.5 * PI * 0.99)` aperture. Ambient blending when `blend_ambient` is set. Two VoxelGI instances can affect one object, results are weight-blended. [SOURCE: `scene_forward_gi_inc.glsl:51-109`]

### Scene Constraints

- SDFGI: Requires environment node with SDFGI enabled; only affects objects with "Use SDFGI" flag
- VoxelGI: Requires VoxelGI nodes placed in scene; limited to 8 instances
- LightmapGI: Requires baked lightmaps; objects must have UV2; static only

### Integration Point

GI is integrated in two modes:
1. **Forward GI** (`sc_use_forward_gi()`): SDFGI and VoxelGI are evaluated directly in the fragment shader, per-fragment
2. **GI Buffer** mode: A separate compute pass (`gi.process_gi()`) writes ambient+reflection textures that are sampled in the fragment shader. Used when SSAO/SSIL affect GI or for performance.

[SOURCE: `scene_forward_clustered.glsl:1872-1977`, `render_forward_clustered.cpp:1576-1578`]

### Fallback Ladder

1. SDFGI (real-time, dynamic scenes)
2. VoxelGI (semi-dynamic, bounded volumes)
3. LightmapGI (static, highest quality for baked)
4. Environment ambient light (sky/constant)

Objects not covered by any GI system fall back to environment ambient + reflection probes.

**Confidence:** high | verified-in-source

---

## Section G.5: Specular Reflections

### SSR (Screen-Space Reflections)

Method: Hi-Z ray marching. The SSR system (`ss_effects.h:144-154`) performs:
1. Downsample color to half-res (if half_size enabled)
2. Build Hi-Z depth pyramid (`screen_space_reflection_hiz.glsl`)
3. Ray march in screen space using Hi-Z acceleration (`screen_space_reflection.glsl`)
4. Temporal resolve/filter (`screen_space_reflection_resolve.glsl`)

Quality/failure cases: SSR is clamped at roughness 0.7 with a fade starting at roughness 0.6: `smoothstep(0.0, 1.0, 1.0 - clamp((roughness - 0.6) / (0.7 - 0.6), 0.0, 1.0))`. Fails at screen edges, behind camera, high roughness, thin geometry. Reads the **previous frame** color buffer (not current), avoiding order dependency. [SOURCE: `scene_forward_clustered.glsl:2170-2200`, `ss_effects.h:154`]

### Reflection Probes

Placement: Manual `ReflectionProbe` nodes in scene. Rendered as cubemaps, stored in a reflection atlas. Box/sphere shapes with configurable extents.

Blending: Reflection probes are iterated per-fragment via the cluster. Accumulation uses alpha blending (`reflection_accum.a`), stopping when `reflection_accum.a >= 1.0`. Parallax correction is applied via box projection. [SOURCE: `scene_forward_clustered.glsl:2035-2109`]

### Hardware RT Reflections

Not present in Godot 4.6.2. No ray tracing reflection path was found in the examined sources.

**Confidence:** high | verified-in-source (negative claim verified by absence)

### Fallback Ladder

1. SSR (screen-space, dynamic, limited by roughness and screen coverage)
2. Reflection probes (local, baked or real-time cubemaps)
3. VoxelGI specular cone (if VoxelGI present)
4. SDFGI specular probe (if SDFGI present)
5. Sky radiance cubemap / IBL (global fallback)

The ladder is implemented as progressive override: SSR alpha-blends over the probe/GI result; probes accumulate over IBL; GI replaces ambient. [SOURCE: `scene_forward_clustered.glsl:2035-2200`]

**Confidence:** high | verified-in-source

---

## Section H: Ambient Occlusion

### Technique

**SSAO** -- Screen-Space Ambient Occlusion based on Intel's ASSAO (Adaptive Screen Space Ambient Occlusion). Uses deinterleaved rendering for cache efficiency.

Pipeline:
1. Depth downsample to linearized mip chain
2. SSAO compute in deinterleaved slices (`ssao.glsl`)
3. Importance map generation (`ssao_importance_map.glsl`) -- adaptive quality
4. Blur passes (`ssao_blur.glsl`)
5. Interleave reconstruction (`ssao_interleave.glsl`)

Quality levels: LOW, MEDIUM, HIGH, ULTRA with half-size option. Adaptive target threshold controls where extra samples are spent. [SOURCE: `ss_effects.h:119-142,166-179`]

### Integration Point

SSAO modifies ambient light in the fragment shader: `ambient_light *= ao`. It also affects direct lighting via `ao_light_affect`: `ao = mix(1.0, ao, ao_light_affect)` applied to diffuse and specular direct light. [SOURCE: `scene_forward_clustered.glsl:2030-2032, 2113, 2204-2205, 2936-2937`]

### SSIL (Screen-Space Indirect Lighting)

In addition to SSAO, Godot has **SSIL** which provides colored indirect bounce lighting. SSIL modifies ambient light:
```glsl
ambient_light *= 1.0 - ssil.a;
ambient_light += ssil.rgb * albedo.rgb;
```
SSIL reads the previous frame's color buffer to approximate one bounce of indirect illumination. [SOURCE: `scene_forward_clustered.glsl:2159-2167`]

### Fallback Ladder

1. SSAO + SSIL (both enabled)
2. SSAO only
3. Material AO maps only
4. No AO

**Confidence:** high | verified-in-source

---

## Section I: IBL / Environment Lighting

### Pre-filtered Environment Maps

Sky radiance is stored in an octahedral map format (not a cubemap) for efficient sampling. The sky system renders to cubemap faces, then converts to octahedral representation with mip-chain for roughness levels. Format: `R16G16B16A16_SFLOAT`. [SOURCE: `sky.h:71-96`]

The octahedral map is downsampled with roughness-weighted filtering (`octmap_roughness.glsl`). Optional half-res and quarter-res sky buffers are supported for custom sky shaders.

### Split-Sum Approximation

Yes, standard split-sum with DFG LUT. The DFG LUT is precomputed at init time via `integrate_dfg.glsl` (128x128, RGBA16F, 1024 importance samples per texel). Stores:
- R: Fc term (Schlick fresnel weight)
- G: G_Vis term (geometry-visibility integral)
- B: Cloth BRDF (Charlie distribution + Ashikhmin visibility)

Integration: `envBRDF = prefiltered_dfg(roughness, NdotV).xy` then:
```glsl
energy_compensation = get_energy_compensation(f0, envBRDF.y);
indirect_specular_light *= energy_compensation * ((f90 - f0) * envBRDF.x + f0 * envBRDF.y);
```
This provides multiscatter energy compensation following Filament's approach. [SOURCE: `integrate_dfg.glsl:97-155`, `scene_forward_clustered.glsl:2216-2223`]

### Diffuse Irradiance

Ambient light from the sky is sampled from the radiance octahedral map at the highest roughness LOD level using the surface normal direction. This is blended with constant ambient color based on `ambient_color_sky_mix`. [SOURCE: `scene_forward_clustered.glsl:1734-1753`]

### IBL + Dynamic GI Blending

When GI systems (SDFGI, VoxelGI, lightmaps) are active, they **replace** the ambient_light and indirect_specular_light values. The IBL serves as the fallback when no GI covers a fragment. For SDFGI, at the outermost cascade boundary, results blend back toward the environment ambient. Reflection probes similarly accumulate over the IBL specular, with un-covered portions falling through to the sky radiance. [SOURCE: `scene_forward_clustered.glsl:1920-1941, 2092-2108`]

**Confidence:** high | verified-in-source

---

## Section J: Temporal Infrastructure

### AA Methods Available

1. **TAA** -- Temporal Anti-Aliasing (custom implementation)
2. **FSR2** -- AMD FidelityFX Super Resolution 2 (temporal upscaling + AA)
3. **MetalFX Temporal** -- Apple's temporal upscaler (Metal only)
4. **FXAA** -- applied during tonemapping
5. **SMAA** -- Sub-pixel Morphological AA (post-tonemap)
6. **MSAA** -- hardware multisampling (2x, 4x, 8x)

These are NOT mutually exclusive in all cases: MSAA can combine with TAA/FSR2; FXAA/SMAA are post-process options applied after temporal.

### Jitter Pattern

Halton(2,3) sequence. Phase count is `8 * (target_width / render_width)^2` for FSR2, or 16 for TAA without upscaling. Jitter is applied as subpixel offset in NDC: `jitter = halton[frame % phase_count] / viewport_size`. [SOURCE: `renderer_scene_cull.cpp:2600-2613`, `renderer_viewport.cpp:255-266`]

### Motion Vector Generation

Per-pixel motion vectors are generated in the fragment shader by comparing current clip-space position with previous clip-space position:
```glsl
vec2 position_clip = (screen_position.xy / screen_position.w) - scene_data.taa_jitter;
vec2 prev_position_clip = (prev_screen_position.xy / prev_screen_position.w) - prev_data.taa_jitter;
motion_vector = prev_position_uv - position_uv;
```

For objects without per-object motion, a separate **motion vector store** pass (`motion_vectors_store.glsl`) generates camera-only motion vectors from depth reprojection. A split rendering strategy is used: objects with motion are separated into `RENDER_LIST_MOTION` and rendered with motion vector output enabled; static objects use the camera-derived motion vectors. [SOURCE: `scene_forward_clustered.glsl:2990-2998`, `render_forward_clustered.cpp:1808,2193-2217`]

### History Buffer Management

TAA maintains a history buffer (same format as color, at internal resolution). FSR2 maintains its own internal history through its context object. Previous frame velocity buffers are double-buffered for TAA disocclusion detection. [SOURCE: `taa.h:57`]

### Reprojection

TAA uses motion-vector-based reprojection to find the previous frame's color for each pixel. The `taa_resolve.glsl` shader reads current frame, history, depth, current and previous velocity, and outputs the resolved frame. Disocclusion threshold and variance are push constant parameters. [SOURCE: `taa.h:46-51`]

### Ghosting Mitigation

TAA: Disocclusion detection via velocity comparison + variance-based clamping (`disocclusion_threshold`, `variance_dynamic` parameters). FSR2 uses its own robust anti-ghosting with reactive mask support. [SOURCE: `taa.h:49-50`]

### Known Temporal Instability

- SSR reads previous frame, introducing one-frame latency for reflections
- SSIL similarly reads previous frame
- SDFGI converges over multiple frames; camera cuts cause visible convergence
- Volumetric fog uses temporal filtering; fast camera motion can cause ghosting in fog

### Systems Dependent on Temporal Accumulation

- SDFGI (multi-frame convergence required for clean probes)
- Shadow PCF disk rotation (requires TAA to resolve temporal jitter)
- FSR2 (fundamental requirement for upscaling quality)
- SSIL (reads previous frame for indirect bounce)
- SSR (reads previous frame for reflection source)

**Confidence:** high | verified-in-source

---

## Section K: Tonemapping and Post-Process

### Tonemapping Operators

Five options:
1. **Linear** -- no tonemapping, pass-through
2. **Reinhard** -- extended Reinhard with white point: `(W^2 * C + C^2) / (W^2 * C + W^2)`
3. **Filmic** -- Uncharted 2 style with exposure bias 2.0
4. **ACES** -- Fitted ACES (from TheRealMJP BakingLab), exposure bias 1.8, with RRT input and ODT output matrices
5. **AgX** -- Blender-compatible AgX implementation using Rec.709->Rec.2020->AgX inset matrix, allenwp tonemapping curve (custom sigmoid), then AgX outset->Rec.709 matrix

The allenwp curve (new in recent Godot versions) provides a Reinhard-like shoulder with a power-function toe and configurable contrast, designed to match Blender's AgX LUT behavior. [SOURCE: `tonemap.glsl:92-233`]

**Confidence:** high | verified-in-source

### Bloom Method

Gaussian glow with progressive downsampling. Up to 7 mip levels (matching `RS::MAX_GLOW_LEVELS`). Each level has configurable intensity. Two paths:

- **Compute path** (Forward+): Gaussian blur between mip levels of `RB_TEX_BLUR_1`, with HDR luminance cap and bloom threshold applied on first downsample. Auto-exposure luminance texture modulates threshold.
- **Raster path** (Mobile): Downsample chain then upsample chain with blending between levels.

Glow blend modes: ADD, SCREEN, SOFTLIGHT, REPLACE, MIX. Bicubic upscale option for glow sampling in tonemap. [SOURCE: `renderer_scene_render_rd.cpp:575-668`, `tonemap.glsl:271-350`]

### Auto-Exposure / Adaptation

Luminance reduction via compute shader mip-chain (`luminance_reduce.glsl`). Steps:
1. Compute log-luminance of each pixel
2. Progressive parallel reduction to 1x1 texture
3. Temporal adaptation: `lerp(prev, current, adjust_speed * dt)`
4. Clamped to [min_sensitivity, max_sensitivity] range

The 1x1 luminance buffer is read by glow threshold, tonemapping exposure, and FSR2 exposure inputs. [SOURCE: `renderer_scene_render_rd.cpp:549-573`, `luminance.h`]

### Color Grading Pipeline

1. Optional brightness/contrast/saturation (BCS) adjustment
2. Optional color correction via 3D LUT or 1D LUT texture
3. sRGB conversion (when not outputting HDR)
4. Debanding (8-bit or 10-bit dithering)

All applied in the tonemap shader. [SOURCE: `tonemap.glsl`, `renderer_scene_render_rd.cpp:741-756`]

### DOF

Bokeh DOF with two paths:
- **Compute path** (`bokeh_dof_compute`): Full bokeh simulation
- **Raster path** (`bokeh_dof_raster`): Fallback for platforms without storage image support

Uses blur textures at half resolution as intermediates. Driven by CameraAttributes resource (focal_length, focus_distance, aperture). [SOURCE: `renderer_scene_render_rd.cpp:498-547`]

### Motion Blur

Not found as a built-in post-process effect in the examined sources. Motion vectors are generated for TAA/FSR2 but no dedicated motion blur pass was identified.

**Confidence:** medium | verified-in-source (negative claim)

### Post-Process Ordering

1. DOF
2. Auto-exposure
3. Glow/bloom
4. Tonemapping (includes FXAA, debanding, color correction, sRGB)
5. SMAA (optional, after tonemap)
6. Spatial upscaling (FSR1/MetalFX Spatial)

[SOURCE: `renderer_scene_render_rd.cpp:453-884` shows this exact ordering]

**Confidence:** high | verified-in-source

---

## Section L: Geometry Pipeline and Visibility

### Mesh Representation and Submission

Meshes are stored as vertex buffers + index buffers via `MeshStorage`. Vertex attributes are compressed: position + tangent angle packed into `vec4`, normal/axis + tangent packed into `vec4`. Skinning uses bone indices (`uvec4`) and weights (`vec4`). The vertex layout uses locations 0-13 with conditional compilation (`NORMAL_USED`, `COLOR_USED`, etc.). [SOURCE: `scene_forward_clustered.glsl:24-78`]

Draw calls use indexed drawing (`draw_indexed`) with pipeline + uniform set binding per material change. Instance data is uploaded to an SSBO with per-instance transforms, flags, GI offsets, lightmap UV scales, and layer masks. [SOURCE: `render_forward_clustered.h:74-75` (INSTANCE_DATA_BUFFER_MIN_SIZE)]

### Instancing Strategy

GPU instancing is supported through the instance data buffer. Each draw call can process multiple instances sharing the same mesh/material. The instance index is passed via a push constant or vertex attribute. Multimesh and particle instances use the same path. [SOURCE: inferred from instance data SSBO structure]

### LOD System

Distance-based LOD with `lod_distance_multiplier` and `screen_mesh_lod_threshold`. The mesh LOD level is selected based on screen-space projected size. Each mesh surface can have multiple LOD levels with different triangle counts. The `lod_bias` per-instance allows artists to tune LOD transitions. [SOURCE: `renderer_scene_cull.h:414,1080`]

### Culling

1. **Frustum culling** -- AABB-frustum intersection test, CPU-side, per-instance. Uses `instance_aabbs[i].in_frustum(frustum)`. [SOURCE: `renderer_scene_cull.cpp:2838`]

2. **Software occlusion culling** -- Optional `RendererSceneOcclusionCull` with an HZ buffer implementation. Uses `is_occluded(bounds, cam_origin, inv_cam_transform, projection, z_near, is_orthogonal, timeout)`. Occluder meshes are manually designated. [SOURCE: `renderer_scene_cull.cpp:2842`]

3. **Layer mask culling** -- `visible_layers & instance_layer_mask`. [SOURCE: `renderer_scene_cull.cpp:2837`]

4. **Visibility range culling** -- distance-based visibility with fade in/out ranges. [SOURCE: `renderer_scene_cull.cpp:2839`]

No GPU-driven culling (compute-based), no HZB-based GPU occlusion culling, no meshlet visibility was found.

### Scene Representation

Instances are stored in flat arrays: `instance_data[]`, `instance_aabbs[]`, `instance_visibility[]`. Culling iterates linearly over all instances (parallelized across threads). No spatial acceleration structure (BVH, octree) is used for the main scene cull -- the linear iteration relies on the relatively small instance count typical in game scenes.

**Assumption:** No spatial acceleration for scene cull. Evidence: `_scene_cull` iterates `p_from` to `p_to` linearly over `instance_data`. Would be falsified by finding a BVH query in the cull path.

### RT Acceleration Structures

Not found. Godot 4.6.2 does not appear to build or use hardware ray tracing acceleration structures (BVH/BLAS/TLAS) in the examined sources.

**Confidence:** high | verified-in-source

---

## Section M: Stressed Scene Categories

### Foliage

Foliage relies on alpha-test (`ALPHA_SCISSOR_USED`) which forces the depth pre-pass to run the fragment shader for these objects. No specialized foliage rendering path. Alpha-to-coverage is available via MSAA. Transparent foliage falls into the alpha-sorted transparent pass with standard sorting issues. Wind animation via custom shaders.

**Artifacts:** Alpha-test aliasing at leaf edges (mitigated by TAA/MSAA); sorting issues for overlapping transparent foliage.

### Translucency / Transparency

Back-to-front sorted by depth and priority (`sort_by_reverse_depth_and_priority`). Single color pass without separate specular or motion vectors for transparent objects (flags explicitly strip these). No OIT (order-independent transparency) system.

**Artifacts:** Sorting failures with interpenetrating transparent objects; no per-pixel sorting.

### Particles / Volumetrics

GPU particles via compute shaders (`particles.glsl`, `particles_copy.glsl`). Rendered as geometry in the appropriate pass (opaque or transparent). Volumetric fog uses froxel-based compute passes with temporal filtering.

**Artifacts:** Particle sorting is per-emitter, not global; volumetric fog can ghost under fast motion.

### Decals

Projected decals iterated per-fragment via cluster buffer (same as lights). Support albedo, emission, normal, ORM textures. Decal filter quality is configurable (linear, linear_mipmaps, nearest). Decals render into the forward pass inline.

**Artifacts:** Decal stretching on surfaces nearly parallel to projection; maximum decal count per cluster.

### Emissives

Emission is added to the final color in the fragment shader: `emission + ambient_light + diffuse_light + specular_light`. Emissive objects contribute to glow/bloom via HDR values. SDFGI captures emission for indirect lighting via voxelization.

### Skinned Meshes

Skinning via compute shader (`skeleton.glsl`) that transforms vertices before the render passes. Skinned meshes participate normally in all passes including depth pre-pass and shadow maps.

### Terrain / Large Scenes

No built-in terrain system. Large scenes rely on the LOD system and manual occlusion culling setup. SDFGI cascades scale with camera position. The linear scene cull may become a bottleneck with very high instance counts.

### Nighttime / High-Contrast

Auto-exposure handles adaptation. Low-light scenes stress GI quality (SDFGI convergence becomes more visible). High-contrast scenes stress tonemapping (AgX handles this best). Shadow bias becomes more noticeable in directional light scenes with extreme light angles.

**Confidence:** medium | mixed verified-in-source and inferred

---

## Section N: Failure Modes and Artifact Prevention

### Shimmer / Specular Aliasing

**Mitigation:** Screen-space roughness limiter (`screen_space_roughness_limiter`). Increases roughness based on geometric derivatives to prevent specular aliasing on thin geometry. Amount and limit are configurable. TAA temporal accumulation also helps. Best-fit normal encoding reduces normal quantization artifacts.

**Failure conditions:** Very thin geometry at distance without roughness limiter; disabled TAA.

[SOURCE: `renderer_scene_render_rd.h:154-156`, `roughness_limiter.glsl`]

### Ghosting

**Mitigation:** TAA uses disocclusion detection + variance clamping. FSR2 has reactive mask support. SSIL/SSR use previous frame which inherently introduces one-frame lag.

**Failure conditions:** Fast camera rotation with TAA; large disoccluded areas; transparent objects with TAA.

### Shadow Acne / Peter-Panning / Light Leaking

**Mitigation:** Per-cascade depth bias + normal bias. Normal bias is view-dependent (stronger for surfaces facing away from light). Shadow pancaking reduces depth range issues.

**Failure conditions:** Thin geometry (bias too large = peter-panning, too small = acne). Self-shadowing on curved surfaces at cascade transitions.

### LOD Pop

**Mitigation:** `screen_mesh_lod_threshold` provides hysteresis. Visibility range fade_margin provides distance-based crossfade for visibility groups.

**Failure conditions:** Abrupt LOD transitions without crossfade (no built-in dithered LOD transition in default pipeline).

### Transparency Sorting Failures

**Mitigation:** Depth + priority sorting. Artists can set material render priority.

**Failure conditions:** Intersecting transparent objects; large transparent surfaces that span multiple sort buckets.

### Temporal Instability Under Fast Motion / Disocclusion

**Mitigation:** TAA disocclusion threshold; FSR2 handles this internally; jittered shadow sampling resolved by TAA.

**Failure conditions:** Camera teleportation (no reset mechanism in base TAA -- FSR2 has `reset_accumulation` but it's noted as "FIXME: engine does not provide a way to reset"). SDFGI requires multiple frames to reconverge after camera cuts.

[SOURCE: `render_forward_clustered.cpp:2457` (reset_accumulation FIXME)]

### Engine-Specific Known Issues

- SSS not supported with transparent backgrounds [SOURCE: `render_forward_clustered.cpp:1930-1933`]
- SSR not supported with transparent backgrounds [SOURCE: `render_forward_clustered.cpp:1848-1852`]
- DOF not supported with transparent backgrounds [SOURCE: `renderer_scene_render_rd.cpp:493-496`]
- Clearcoat is non-energy-conserving (TODO in source) [SOURCE: `scene_forward_lights_inc.glsl:187`]

**Confidence:** high | verified-in-source

---

## Section O: Cost Models

### Depth Pre-Pass

- **GPU cost:** Vertex processing * opaque draw count. Minimal fragment cost (depth-only) unless normal/roughness output is needed
- **CPU cost:** Draw call submission; mitigated by sorting
- **Memory:** Depth buffer + optional normal/roughness + optional VoxelGI buffers
- **Scales with:** Vertex count, overdraw (minimal), number of alpha-test materials
- **Quality cliff:** Enabling normal+roughness output doubles fragment cost for pre-pass

### Clustered Light Culling

- **GPU cost:** Proxy geometry rasterization + store pass (compute)
- **CPU cost:** Per-light transform computation, element data upload
- **Memory:** Cluster SSBO size = clusters_x * clusters_y * depth_slices * 4_types * (max_elements/32) * 4_bytes
- **Scales well with:** Many small lights (only tested in occupied clusters)
- **Scales poorly with:** Very large lights (touch many clusters), max element limit exceeded

### SSAO/SSIL

- **GPU cost:** Dominated by texture fetches in deinterleaved passes
- **Memory:** Multiple intermediate buffers at half/full resolution
- **Scales with:** Resolution, quality setting
- **Quality cliff:** Dropping from ULTRA to LOW reduces samples dramatically; half-size introduces haloed artifacts

### SDFGI

- **GPU cost:** SDF voxelization (per-cascade updates), probe light injection, probe integration
- **CPU cost:** Cascade management, geometry re-voxelization scheduling
- **Memory:** 3D textures per cascade (SDF + lightprobes + albedo/emission)
- **Scales well with:** Dynamic scenes (incremental updates)
- **Scales poorly with:** Very large worlds (cascade coverage limited), many cascades
- **Hidden prerequisite:** Requires several frames to converge; camera cuts degrade quality temporarily

### Shadow Maps

- **GPU cost:** Geometry re-rendering per shadow (cascade/face/light)
- **CPU cost:** Per-light culling, draw call submission
- **Memory:** Shadow atlas size (shared for positional), directional atlas
- **Scales poorly with:** Many shadow-casting lights (linear cost), high shadow resolution

### Forward Color Pass

- **GPU cost:** fragment_count * (per_light_cost * avg_lights_per_cluster + GI_cost + shadow_samples)
- **CPU cost:** Draw call submission, uniform set binding
- **Memory:** Color buffer + specular + velocity
- **Cost driver:** Overdraw (no depth pre-pass deferred rejection in forward), cluster light density
- **Quality cliff:** Disabling depth pre-pass removes early-Z benefit for overlapping geometry

**Confidence:** medium | partially inferred from architecture

---

## Section P: Image Quality -- Realism Drivers

### Geometry Density / LOD / Silhouette Quality

Godot relies on mesh LOD with screen-size thresholds. No meshlet or nanite-style system. Silhouette quality is limited by the static LOD mesh and alpha-test for foliage. TAA helps smooth LOD transitions but there is no cross-fade mechanism. For most games, geometry is not the limiting factor.

### Material Fidelity

Strong PBR foundation: GGX + Smith + Schlick with multiscatter energy compensation via DFG LUT. Clearcoat (non-energy-conserving), anisotropy, SSS (with skin profile), translucency, and backlight. Matches the Filament material model in many respects. Material fidelity is one of Godot's strengths for its weight class.

### Direct Lighting Quality

Good. Per-fragment forward evaluation with correct BRDF. Clustered shading handles hundreds of lights. PCSS soft shadows are available. Main limitation: no area lights.

### Shadow Realism

CSM with PCSS provides contact-hardening soft shadows for directional lights. PCF for punctual. Quality is good at default settings but atlas-limited for many punctual shadow casters. Temporal jitter + TAA reduces shadow aliasing.

### Indirect Lighting Contribution

The most differentiated feature. SDFGI provides real-time dynamic GI that is rare in open-source engines. VoxelGI provides cone-traced GI for bounded areas. Lightmaps provide baked quality. SSIL adds screen-space indirect bounce. The layered GI system is the biggest contributor to visual quality in properly configured scenes.

### Atmospheric Effects

Volumetric fog with temporal filtering provides good atmosphere. Sky system supports procedural and panoramic skies. No volumetric clouds system was found in the examined sources.

### Post / Exposure / Tonemapping

Five tonemapper options including the modern AgX. Auto-exposure with temporal adaptation. Glow with multi-level blending. DOF with bokeh. The post-processing stack is comprehensive.

### Temporal Stability

Good when TAA or FSR2 is active. Shadow jittering requires TAA to look clean. SDFGI needs multiple frames to converge. Overall stability is adequate but not exceptional -- fast motion can reveal temporal artifacts in SS effects.

### Scene Composition Dependencies

Quality is highly dependent on scene setup: SDFGI needs correct cascade configuration, reflection probes need manual placement, VoxelGI nodes need correct bounds. The fallback chain means scenes without any GI setup fall back to flat ambient.

### Top 3-5 Systems Carrying Most Perceptual Realism

1. **SDFGI / VoxelGI** -- dynamic GI transforms the look from flat-lit to believable
2. **PBR material system** -- correct BRDF with multiscatter compensation
3. **Volumetric fog** -- atmospheric depth and mood
4. **Shadow system (CSM + PCSS)** -- contact-hardening shadows ground objects in the scene
5. **Post-processing stack (glow + tonemapping + auto-exposure)** -- ties the image together

### Single Biggest Visual Strength

**Real-time dynamic GI (SDFGI)** -- few engines in this accessibility tier offer real-time GI that works without baking. It makes a dramatic difference in indoor and semi-outdoor scenes.

### Most Visible Weakness

**No area lights and limited reflection fidelity** -- specular reflections rely on SSR (previous frame, roughness-limited) + reflection probes (manual placement, parallax-corrected boxes). Highly reflective environments with complex geometry reveal the limitations quickly. Combined with non-energy-conserving clearcoat and the lack of hardware RT reflections, high-fidelity mirror-like scenes are not achievable.

**Confidence:** high | synthesized from all preceding sections

---

## Section Q: Unresolved Questions and Assumptions

### Unresolved Questions

1. **Reverse-Z confirmation:** Depth clears to 0.0 and `set_depth_correction` supports reverse_z, but the exact depth comparison function (GREATER vs LESS) was not traced in the pipeline creation code. Highly likely reverse-Z but not 100% confirmed.

2. **Cluster depth slices:** The number of depth slices in the cluster grid was not found in the examined code. The cluster_size is 32 pixels in screen space, but the Z-subdivision scheme (linear vs logarithmic) was not traced.

3. **SDFGI internal resolution:** The exact voxel resolution per cascade and the probe density per cascade were not fully traced from the examined source.

4. **Shader compilation threading:** Whether shader compilation is async with uber-shader fallback during compilation was observed in structure (`UBERSHADER` flag, shader groups) but the async pipeline creation was not fully traced.

### Contradictions Found

None identified between source code and examined documentation.

### Assumptions Made

1. **Reverse-Z:** Assumed based on 0.0 depth clear and `set_depth_correction(true)` calls. Would be falsified by finding `VK_COMPARE_OP_LESS` in depth pipeline creation.

2. **No GPU-driven culling:** Assumed based on absence of compute-based culling shaders. Would be falsified by finding a visibility buffer or HZB-based GPU cull pass.

3. **No area lights:** Assumed based on absence of area light types in light data structures. Would be falsified by finding area light evaluation in shader code.

### Confidence Gaps

- Fog volume shader details (not fully read)
- SDFGI voxelization pipeline details (preprocess shaders not fully read)
- Exact thread parallelism in scene cull
- Shader compilation latency characteristics

---

## Section R: Debuggability / Observability

### Built-in Debug Views

Godot provides extensive debug draw modes (controlled via `RS::ViewportDebugDraw`):

- `VIEWPORT_DEBUG_DRAW_WIREFRAME` -- wireframe overlay
- `VIEWPORT_DEBUG_DRAW_OVERDRAW` -- overdraw visualization (black background)
- `VIEWPORT_DEBUG_DRAW_UNSHADED` -- no lighting
- `VIEWPORT_DEBUG_DRAW_NORMAL_BUFFER` -- normal buffer visualization
- `VIEWPORT_DEBUG_DRAW_SSAO` -- SSAO buffer only
- `VIEWPORT_DEBUG_DRAW_SSIL` -- SSIL buffer only
- `VIEWPORT_DEBUG_DRAW_GI_BUFFER` -- GI ambient + reflection
- `VIEWPORT_DEBUG_DRAW_VOXEL_GI_ALBEDO/LIGHTING/EMISSION` -- VoxelGI internals
- `VIEWPORT_DEBUG_DRAW_SDFGI` -- SDFGI cascade debug
- `VIEWPORT_DEBUG_DRAW_SDFGI_PROBES` -- SDFGI probe visualization
- `VIEWPORT_DEBUG_DRAW_MOTION_VECTORS` -- motion vector visualization
- `VIEWPORT_DEBUG_DRAW_CLUSTER_OMNI_LIGHTS/SPOT_LIGHTS/DECALS/REFLECTION_PROBES` -- cluster debug

[SOURCE: `render_forward_clustered.cpp:2536-2567`, `renderer_scene_render_rd.h:129`]

### RenderDoc Markers / GPU Debug Regions

Yes. Godot uses `RD::get_singleton()->draw_command_begin_label()` / `draw_command_end_label()` extensively throughout the rendering pipeline. These map to Vulkan debug labels (`VK_EXT_debug_utils`) which appear in RenderDoc, Nsight, and other GPU profilers. `RENDER_TIMESTAMP` macros also generate GPU timestamps for profiling. [SOURCE: `render_forward_clustered.cpp` -- over 40 label/timestamp markers observed]

### Pass Visualization / Frame Graph Inspection

No built-in frame graph visualization tool. The pipeline is inspectable through RenderDoc captures using the debug labels. The Godot editor provides a "Monitors" panel with basic rendering statistics (draw calls, vertices, etc.).

**Confidence:** high | verified-in-source

---

## Section S: Narrative Insights

### What is Unique About This Renderer

The most distinctive aspect of Godot's Forward+ renderer is how it achieves a **remarkably complete feature set within a fundamentally simple architecture**. There is no G-buffer, no render graph, no compute-based visibility, no meshlets, no hardware ray tracing -- yet it delivers SDFGI (a novel real-time GI system), volumetric fog, PCSS shadows, temporal upscaling, and a full PBR material model with multiscatter compensation.

SDFGI itself is notable. It is Juan Linietsky's original design -- a cascaded SDF volume system that provides both diffuse and specular indirect lighting in real time, with incremental updates. While not as accurate as path-traced GI or Lumen's hybrid approach, it works out-of-the-box without baking, which is transformative for the open-source game engine tier. The fact that it integrates into a forward renderer (rather than requiring deferred passes for GI application) is architecturally clean.

### Design Decisions That Only Make Sense With Full Pipeline Context

The **optional normal+roughness output in the depth pre-pass** is a key architectural compromise. In a true deferred renderer, this data would always be available. In Godot's forward renderer, it's only generated when SSAO, SSIL, SSR, SDFGI, or VoxelGI are enabled. This means the depth pre-pass has three modes (`DEPTH`, `DEPTH_NORMAL_ROUGHNESS`, `DEPTH_NORMAL_ROUGHNESS_VOXEL_GI`) and the framebuffer layout changes dynamically. This avoids paying for data export when screen-space effects are disabled, but makes the pipeline configuration combinatorially complex.

The **separate motion vector pass** for upscaling is another telling decision. Rather than always writing motion vectors in the main color pass, Godot separates moving objects into `RENDER_LIST_MOTION` and renders them again after the main opaque pass with motion vector output enabled. This means static objects get camera-only motion vectors (generated cheaply from depth reprojection), while only objects with per-vertex motion pay the cost of motion vector output. This is more efficient but means the main opaque pass does NOT write motion vectors at all when using temporal upscaling, requiring the separate pass.

### Deliberately Accepted Tradeoffs

1. **Forward over deferred:** The choice to stay forward means per-fragment lighting cost scales with visible lights per cluster, but avoids G-buffer bandwidth and the transparency problem of deferred rendering. For Godot's target audience (broad game types, not just AAA first-person), this is a sensible default.

2. **CPU scene cull without acceleration structure:** The linear iteration over all instances in `_scene_cull` would be a bottleneck in engines targeting millions of instances. But for Godot's typical scene complexity (hundreds to low thousands of instances), it works fine and avoids the complexity of maintaining a BVH.

3. **Uber-shader with specialization fallback:** The shader system compiles specialized pipelines on demand while falling back to an uber-shader. This means first-time material encounters may use a more expensive shader path until the specialized variant is ready. The tradeoff is faster iteration during development vs. potential stutter on first encounter.

4. **Previous-frame SSR/SSIL:** Reading from the previous frame introduces one-frame latency but completely avoids the chicken-and-egg problem of needing the current frame's color to compute reflections that appear in the current frame. This is standard practice but worth noting because it means reflections on fast-moving objects always lag by one frame.

5. **No built-in motion blur:** Despite generating motion vectors for TAA/FSR2, there is no motion blur post-effect. This may be intentional -- motion blur is divisive among game audiences, and FSR2's temporal accumulation provides some natural motion softening.

### What Would You Tell Someone

If you are evaluating Godot 4.6.2's renderer, the most important thing to understand is that **SDFGI is the standout capability but requires proper setup**. Without it (or VoxelGI/lightmaps), scenes look flat and reliant on screen-space effects. With it, the visual improvement is dramatic. The renderer's quality ceiling is surprisingly high for an open-source engine, but the floor (unconfigured scenes) is also quite low.

The Forward+ architecture means there is **no G-buffer to exploit for screen-space effects** -- the normal+roughness data is generated specifically for them and only when needed. This makes the renderer efficient when these effects are off but means you cannot trivially add new screen-space effects that need arbitrary material parameters.

The shader system is permutation-based with specialization constants, not a node-graph-compiled system. User shader code is injected into the uber-shader at fixed points (`VERTEX`, `FRAGMENT`, `LIGHT`). This makes the shader authoring model simpler than node-based systems but limits the kinds of architectural changes users can make to the rendering pipeline.

Finally, the rendering pipeline is **imperative, not declarative**. There is no render graph for pass scheduling -- passes are hardcoded in `_render_scene` and `_render_buffers_post_process_and_tonemap`. Adding new passes requires modifying C++ source code and understanding the implicit barrier system. The `RenderingDeviceGraph` handles barriers automatically, but the pass ordering itself is manual. Compositor Effects provide hook points for user compute/draw passes at specific stages, but this is not a general render graph.

---

*End of report.*
