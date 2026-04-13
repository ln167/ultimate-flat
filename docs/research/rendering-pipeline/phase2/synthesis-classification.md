# Rendering Technique Classification -- Phase 2 Synthesis

```
Phase:            2 -- Synthesis Classification
Input:            Phase 1 deep-dive reports for Godot 4.6.2, Filament v1.70.2, Unreal 5.7, O3DE 25.10.2, Unity HDRP 6.3 LTS
Glossary:         docs/research/rendering-pipeline/glossary.md (all terms normalized)
Date:             2026-04-02
Target:           High-end visceral realism at RTS/isometric distance
```

---

## How to Read This Document

Each technique is classified into one of six categories:

| Category | Meaning |
|----------|---------|
| **Essential** | All or most engines use it. Quality suffers visibly without it. |
| **Common** | Most engines have it, but some achieve good results without it. |
| **Optional** | Available in some engines; nice-to-have but not required for baseline quality. |
| **Engine-specific** | Only one engine does it this way. Deliberate divergence. |
| **Emerging** | Newer technique, not yet widely adopted, but promising. |
| **Infrastructure** | Not a visible rendering technique but a prerequisite for visible results. |

Engine abbreviations: **G** = Godot 4.6.2, **F** = Filament v1.70.2, **U** = Unreal 5.7, **O** = O3DE 25.10.2, **H** = Unity HDRP 6.3 LTS.

"Target-specific importance" refers to HIGH-END VISCERAL REALISM AT RTS DISTANCE specifically -- rock quarrying, hundreds of workers, geological materials, Kenshi+Factorio camera.

---

## 1. Pipeline Infrastructure

### 1.1 Render Graph / Frame Graph

| Field | Content |
|-------|---------|
| Technique name | Render Graph / Frame Graph |
| Category | **Essential** |
| Engines that use it | F [SOURCE: FrameGraph, transient, rebuilt per frame], U [SOURCE: RDG, deferred-execution DAG], O [SOURCE: RPI Pass System + RHI FrameGraph], H [SOURCE: SRP Render Graph]. G has RenderingDeviceGraph but it is barrier-only, not declarative. |
| General realism importance | Low -- not directly visible, but enables efficient pass scheduling |
| Target-specific importance | Medium -- enables efficient resource management for many simultaneous passes needed in dense scenes |
| Prerequisites | GPU API with explicit synchronization (Vulkan, D3D12, Metal) |
| Hidden dependencies | Requires all pass code to declare resource usage upfront; retrofit is expensive |
| Cost characteristics | CPU: compile-time graph analysis per frame. GPU: enables memory aliasing that reduces VRAM. Consensus: small CPU overhead, large GPU memory win. |
| Quality cliff | N/A -- infrastructure, not visual |
| Confidence | High |
| Confidence rationale | 4/5 engines have declarative graph (F, U, O, H). G has imperative barrier system. All source-verified. |

### 1.2 Depth Pre-Pass

| Field | Content |
|-------|---------|
| Technique name | Depth Pre-Pass |
| Category | **Essential** |
| Engines that use it | G [SOURCE: optional DEPTH/DEPTH_NORMAL_ROUGHNESS modes], F [SOURCE: Structure Pass at 0.5x res], U [SOURCE: Non-Nanite PrePass + Nanite VisBuffer depth], O [SOURCE: DepthPrePass parent with DepthMSAA -> resolve -> linear], H [SOURCE: Prepass writes depth + normal + motion vectors] |
| General realism importance | Medium -- enables early-Z rejection and feeds screen-space effects |
| Target-specific importance | High -- screen-space effects (SSAO, SSR) depend on this; dense geometry benefits from early-Z |
| Prerequisites | None (first geometry pass in pipeline) |
| Hidden dependencies | Alpha-tested materials (foliage) force fragment shader execution in prepass, negating early-Z benefit |
| Cost characteristics | GPU: vertex-dominated, fragment-light unless normals exported. All engines agree. |
| Quality cliff | Disabling normal/roughness output in prepass degrades all downstream SS effects |
| Confidence | High |
| Confidence rationale | 5/5 engines have depth pre-pass. All source-verified. |

### 1.3 Pass Ordering / Configuration

| Field | Content |
|-------|---------|
| Technique name | Pipeline Configuration |
| Category | **Infrastructure** |
| Engines that use it | G [SOURCE: hardcoded C++], F [SOURCE: C++ with runtime feature checks], U [SOURCE: CVARs + Scalability Groups], O [SOURCE: JSON .pass files], H [SOURCE: HDRP Asset + Volume Framework] |
| General realism importance | Low -- not directly visible |
| Target-specific importance | Medium -- data-driven pipeline config (O, H style) enables quality scaling without code changes |
| Prerequisites | Render graph or equivalent pass management |
| Hidden dependencies | Data-driven approaches (O's JSON, H's Volume Framework) require tooling investment |
| Cost characteristics | CPU only. O and H trade disk I/O for runtime flexibility. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

---

## 2. Geometry and Visibility

### 2.1 CPU Frustum Culling

| Field | Content |
|-------|---------|
| Technique name | CPU Culling (frustum) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: linear AABB iteration], F [SOURCE: SIMD batch of 8 AABBs], U [SOURCE: coarse frustum feed to GPU], O [SOURCE: octree-based IVisibilitySystem], H [SOURCE: frustum + LOD selection] |
| General realism importance | Low -- not visible, but without it GPU is overwhelmed |
| Target-specific importance | High -- RTS camera sees large world area; efficient culling prevents CPU bottleneck with many objects |
| Prerequisites | AABB or bounding volume per object |
| Hidden dependencies | Spatial acceleration (octree, BVH) needed at scale; G and F use brute-force linear iteration |
| Cost characteristics | CPU: O(n) per instance (G, F) or O(log n) with spatial tree (O). GPU: zero. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 2.2 GPU Culling (Occlusion)

| Field | Content |
|-------|---------|
| Technique name | GPU Culling (HZB-based or compute) |
| Category | **Common** |
| Engines that use it | U [SOURCE: Nanite two-pass HZB occlusion culling], H [SOURCE: GPU Resident Drawer with GPU Occlusion Culling, two-phase current+previous depth]. G: CPU software occlusion only. F: none. O: CPU masked occlusion only. |
| General realism importance | Medium -- reduces overdraw and GPU waste |
| Target-specific importance | Very high -- RTS scenes have massive overdraw from dense object placement (128 workers, buildings, terrain). GPU occlusion culling is critical. |
| Prerequisites | Hierarchical Z-Buffer (HZB) or equivalent depth pyramid; previous-frame depth |
| Hidden dependencies | Requires one frame of latency (uses previous-frame depth), causing one-frame visibility lag for fast-appearing objects |
| Cost characteristics | GPU: compute dispatch for culling + HZB build. Consensus: pays for itself in complex scenes. U: near-zero for static scenes due to caching. |
| Quality cliff | Scenes with minimal occlusion may see overhead without benefit (H warns about this explicitly) |
| Confidence | High |
| Confidence rationale | 2/5 engines (U, H) have GPU occlusion culling. Both source-verified. Clear evidence that remaining 3 lack it. |

### 2.3 Hierarchical Z-Buffer (HZB) / Depth Pyramid

| Field | Content |
|-------|---------|
| Technique name | Hierarchical Z-Buffer (HZB) |
| Category | **Infrastructure** |
| Engines that use it | U [SOURCE: R32_FLOAT mipchain, max-reduction, built twice per frame], H [SOURCE: Depth Pyramid mip chain from primary depth]. G: none. F: none. O: none. |
| General realism importance | Low -- invisible |
| Target-specific importance | Very high -- prerequisite for GPU occlusion culling, SSR hierarchical ray march, and efficient screen-space traces |
| Prerequisites | Depth buffer from prepass |
| Hidden dependencies | Must be rebuilt after each rasterization pass that adds new geometry (U rebuilds twice) |
| Cost characteristics | GPU: single compute dispatch per build, cheap. Memory: one mipchain of depth. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 2/5 engines (U, H). Both source-verified. Absence in G, F, O verified by systematic search. |

### 2.4 Distance-Based LOD

| Field | Content |
|-------|---------|
| Technique name | LOD System (distance/screen-size based) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: screen-size threshold, lod_bias], F [SOURCE: FView::updatePrimitivesLod], U [SOURCE: Non-Nanite screen-size LOD], O [SOURCE: Default/Screen Coverage/Override strategies], H [SOURCE: LOD Group + crossfade] |
| General realism importance | High -- prevents distant geometry from dominating GPU budget |
| Target-specific importance | Very high -- RTS camera views objects at many distances simultaneously; LOD is essential to maintain frame budget |
| Prerequisites | Multiple mesh LOD levels authored or auto-generated |
| Hidden dependencies | LOD transitions cause pop artifacts; dithered crossfade (H) or temporal smoothing needed |
| Cost characteristics | CPU: per-object distance check, trivial. No GPU cost. |
| Quality cliff | Aggressive LOD settings cause visible popping; insufficient LOD levels cause jarring transitions |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 2.5 Virtual Geometry (Nanite-style)

| Field | Content |
|-------|---------|
| Technique name | Virtual Geometry (cluster DAG, GPU-driven LOD) |
| Category | **Engine-specific** (Unreal) |
| Engines that use it | U [SOURCE: Nanite -- 128 tri/cluster, GPU BVH traversal, software + hardware rasterization, visibility buffer]. No other engine has this. |
| General realism importance | Very high for dense geometric scenes |
| Target-specific importance | Very high -- rock quarrying with fracture debris, geological terrain detail, hundreds of objects. Eliminates manual LOD authoring entirely. This is the single most relevant geometry technique for the target. |
| Prerequisites | Cluster DAG authoring pipeline, GPU compute rasterization, visibility buffer decode |
| Hidden dependencies | Requires software rasterizer for small triangles (compute shader), hardware raster path for large triangles. Skeletal mesh support experimental. WPO support poor. |
| Cost characteristics | GPU: 1-3ms typical (culling + raster + material emit). Memory: cluster metadata always resident (~100 bytes/cluster), geometry pages streamed 128KB each. |
| Quality cliff | Imposter transition at ~12x12 pixels; WPO disables many optimizations; translucent geometry excluded |
| Confidence | High |
| Confidence rationale | 1/5 engines. Extensively documented via SIGGRAPH talks and third-party analysis. |

### 2.6 Visibility Buffer

| Field | Content |
|-------|---------|
| Technique name | Visibility Buffer |
| Category | **Engine-specific** (Unreal) |
| Engines that use it | U [SOURCE: R32G32_UINT -- ClusterID[25] + TriangleID[7] + Depth[32]]. No other engine uses this. |
| General realism importance | Medium -- enables decoupled rasterization from shading |
| Target-specific importance | High -- enables GPU-driven material dispatch and efficient handling of many materials in a single scene |
| Prerequisites | Virtual Geometry / cluster-based rendering, compute material dispatch |
| Hidden dependencies | Material classification pass needed to bin pixels by material for compute dispatch |
| Cost characteristics | Memory: 8 bytes/pixel. GPU: additional material classification + emit passes offset by eliminating overdraw shading. |
| Quality cliff | N/A (infrastructure) |
| Confidence | High |
| Confidence rationale | 1/5 engines. Source-verified via RenderDoc captures and SIGGRAPH presentations. |

### 2.7 GPU Instancing

| Field | Content |
|-------|---------|
| Technique name | GPU Instancing |
| Category | **Essential** |
| Engines that use it | G [SOURCE: instance data SSBO, MultiMesh], F [SOURCE: RenderableManager::Builder::instances()], U [SOURCE: ISM/HISM for non-Nanite; Nanite indirect dispatch], O [SOURCE: r_meshInstancingEnabled, off by default], H [SOURCE: GPU Instancing + GPU Resident Drawer BRG-based] |
| General realism importance | Medium -- reduces draw call overhead for repeated geometry |
| Target-specific importance | Very high -- 128 workers means many identical meshes; instancing is fundamental for performance |
| Prerequisites | Instance buffer with per-instance transforms |
| Hidden dependencies | H: SRP Batcher incompatible with GPU Instancing. O: disabled by default. |
| Cost characteristics | CPU: reduced draw call count. GPU: single draw per mesh type. Consensus across all engines. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines support it in some form. All source-verified. |

### 2.8 GPU-Driven Rendering

| Field | Content |
|-------|---------|
| Technique name | GPU-Driven Rendering |
| Category | **Emerging** |
| Engines that use it | U [SOURCE: Nanite -- GPU culling + rasterization + material dispatch], H [SOURCE: GPU Resident Drawer via BatchRendererGroup API]. G: CPU-driven. F: CPU-driven. O: CPU-driven. |
| General realism importance | High for complex scenes |
| Target-specific importance | Very high -- large world with many objects needs GPU to make visibility decisions without CPU per-object intervention |
| Prerequisites | Compute shader support, structured buffer draw indirect, GPU occlusion culling |
| Hidden dependencies | Requires restructuring draw submission to be indirect; CPU can no longer filter per-object |
| Cost characteristics | CPU: dramatically reduced. GPU: compute overhead for culling/dispatch, offset by reduced draw call overhead. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 2/5 engines (U, H). Both source-verified. |

### 2.9 Draw Call Batching / Sort Key

| Field | Content |
|-------|---------|
| Technique name | Draw Call Batching |
| Category | **Essential** |
| Engines that use it | G [SOURCE: material-sorted render list], F [SOURCE: radix-sorted 64-bit command keys], U [SOURCE: Nanite compute dispatch per bin; non-Nanite merged mesh draws], O [SOURCE: draw packets grouped into draw lists by tag], H [SOURCE: SRP Batcher persistent material CBs] |
| General realism importance | Medium |
| Target-specific importance | High -- many materials on screen (rock types, worker equipment, tools, terrain) makes state change minimization critical |
| Prerequisites | Material/shader sorting infrastructure |
| Hidden dependencies | F's 64-bit key design is the most sophisticated for state change minimization |
| Cost characteristics | CPU: sort cost. GPU: reduced state changes. All engines agree this is net positive. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 2.10 Compute Skinning

| Field | Content |
|-------|---------|
| Technique name | Skinning (compute shader pre-pass) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: skeleton.glsl compute], F [SOURCE: SkinningBuffer hardware skinning], U [SOURCE: GPU Skin Cache], O [SOURCE: MorphTargetPass -> SkinningPass compute], H [SOURCE: GPU vertex skinning] |
| General realism importance | Medium -- required for animated characters |
| Target-specific importance | High -- 128 workers with skeletal animation |
| Prerequisites | Bone hierarchy, vertex weights |
| Hidden dependencies | Motion vectors for skinned meshes require previous-frame bone transforms |
| Cost characteristics | GPU: O(vertices * bones_per_vertex). All engines agree. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

---

## 3. Materials and Shading

### 3.1 Cook-Torrance GGX BRDF

| Field | Content |
|-------|---------|
| Technique name | BRDF Model (Cook-Torrance, GGX NDF) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: GGX D + Hammon V + Schlick F, Burley diffuse], F [SOURCE: GGX D + Smith-GGX Correlated V + Schlick F, Lambert diffuse], U [SOURCE: GGX + Smith-GGX + Schlick; Substrate principled BSDF], O [SOURCE: Cook-Torrance StandardPBR, BRDF LUT split-sum], H [SOURCE: multi-scattering GGX, Smith-GGX height-correlated, Disney diffuse] |
| General realism importance | Very high -- foundation of physically-based appearance |
| Target-specific importance | Very high -- rock and geological materials demand correct specular response for realism at any distance |
| Prerequisites | Roughness/metallic material parameters |
| Hidden dependencies | G and F use slightly different visibility terms (Hammon vs full Smith-GGX); quality difference is subtle |
| Cost characteristics | GPU: ~15-20 ALU ops per light per fragment (isotropic). All engines agree. |
| Quality cliff | Without GGX, specular highlights look wrong on rough surfaces -- immediately visible |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 3.2 Energy Compensation (Multiscatter)

| Field | Content |
|-------|---------|
| Technique name | Energy Compensation (Kulla-Conty multiscatter) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: DFG LUT 128x128, Kulla-Conty], F [SOURCE: pixel.energyCompensation via DFG LUT], U [SOURCE: standard for GGX], O [SOURCE: BRDF LUT split-sum], H [SOURCE: multi-scattering GGX with precomputed BRDF LUT] |
| General realism importance | High -- prevents energy loss at high roughness, visible as darkening |
| Target-specific importance | High -- rough stone/rock materials would appear too dark without it |
| Prerequisites | DFG / BRDF LUT |
| Hidden dependencies | None beyond the LUT |
| Cost characteristics | GPU: single LUT lookup, negligible. Memory: 128x128 texture. |
| Quality cliff | Without it, rough metals and dielectrics lose energy visibly |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 3.3 DFG / BRDF LUT

| Field | Content |
|-------|---------|
| Technique name | DFG / BRDF LUT |
| Category | **Infrastructure** |
| Engines that use it | G [SOURCE: 128x128 RGBA16F], F [SOURCE: 128x128 RGB16F, Zstd compressed], U [SOURCE: 2D BRDF LUT], O [SOURCE: BRDFTexture.attimage persistent asset], H [SOURCE: precomputed BRDF LUT] |
| General realism importance | Low (invisible directly) |
| Target-specific importance | Medium -- prerequisite for energy compensation and IBL split-sum |
| Prerequisites | None (computed at build time or init) |
| Hidden dependencies | Must match the BRDF model exactly; changing BRDF invalidates the LUT |
| Cost characteristics | Memory: ~128KB. GPU: single texture lookup. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 3.4 Clear Coat

| Field | Content |
|-------|---------|
| Technique name | Clear Coat |
| Category | **Common** |
| Engines that use it | G [SOURCE: separate GGX lobe, non-energy-conserving, F0=0.04], F [SOURCE: separate GGX, Kelemen V, IOR 1.5, energy-conserving], U [SOURCE: legacy fixed or Substrate slab], O [SOURCE: ClearCoatPropertyGroup], H [SOURCE: combinable with all material feature IDs] |
| General realism importance | Medium -- important for painted surfaces, lacquered materials |
| Target-specific importance | Low -- rock and geological materials rarely need clear coat; relevant for worker equipment |
| Prerequisites | Second GGX lobe evaluation |
| Hidden dependencies | G's implementation is explicitly non-energy-conserving (TODO in source). F's is correct. Divergence exists. |
| Cost characteristics | GPU: second specular lobe (~10 extra ALU ops). All engines agree. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 3.5 Subsurface Scattering (Screen-Space)

| Field | Content |
|-------|---------|
| Technique name | Subsurface Scattering |
| Category | **Common** |
| Engines that use it | G [SOURCE: screen-space SSS blur], F [SOURCE: wrap diffuse + IBL subsurface for cloth/subsurface models], U [SOURCE: screen-space SSS with Diffusion Profiles], O [SOURCE: ScreenSpaceSubsurfaceScatteringCS compute], H [SOURCE: screen-space SSS with Diffusion Profiles] |
| General realism importance | High for organic materials |
| Target-specific importance | Low -- stone, metal, and terrain do not need SSS. Could be relevant for worker skin at close zoom. |
| Prerequisites | Separate diffuse buffer, depth buffer, diffusion profile data |
| Hidden dependencies | Screen-space only -- underestimates scattering at silhouettes (H notes this explicitly) |
| Cost characteristics | GPU: fullscreen blur pass. Memory: diffuse buffer at full res. |
| Quality cliff | Visible halo artifacts at depth discontinuities if blur kernel too large |
| Confidence | High |
| Confidence rationale | 5/5 engines have some form. G, U, O, H use screen-space blur. F uses simpler approximation. |

### 3.6 Shader Permutation System

| Field | Content |
|-------|---------|
| Technique name | Shader Permutation System |
| Category | **Infrastructure** |
| Engines that use it | G [SOURCE: uber-shader + defines + specialization constants], F [SOURCE: Variant bits + material defines], U [SOURCE: material graph + uber-shader; Substrate], O [SOURCE: AZSL shader options], H [SOURCE: keyword combinations + material feature keywords] |
| General realism importance | Low (invisible) |
| Target-specific importance | Medium -- many material types (granite, shale, sandstone, metal tools) mean many shader variants |
| Prerequisites | Shader compilation pipeline |
| Hidden dependencies | Explosion of variants causes long compile times and memory usage; U addresses with PSO Precaching |
| Cost characteristics | Disk: shader cache size. CPU: compilation time. |
| Quality cliff | Too few variants = runtime branching overhead; too many = memory/compile explosion |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

---

## 4. Direct Lighting

### 4.1 Light Culling Structure (Clustered/Tiled/Froxel)

| Field | Content |
|-------|---------|
| Technique name | Light Culling Structure |
| Category | **Essential** |
| Engines that use it | G [SOURCE: cluster buffer 32x32 px with bitmasks], F [SOURCE: froxel buffer, CPU-side, UBO-based, 256 light max], U [SOURCE: frustum-space 3D grid (deprecated); MegaLights importance sampling], O [SOURCE: tile-based compute with LightCullingRemap], H [SOURCE: hybrid tile/cluster -- tiles for deferred opaques, clusters for transparents] |
| General realism importance | High -- enables many lights per scene |
| Target-specific importance | Very high -- quarry scenes with torches, fires, ambient sources need many lights efficiently |
| Prerequisites | Depth buffer (for Z-slicing in clusters), light list |
| Hidden dependencies | F's 256 light limit is a hard constraint. G's 512 cluster element limit is shared across types. |
| Cost characteristics | CPU: F does froxelization on CPU (job system). G, O, H do GPU compute. Consensus: GPU compute is preferred for scaling. |
| Quality cliff | Exceeding per-tile/cluster light limit causes lights to be dropped silently |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 4.2 Physical Light Units

| Field | Content |
|-------|---------|
| Technique name | Physical Light Units (lux, candela, lumen) |
| Category | **Common** |
| Engines that use it | F [SOURCE: lux, candela, lumen; EV100 exposure], U [SOURCE: lux, candela, lumen], O [SOURCE: per light type], H [SOURCE: lux, candela, lumen; EV100 exposure]. G: arbitrary intensity units. |
| General realism importance | High -- correct light falloff and exposure depend on physical units |
| Target-specific importance | High -- outdoor quarry scenes with sun + torches require correct relative intensities |
| Prerequisites | Exposure/tonemapping pipeline calibrated for physical units |
| Hidden dependencies | Requires pre-exposure to avoid HDR precision loss (F, U, H do this) |
| Cost characteristics | Zero additional cost; just different parameterization |
| Quality cliff | Without physical units, artists must hand-tune every light interaction; breaks down with mixed indoor/outdoor |
| Confidence | High |
| Confidence rationale | 4/5 engines (F, U, O, H). G does not use physical units. |

### 4.3 Pre-Exposure

| Field | Content |
|-------|---------|
| Technique name | Pre-Exposure |
| Category | **Common** |
| Engines that use it | F [SOURCE: previous frame exposure applied to light intensities], U [SOURCE: pre-exposed scene color], H [SOURCE: previous frame exposure applied before storing lighting]. G: N/A. O: not found. |
| General realism importance | Medium -- prevents HDR precision loss in 16-bit float buffers |
| Target-specific importance | Medium -- physical sun + dark cave interiors create extreme dynamic range |
| Prerequisites | Exposure computation from previous frame |
| Hidden dependencies | One-frame latency between exposure measurement and application |
| Cost characteristics | GPU: single multiply per light, negligible. |
| Quality cliff | Without pre-exposure, bright scenes cause highlight clamping in R11G11B10F or RGBA16F buffers |
| Confidence | High |
| Confidence rationale | 3/5 engines (F, U, H). Source-verified. |

### 4.4 Area Lights

| Field | Content |
|-------|---------|
| Technique name | Area Lights |
| Category | **Common** |
| Engines that use it | U [SOURCE: rect + sphere/disc + source radius/length; MegaLights traces actual area], O [SOURCE: disk + capsule + quad + polygon], H [SOURCE: rectangle + tube + disk (baked only); LTC evaluation inferred]. G: N/A. F: sun-as-disc only. |
| General realism importance | High -- area lights produce natural soft highlights and penumbrae |
| Target-specific importance | Medium -- quarry torches and fires are area emitters; incorrect point-source highlights break immersion |
| Prerequisites | Area light evaluation (LTC, representative point, or stochastic tracing) |
| Hidden dependencies | U's MegaLights requires hardware RT for area shadow quality. H's disk lights are bake-only. |
| Cost characteristics | GPU: 2-5x more expensive than punctual per light (LTC) or fixed budget (MegaLights stochastic). |
| Quality cliff | Point-source approximation produces unnaturally sharp highlights on large emitters |
| Confidence | High |
| Confidence rationale | 3/5 engines (U, O, H) have real-time area lights. G and F lack them. |

### 4.5 Stochastic Light Sampling (MegaLights)

| Field | Content |
|-------|---------|
| Technique name | Stochastic Light Sampling |
| Category | **Engine-specific** (Unreal) |
| Engines that use it | U [SOURCE: MegaLights -- fixed ray budget per pixel, importance-sampled, temporal accumulation; Beta in 5.7]. No other engine has this. |
| General realism importance | High for many-light scenes |
| Target-specific importance | High -- quarry with many torches, fires, emissive materials. Cost independent of light count. |
| Prerequisites | Hardware RT, temporal accumulation (TSR/TAA) |
| Hidden dependencies | Noisy without temporal accumulation; requires aggressive denoising |
| Cost characteristics | GPU: 1-4ms, fixed ray budget. Scales with ray count, NOT light count. |
| Quality cliff | Too few rays = visible noise; fast camera motion breaks temporal accumulation |
| Confidence | High |
| Confidence rationale | 1/5 engines. Source-verified via docs and GDC presentations. |

---

## 5. Shadows

### 5.1 Cascaded Shadow Maps (CSM)

| Field | Content |
|-------|---------|
| Technique name | Cascaded Shadow Maps (CSM) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: 2 or 4 splits], F [SOURCE: max 4 cascades], U [SOURCE: VSM clipmap replaces traditional CSM by default], O [SOURCE: CascadedShadowmapsPass, configurable count], H [SOURCE: default 4 cascades, atlas 4096x4096] |
| General realism importance | Very high -- directional light shadows are the most visually impactful shadow type |
| Target-specific importance | Very high -- outdoor quarry lit by sun; CSM distributes shadow resolution across the RTS view distance |
| Prerequisites | Directional light, depth-rendering geometry pass from light view |
| Hidden dependencies | Cascade transitions can cause visible banding; needs smooth blending or PCSS |
| Cost characteristics | GPU: geometry re-rendered per cascade. Memory: quadratic in resolution per cascade. All engines agree. |
| Quality cliff | Too few cascades = visible resolution drop in mid-distance; too low resolution = shadow aliasing |
| Confidence | High |
| Confidence rationale | 5/5 engines have CSM or equivalent. U replaces with VSM clipmap but the concept is equivalent. |

### 5.2 Shadow Filtering: PCF

| Field | Content |
|-------|---------|
| Technique name | Shadow Filtering: PCF |
| Category | **Essential** |
| Engines that use it | G [SOURCE: rotated Poisson disk with IGN jitter], F [SOURCE: PCF Hard 1-tap or PCF Low 4-tap], U [SOURCE: N/A default (VSM-based)], O [SOURCE: N/A default (ESM-based)], H [SOURCE: PCF at Low/Medium quality] |
| General realism importance | High -- raw shadow maps without filtering produce unacceptable aliasing |
| Target-specific importance | High -- baseline shadow quality |
| Prerequisites | Shadow map depth texture with comparison sampler |
| Hidden dependencies | Needs TAA temporal jitter to resolve Poisson disk noise (G, F) |
| Cost characteristics | GPU: 1-4 texture samples per shadow-receiving fragment. Very cheap. |
| Quality cliff | Hard shadows (1-tap) look unrealistic; insufficient samples cause banding |
| Confidence | High |
| Confidence rationale | 3/5 engines use PCF as primary or fallback (G, F, H). U and O use different primary methods. |

### 5.3 Shadow Filtering: PCSS

| Field | Content |
|-------|---------|
| Technique name | Shadow Filtering: PCSS (contact-hardening soft shadows) |
| Category | **Common** |
| Engines that use it | G [SOURCE: 2-pass blocker search + variable PCF], F [SOURCE: DPCF 12-tap + PCSS 16+16 tap], U [SOURCE: SMRT/penumbra estimation inferred from VSM], H [SOURCE: PCSS at High quality]. O: N/A. |
| General realism importance | High -- contact-hardening penumbra is visually critical for realism |
| Target-specific importance | Very high -- shadows of workers, tools, and rock debris need contact hardening to look grounded. At RTS distance, soft shadow edges communicate depth and scale. |
| Prerequisites | Shadow map, blocker search pass |
| Hidden dependencies | Very noisy without TAA temporal accumulation; F and G jitter with TAA frame count |
| Cost characteristics | GPU: 16-32 texture samples per fragment (expensive). F: 128 effective comparisons at max quality. |
| Quality cliff | Drops to hard PCF without PCSS; the quality difference is immediately visible |
| Confidence | High |
| Confidence rationale | 4/5 engines (G, F, U, H). O uses ESM instead. |

### 5.4 Virtual Shadow Maps (VSM)

| Field | Content |
|-------|---------|
| Technique name | Virtual Shadow Maps |
| Category | **Engine-specific** (Unreal) |
| Engines that use it | U [SOURCE: demand-driven 128x128 pages, cached, Nanite-rasterized, 16K virtual resolution per clipmap level]. No other engine has this. |
| General realism importance | Very high for large-scale scenes |
| Target-specific importance | Very high -- per-pixel shadows at horizon distance from Nanite-detail geometry, cached for static world. Ideal for large quarry with persistent geological features. |
| Prerequisites | Nanite (for efficient page rendering), virtual memory paging system |
| Hidden dependencies | Page pool can overflow with many dynamic shadow-casting lights; receiver masks add ~10MB |
| Cost characteristics | GPU: near-zero for fully cached static; 1-5ms+ for dynamic. Memory: 100-500MB page pool typical. |
| Quality cliff | Page pool overflow causes shadow loss; dynamic scenes exhaust cache quickly |
| Confidence | High |
| Confidence rationale | 1/5 engines. Extensively documented. |

### 5.5 Exponential Shadow Maps (ESM)

| Field | Content |
|-------|---------|
| Technique name | Shadow Filtering: VSM/ESM |
| Category | **Engine-specific** (O3DE) / **Optional** |
| Engines that use it | O [SOURCE: ESM applied to both directional and projected shadows], F [SOURCE: VSM/EVSM with Chebyshev bound]. G: N/A. U: N/A. H: N/A. |
| General realism importance | Medium -- alternative soft shadow technique |
| Target-specific importance | Low -- ESM has known light leaking issues; PCSS or VSM preferred |
| Prerequisites | Separate moment-buffer pass |
| Hidden dependencies | Light bleeding artifacts in high-contrast configurations |
| Cost characteristics | GPU: cheap at lookup (1 tap). Extra pass for moment buffer. |
| Quality cliff | Light bleeding visible at shadow edges near thin geometry |
| Confidence | High |
| Confidence rationale | 2/5 engines (O, F). Source-verified. |

### 5.6 Fullscreen Shadow Buffer

| Field | Content |
|-------|---------|
| Technique name | Fullscreen Shadow Buffer |
| Category | **Common** |
| Engines that use it | U [SOURCE: shadow projection pass, screen-space shadow mask per light], O [SOURCE: FullscreenShadowPass + FullscreenShadowBlur], H [SOURCE: Screen Space Shadows pass]. G: N/A. F: N/A. |
| General realism importance | Medium -- optimization that avoids per-pixel cascade selection in forward shaders |
| Target-specific importance | Medium -- amortizes directional shadow cost in forward renderers |
| Prerequisites | Shadow maps, depth buffer |
| Hidden dependencies | O applies depth-aware blur for edge preservation |
| Cost characteristics | GPU: fullscreen pass, cheap. Saves per-fragment cascade selection in forward shaders. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 3/5 engines (U, O, H). Source-verified. |

### 5.7 Contact Shadows

| Field | Content |
|-------|---------|
| Technique name | Contact Shadows |
| Category | **Common** |
| Engines that use it | U [SOURCE: depth buffer ray march], F [SOURCE: SSCT screen-space cone tracing], H [SOURCE: depth ray march, single light only]. G: N/A. O: N/A. |
| General realism importance | Medium -- captures fine self-shadowing that shadow maps miss |
| Target-specific importance | High -- rock crevices, tool edges on stone, worker feet on ground. Small-scale contact shadows sell physical contact. |
| Prerequisites | Depth buffer |
| Hidden dependencies | H: only one light can cast contact shadows at a time |
| Cost characteristics | GPU: screen-space ray march, moderate cost. |
| Quality cliff | Screen-space limitation: off-screen occluders not captured |
| Confidence | High |
| Confidence rationale | 3/5 engines (U, F, H). Source-verified. |

### 5.8 Shadow Caching

| Field | Content |
|-------|---------|
| Technique name | Shadow Caching |
| Category | **Common** |
| Engines that use it | G [SOURCE: re-rendered when dirty for omni/spot], U [SOURCE: VSM page caching, static geometry cached indefinitely], H [SOURCE: cached shadows for static geometry]. F: fully recomputed each frame. O: not found. |
| General realism importance | Low (invisible; optimization) |
| Target-specific importance | High -- persistent geological features (cliffs, quarry walls) are static; caching their shadows is a massive win |
| Prerequisites | Dirty tracking per shadow-casting object |
| Hidden dependencies | Cache invalidation logic must be correct or stale shadows persist |
| Cost characteristics | GPU: zero for cached static shadows. Massive savings. |
| Quality cliff | Incorrect invalidation causes stale/phantom shadows |
| Confidence | High |
| Confidence rationale | 3/5 engines (G, U, H). Source-verified. |

---

## 6. Diffuse Global Illumination

### 6.1 IBL (Sole GI Source)

| Field | Content |
|-------|---------|
| Technique name | IBL (Image-Based Lighting) as ambient fallback |
| Category | **Essential** |
| Engines that use it | G [SOURCE: sky radiance octahedral map + DFG LUT], F [SOURCE: pre-filtered cubemap + SH + DFG LUT -- sole GI source], U [SOURCE: Sky Light cubemap + reflection captures], O [SOURCE: global IBL cubemap + BRDF LUT], H [SOURCE: sky reflection cubemap + reflection probes + APV ambient] |
| General realism importance | Very high -- without IBL, scenes have no ambient light and appear completely black in shadowed areas |
| Target-specific importance | Very high -- IBL provides the baseline ambient that makes outdoor quarry scenes readable |
| Prerequisites | Pre-filtered environment cubemap or equivalent, DFG LUT |
| Hidden dependencies | Single IBL cannot represent spatially varying lighting (F's primary weakness) |
| Cost characteristics | GPU: per-fragment cubemap + SH lookup, constant cost. |
| Quality cliff | Without IBL, shadowed areas are black; with only IBL, scenes look flat (no directional bounce) |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 6.2 Real-Time Diffuse GI (Probe/Trace-Based)

| Field | Content |
|-------|---------|
| Technique name | Real-Time Diffuse GI |
| Category | **Common** |
| Engines that use it | G [SOURCE: SDFGI cascaded SDF + octahedral probes], U [SOURCE: Lumen screen probes + surface cache + SDF/HWRT], O [SOURCE: DiffuseProbeGrid RTXGI-based, hardware RT probes], H [SOURCE: SSGI screen-space ray marching/RT]. F: N/A (IBL only). |
| General realism importance | Very high -- transforms flat-lit scenes into believable environments |
| Target-specific importance | Very high -- quarry walls bouncing warm sunlight into crevices, tool-struck rock reflecting light onto nearby surfaces. GI is what makes rock look like rock instead of plastic. |
| Prerequisites | Per-engine: G needs SDF volumes; U needs Surface Cache + SDF/RT; O needs RT hardware + TLAS; H needs depth+color history |
| Hidden dependencies | G's SDFGI requires multiple frames to converge. U's Lumen is noisy at low settings. O's DiffuseProbeGrid hard-requires RT hardware with no fallback. H's SSGI replaces all baked GI when active. |
| Cost characteristics | GPU: G 1-3ms, U 2-5ms, O RT-dependent, H screen-space only (cheaper). |
| Quality cliff | G: camera cuts cause visible convergence artifacts. U: splotchy GI at low quality. O: no GI without RT hardware. H: screen-space misses off-screen bounces. |
| Confidence | High |
| Confidence rationale | 4/5 engines (G, U, O, H). F has no dynamic GI. All source-verified. |

### 6.3 Baked GI (Lightmaps / Probes)

| Field | Content |
|-------|---------|
| Technique name | Baked GI |
| Category | **Common** |
| Engines that use it | G [SOURCE: LightmapGI texture array, SH directional], U [SOURCE: baked lightmaps available but not default with Lumen], H [SOURCE: Adaptive Probe Volumes 4x4x4 bricks + Lightmaps + Light Probe Groups]. F: N/A. O: N/A. |
| General realism importance | High for static scenes |
| Target-specific importance | Low -- the game requires dynamic world modification (quarrying, building); baked GI is invalidated by gameplay |
| Prerequisites | UV2 lightmap coordinates, baking pipeline |
| Hidden dependencies | Cannot represent dynamic changes; any world modification makes baked data incorrect |
| Cost characteristics | GPU: single texture/probe lookup, very cheap. Disk: lightmap textures. |
| Quality cliff | Dynamic objects receive incorrect lighting from stale baked data |
| Confidence | High |
| Confidence rationale | 3/5 engines (G, U, H). Source-verified. |

### 6.4 Screen-Space GI (SSIL / SSGI)

| Field | Content |
|-------|---------|
| Technique name | Screen-Space GI |
| Category | **Common** |
| Engines that use it | G [SOURCE: SSIL reads previous frame color], U [SOURCE: SSGI as Lumen fallback], H [SOURCE: SSGI screen-space + optional HWRT for off-screen]. F: N/A. O: N/A. |
| General realism importance | Medium -- cheap approximation of one diffuse bounce |
| Target-specific importance | Medium -- adds color bleeding from screen-visible surfaces; limited by screen-space coverage |
| Prerequisites | Previous frame color buffer, depth buffer, normal buffer |
| Hidden dependencies | One-frame latency (reads previous frame). Cannot capture off-screen bounces. |
| Cost characteristics | GPU: fullscreen ray march, moderate. |
| Quality cliff | Screen-space limitation: turning camera reveals areas with no GI until history builds up |
| Confidence | High |
| Confidence rationale | 3/5 engines (G, U, H). Source-verified. |

### 6.5 Surface Cache

| Field | Content |
|-------|---------|
| Technique name | Surface Cache (Lumen) |
| Category | **Engine-specific** (Unreal) |
| Engines that use it | U [SOURCE: mesh card atlas -- material attributes + accumulated lighting per 6-direction projection]. No other engine has this. |
| General realism importance | High -- enables fast indirect lighting lookup at ray hit points |
| Target-specific importance | High -- enables efficient multi-bounce GI without re-evaluating full material at each hit |
| Prerequisites | Mesh card authoring pipeline, atlas management |
| Hidden dependencies | Resolution limited; small emissive areas cause noise. Recapture cost for moving objects. |
| Cost characteristics | GPU: atlas texture lookups. Memory: dozens of MB for Surface Cache atlas. |
| Quality cliff | Low surface cache resolution causes blurry GI; small bright emissives cause noise |
| Confidence | High |
| Confidence rationale | 1/5 engines. Source-verified via SIGGRAPH presentations. |

---

## 7. Specular Reflections

### 7.1 Screen-Space Reflections (SSR)

| Field | Content |
|-------|---------|
| Technique name | Screen-Space Reflections (SSR) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: Hi-Z ray march, roughness < 0.7 fade], F [SOURCE: McGuire-Mara 2014, roughness < 0.707], U [SOURCE: Lumen screen traces], O [SOURCE: ReflectionScreenSpacePass, disabled by default], H [SOURCE: Approximation + PBR Accumulation algorithms] |
| General realism importance | Very high -- dynamic reflections on surfaces with no probe coverage |
| Target-specific importance | High -- wet rock surfaces, polished stone, water puddles in quarry. SSR provides dynamic reflections that probes cannot. |
| Prerequisites | Previous frame color buffer, depth buffer (hierarchical preferred), normal buffer |
| Hidden dependencies | Fails at screen edges, behind camera, high roughness. One-frame latency. |
| Cost characteristics | GPU: ray march per reflective pixel, moderate to expensive. F uses max(resX, resY) steps. |
| Quality cliff | Screen-space limitation: turning reveals areas with no reflection data. O disables by default. |
| Confidence | High |
| Confidence rationale | 5/5 engines have SSR in some form. O disables by default. All source-verified. |

### 7.2 Reflection Probes

| Field | Content |
|-------|---------|
| Technique name | Reflection Probes |
| Category | **Essential** |
| Engines that use it | G [SOURCE: ReflectionProbe nodes, cluster-indexed, box/sphere parallax], U [SOURCE: Reflection Capture actors, 128x128 default, max 341], O [SOURCE: multi-layer global IBL -> outer -> inner, stencil-based], H [SOURCE: cubemap + planar probes, roughness-filtered]. F: N/A (single global IBL cubemap). |
| General realism importance | High -- provides reflection fallback where SSR fails |
| Target-specific importance | Medium -- outdoor quarry has limited enclosed spaces; sky reflection often suffices. Indoor building scenes need probes. |
| Prerequisites | Cubemap capture pipeline, parallax correction |
| Hidden dependencies | Manual placement burden; F's lack of probes means single-environment-only |
| Cost characteristics | GPU: cubemap lookup per probe, cheap. Memory: cubemap textures per probe. |
| Quality cliff | Without probes, reflections fall through to sky only -- incorrect for enclosed spaces |
| Confidence | High |
| Confidence rationale | 4/5 engines (G, U, O, H). F has no probe system. All source-verified. |

### 7.3 Hardware RT Reflections

| Field | Content |
|-------|---------|
| Technique name | Hardware RT Reflections |
| Category | **Emerging** |
| Engines that use it | U [SOURCE: Lumen HWRT -- Hit Lighting or Surface Cache at hit], O [SOURCE: ReflectionScreenSpaceRayTracingPass when enabled, uses TLAS], H [SOURCE: SSR Mixed mode -- screen-space + RT for off-screen, Deferred only]. G: N/A. F: N/A. |
| General realism importance | High -- solves screen-space limitations |
| Target-specific importance | Medium -- outdoor quarry has mostly sky reflections; RT helps for building interiors |
| Prerequisites | Hardware RT acceleration structures (BLAS/TLAS), RT-capable GPU |
| Hidden dependencies | U's Hit Lighting mode is very expensive; Surface Cache mode is practical |
| Cost characteristics | GPU: RT trace per pixel, expensive. U: included in Lumen's 2-5ms budget. |
| Quality cliff | Without RT fallback, SSR misses off-screen reflectors |
| Confidence | High |
| Confidence rationale | 3/5 engines (U, O, H). Source-verified. |

---

## 8. Ambient Occlusion

### 8.1 Screen-Space Ambient Occlusion (SSAO)

| Field | Content |
|-------|---------|
| Technique name | SSAO (screen-space) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: ASSAO-based deinterleaved rendering], F [SOURCE: SAO or GTAO, quality 7/11/16/32 samples], U [SOURCE: GTAO], O [SOURCE: compute shader, half-res R8_UNORM], H [SOURCE: SSAO with multi-bounce AO + specular occlusion] |
| General realism importance | Very high -- without AO, objects appear to float and lack grounding |
| Target-specific importance | Very high -- rock crevices, gaps between stacked stones, worker feet on ground, tool edges against rock. AO is the primary depth cue at RTS distance. |
| Prerequisites | Depth buffer (linear preferred), normal buffer (optional but improves quality) |
| Hidden dependencies | Half-res computation (O, G) can miss small details. Needs bilateral/depth-aware blur. |
| Cost characteristics | GPU: 7-32 samples per pixel + blur. Consensus: moderate cost, high visual return. |
| Quality cliff | LOW (7 samples) to ULTRA (32 samples) is a visible quality step. Half-res introduces halos at depth discontinuities. |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 8.2 Multi-Bounce AO / Specular AO

| Field | Content |
|-------|---------|
| Technique name | Multi-Bounce AO + Specular Occlusion |
| Category | **Common** |
| Engines that use it | F [SOURCE: Jimenez multi-bounce + Lagarde specular AO + bent normals cone AO + Chan micro-shadowing], H [SOURCE: multi-bounce approximation + specular occlusion via bent normals]. G: standard AO only. U: Lumen inherently handles multi-bounce. O: standard AO only. |
| General realism importance | Medium -- prevents over-darkening in corners |
| Target-specific importance | Medium -- rock crevices can appear too dark without multi-bounce correction |
| Prerequisites | AO buffer, bent normal data (optional), albedo for multi-bounce approximation |
| Hidden dependencies | F has the most complete implementation with 4 separate techniques |
| Cost characteristics | GPU: negligible additional cost over standard AO |
| Quality cliff | Without multi-bounce, corners appear unnaturally dark |
| Confidence | High |
| Confidence rationale | 2/5 engines explicitly (F, H). U's Lumen handles this implicitly. Source-verified. |

---

## 9. IBL / Environment

### 9.1 Pre-Filtered Environment Maps (Split-Sum)

| Field | Content |
|-------|---------|
| Technique name | Split-Sum IBL Approximation |
| Category | **Essential** |
| Engines that use it | G [SOURCE: octahedral radiance map + DFG LUT], F [SOURCE: pre-filtered cubemap + SH 9 coefficients + DFG LUT], U [SOURCE: sky light cubemap + BRDF LUT], O [SOURCE: global IBL cubemap + BRDFTexture], H [SOURCE: sky reflection cubemap + BRDF LUT] |
| General realism importance | Very high -- physically correct environment specular |
| Target-specific importance | Very high -- sky and environment reflections on rock surfaces at all distances |
| Prerequisites | DFG/BRDF LUT, pre-filtered cubemap mip chain |
| Hidden dependencies | Roughness-to-LOD mapping varies between engines (F uses quadratic fit) |
| Cost characteristics | GPU: single cubemap lookup + LUT lookup per fragment, negligible. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 9.2 Spherical Harmonics for Diffuse Irradiance

| Field | Content |
|-------|---------|
| Technique name | SH Diffuse Irradiance |
| Category | **Common** |
| Engines that use it | F [SOURCE: 3-band 9 coefficients in iblSH], G [SOURCE: lightmap SH directional mode], H [SOURCE: APV stores SH per probe]. U and O use cubemap/probe lookups instead. |
| General realism importance | Medium -- efficient representation of low-frequency diffuse environment |
| Target-specific importance | Medium -- SH is compact and efficient for per-probe ambient |
| Prerequisites | SH coefficient computation from environment |
| Hidden dependencies | SH banding artifacts with sharp lighting (low-order SH cannot represent hard edges) |
| Cost characteristics | GPU: dot product with 9 coefficients, very cheap. |
| Quality cliff | L1 SH can represent only low-frequency lighting; sharp shadows in ambient produce ringing |
| Confidence | High |
| Confidence rationale | 3/5 engines. Source-verified. |

---

## 10. Temporal Systems

### 10.1 Temporal Anti-Aliasing (TAA)

| Field | Content |
|-------|---------|
| Technique name | Temporal Anti-Aliasing (TAA) |
| Category | **Essential** |
| Engines that use it | G [SOURCE: custom TAA taa_resolve.glsl], F [SOURCE: custom TAA with AABB/variance clamping], U [SOURCE: TSR temporal super resolution], O [SOURCE: TaaPass Halton jitter, Blackman-Harris, disabled by default], H [SOURCE: TAA history reprojection, neighborhood clamping] |
| General realism importance | Very high -- resolves sub-pixel detail, denoises stochastic effects |
| Target-specific importance | Very high -- at RTS distance, sub-pixel geometry is common (distant workers, tool edges, thin debris). TAA is essential for stability. Also required for denoising PCSS shadows, SSR, and stochastic GI. |
| Prerequisites | Motion vectors, jitter pattern, history buffer |
| Hidden dependencies | Ghosting on dynamic objects without per-pixel motion vectors (F has camera-only = guaranteed ghosting). O disabled by default. |
| Cost characteristics | GPU: fullscreen pass with ~10-15 texture samples. Memory: history buffer (same size as color). |
| Quality cliff | Disabled TAA with stochastic effects (PCSS, SSR) = visible noise everywhere |
| Confidence | High |
| Confidence rationale | 5/5 engines have TAA in some form. All source-verified. |

### 10.2 Temporal Upscaling

| Field | Content |
|-------|---------|
| Technique name | Temporal Upscaling |
| Category | **Common** |
| Engines that use it | G [SOURCE: FSR2 / MetalFX Temporal], F [SOURCE: TAA with upscaling option], U [SOURCE: TSR render at reduced resolution, reconstruct to output], H [SOURCE: DLSS upsample at three injection points]. O: N/A. |
| General realism importance | Medium -- enables higher effective resolution at lower rendering cost |
| Target-specific importance | High -- RTS scenes are fill-rate heavy; rendering at lower resolution with temporal upscale saves significant GPU budget |
| Prerequisites | TAA infrastructure, motion vectors, sub-pixel jitter |
| Hidden dependencies | Below ~50% render resolution, quality degrades noticeably (U's TSR). Thin geometry shimmers. |
| Cost characteristics | GPU: 1-2ms for TSR; enables rendering at 50-75% resolution. Net win. |
| Quality cliff | Very low input resolution causes visible blurriness and temporal instability |
| Confidence | High |
| Confidence rationale | 4/5 engines (G, F, U, H). Source-verified. |

### 10.3 Motion Vectors

| Field | Content |
|-------|---------|
| Technique name | Motion Vectors |
| Category | **Infrastructure** |
| Engines that use it | G [SOURCE: per-object RENDER_LIST_MOTION + camera-only depth reprojection], U [SOURCE: per-pixel from base pass / Nanite + GPU skin cache], O [SOURCE: camera MV fullscreen + mesh MV per-object], H [SOURCE: per-object MV prepass + camera MV fullscreen]. F: N/A (camera-only reprojection matrix). |
| General realism importance | High -- prerequisite for correct temporal accumulation on dynamic scenes |
| Target-specific importance | Very high -- 128 moving workers require per-object motion vectors or TAA ghosts everything |
| Prerequisites | Previous-frame transforms per object |
| Hidden dependencies | F's lack of per-pixel motion vectors is its most significant temporal limitation |
| Cost characteristics | GPU: re-render motion objects or emit from base pass. Memory: RG16F per pixel. |
| Quality cliff | Without motion vectors, all dynamic objects ghost in TAA |
| Confidence | High |
| Confidence rationale | 4/5 engines have per-object motion vectors (G, U, O, H). F has camera-only. All source-verified. |

### 10.4 Ghosting Mitigation

| Field | Content |
|-------|---------|
| Technique name | Ghosting Mitigation |
| Category | **Essential** |
| Engines that use it | G [SOURCE: disocclusion detection + variance clamping], F [SOURCE: neighborhood AABB/variance clamping, box clipping], U [SOURCE: history resurrection + clamping + Temporal Responsiveness + exposure offset], O [SOURCE: neighborhood clamping with Blackman-Harris, deviation dampening], H [SOURCE: motion vector rejection + neighborhood clamping] |
| General realism importance | Very high -- ghosting is the primary TAA artifact |
| Target-specific importance | Very high -- moving workers against contrasting rock backgrounds will ghost without mitigation |
| Prerequisites | TAA, motion vectors, neighborhood statistics |
| Hidden dependencies | U's history resurrection (checking older frames) is unique and effective |
| Cost characteristics | GPU: negligible additional cost within TAA pass |
| Quality cliff | Aggressive clamping reduces ghosting but increases shimmer; balance is per-scene |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 10.5 History Resurrection

| Field | Content |
|-------|---------|
| Technique name | History Resurrection |
| Category | **Engine-specific** (Unreal) |
| Engines that use it | U [SOURCE: TSR Texture2DArray of older persistent frames checked when reprojection fails]. No other engine has this. |
| General realism importance | Medium -- reduces ghosting on re-revealed geometry |
| Target-specific importance | Medium -- workers moving behind rocks then reappearing benefit from this |
| Prerequisites | Multiple history frames stored as Texture2DArray |
| Hidden dependencies | Additional memory for storing multiple history frames |
| Cost characteristics | Memory: 2x+ output resolution for Texture2DArray. GPU: additional history checks. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 1/5 engines. Source-verified. |

---

## 11. Post-Processing

### 11.1 Bloom

| Field | Content |
|-------|---------|
| Technique name | Bloom |
| Category | **Essential** |
| Engines that use it | G [SOURCE: Gaussian glow mip chain, up to 7 levels], F [SOURCE: multi-level downsample + Gaussian + upsample, 3-12 levels], U [SOURCE: standard Gaussian + FFT convolution], O [SOURCE: BloomDownsample -> BloomBlur -> BloomComposite], H [SOURCE: energy-conserving bloom + lens dirt + lens flares] |
| General realism importance | High -- communicates brightness and atmosphere |
| Target-specific importance | High -- sun glinting off rock, fire glow, hot metal. Bloom sells bright light sources at RTS distance. |
| Prerequisites | HDR color buffer |
| Hidden dependencies | H's energy-conserving bloom requires correct physical lighting. U's FFT convolution enables artistic lens effects. |
| Cost characteristics | GPU: multi-pass mip chain, moderate. All engines agree. |
| Quality cliff | Excessive bloom looks washed out; insufficient bloom makes bright sources look flat |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 11.2 Auto Exposure / Eye Adaptation

| Field | Content |
|-------|---------|
| Technique name | Auto Exposure |
| Category | **Essential** |
| Engines that use it | G [SOURCE: luminance reduction compute, log-average, temporal adaptation], U [SOURCE: histogram 64-bin + temporal adaptation], O [SOURCE: EyeAdaptation 1x1x1 compute, reads luminance mip chain], H [SOURCE: histogram 64-bin, percentile clipping, multiple metering modes]. F: N/A (application-driven). |
| General realism importance | High -- handles dynamic range changes automatically |
| Target-specific importance | High -- outdoor quarry to cave interior transitions; dawn/dusk time-of-day changes |
| Prerequisites | HDR scene color, previous-frame exposure value |
| Hidden dependencies | Temporal adaptation speed must be tuned; too fast causes pumping, too slow causes clipping. F deliberately leaves this to the application. |
| Cost characteristics | GPU: histogram compute or mip reduction, negligible. |
| Quality cliff | Without auto-exposure, scenes clip in HDR or go dark when entering shadows |
| Confidence | High |
| Confidence rationale | 4/5 engines built-in (G, U, O, H). F provides math utilities only. |

### 11.3 Tonemapping

| Field | Content |
|-------|---------|
| Technique name | Tonemapping Operators |
| Category | **Essential** |
| Engines that use it | G [SOURCE: Linear, Reinhard, Filmic, ACES, AgX], F [SOURCE: ACESLegacy, ACES, Filmic, PBR Neutral, AgX, GT7, Generic, Linear], U [SOURCE: filmic tonemapper, custom ACES-inspired], O [SOURCE: ACES, Reinhard, ACES Fitted, Filmic, Passthrough], H [SOURCE: None, Neutral, ACES Filmic, Custom, External LUT] |
| General realism importance | Very high -- maps HDR to display range; wrong tonemapper ruins the image |
| Target-specific importance | Very high -- ACES or PBR Neutral for correct highlight handling on sunlit rock |
| Prerequisites | HDR color buffer, exposure value |
| Hidden dependencies | Reinhard crushes highlights (per project CLAUDE.md -- never use). ACES shifts hues. PBR Neutral is hue-stable. |
| Cost characteristics | GPU: single fullscreen pass with LUT lookup, negligible. |
| Quality cliff | Wrong tonemapper choice causes highlight clipping or hue shift |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 11.4 Color Grading (3D LUT)

| Field | Content |
|-------|---------|
| Technique name | Color Grading |
| Category | **Essential** |
| Engines that use it | G [SOURCE: BCS + optional 3D/1D LUT], F [SOURCE: 32^3 RGBA16F LUT with full pipeline], U [SOURCE: 3D LUT baked at runtime], O [SOURCE: HDRColorGrading + LutGeneration + LookModificationTransform], H [SOURCE: full HDR grading in ACES spaces, baked into 3D LUT] |
| General realism importance | High -- artistic control over final image |
| Target-specific importance | Medium -- important for mood (dusty quarry, golden hour) but not a technical differentiator |
| Prerequisites | Tonemapping pipeline |
| Hidden dependencies | F bakes entire grading pipeline into LUT at creation time (not per-frame) |
| Cost characteristics | GPU: single 3D LUT lookup, negligible. |
| Quality cliff | N/A |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 11.5 Depth of Field

| Field | Content |
|-------|---------|
| Technique name | Depth of Field |
| Category | **Common** |
| Engines that use it | G [SOURCE: bokeh DOF compute or raster], F [SOURCE: multi-pass physically-based DOF], U [SOURCE: cinematic DOF procedural bokeh], O [SOURCE: tile-based DOF, 6 sub-passes], H [SOURCE: DOF after TAA, before motion blur] |
| General realism importance | Medium -- cinematic effect |
| Target-specific importance | Low -- RTS camera is typically in sharp focus across the scene; DOF would blur the strategic view |
| Prerequisites | Depth buffer, camera parameters |
| Hidden dependencies | None significant |
| Cost characteristics | GPU: multi-pass, moderate to expensive. |
| Quality cliff | N/A for RTS |
| Confidence | High |
| Confidence rationale | 5/5 engines. All source-verified. |

### 11.6 Motion Blur

| Field | Content |
|-------|---------|
| Technique name | Motion Blur |
| Category | **Optional** |
| Engines that use it | U [SOURCE: per-object + camera, velocity buffer], O [SOURCE: tile-based multi-pass compute], H [SOURCE: per-object + camera, after DOF]. G: N/A. F: N/A. |
| General realism importance | Medium -- cinematic motion effect |
| Target-specific importance | Low -- RTS camera is typically static or slowly panning; per-object motion blur on workers could add visceral feel but is not essential |
| Prerequisites | Velocity buffer / motion vectors |
| Hidden dependencies | G and F have no motion blur, confirming it is optional |
| Cost characteristics | GPU: fullscreen tile-based pass, moderate. |
| Quality cliff | N/A for RTS |
| Confidence | High |
| Confidence rationale | 3/5 engines (U, O, H). G and F absent. |

### 11.7 Spatial Anti-Aliasing (FXAA / SMAA)

| Field | Content |
|-------|---------|
| Technique name | Spatial AA (FXAA / SMAA) |
| Category | **Common** |
| Engines that use it | G [SOURCE: FXAA in tonemap + SMAA post-tonemap], F [SOURCE: FXAA post-LDR], U [SOURCE: SMAA experimental in 5.7], O [SOURCE: SMAA disabled by default, pre-TAA], H [SOURCE: FXAA final + SMAA alternative to TAA] |
| General realism importance | Medium -- fallback AA when TAA unavailable |
| Target-specific importance | Low -- TAA is strongly preferred; spatial AA is a fallback only |
| Prerequisites | LDR color buffer (FXAA) or edge detection buffers (SMAA) |
| Hidden dependencies | FXAA blurs the image. SMAA preserves sharpness better. |
| Cost characteristics | GPU: single fullscreen pass, cheap. |
| Quality cliff | Without any AA, sub-pixel geometry shimmers visibly |
| Confidence | High |
| Confidence rationale | 5/5 engines have at least one spatial AA. All source-verified. |

---

## 12. Stressed Scene Handling

### 12.1 Volumetric Fog

| Field | Content |
|-------|---------|
| Technique name | Volumetric Fog (froxel-based) |
| Category | **Common** |
| Engines that use it | G [SOURCE: froxel compute 128^3, temporal filtering, GI integration], U [SOURCE: froxel injection + scattering + integration, temporal reprojection, particle injection], H [SOURCE: froxel 240x135x64, volume voxelization + volumetric lighting]. F: distance/height fog only. O: height-based DeferredFog disabled by default. |
| General realism importance | High -- atmospheric depth and god rays |
| Target-specific importance | High -- quarry dust, morning mist, atmospheric depth at RTS distance. Sells the "outdoor industrial" atmosphere. |
| Prerequisites | 3D texture allocation, light/shadow data, temporal history |
| Hidden dependencies | Temporal reprojection causes trails on fast-moving lights (U warns about flashlights/muzzle flashes). F and O lack true volumetric fog. |
| Cost characteristics | GPU: 3D texture compute passes, moderate. Memory: 3D texture (H: 240x135x64 default). |
| Quality cliff | Coarse voxelization (64 slices) causes visible aliasing at fog boundaries |
| Confidence | High |
| Confidence rationale | 3/5 engines have froxel volumetric fog (G, U, H). F has simple fog. O has height-based only. |

### 12.2 Decal System

| Field | Content |
|-------|---------|
| Technique name | Decal System |
| Category | **Common** |
| Engines that use it | G [SOURCE: cluster-indexed projected decals, per-fragment in forward], U [SOURCE: DBuffer decals after PrePass, modify G-buffer], O [SOURCE: tile-culled decals treated as light type], H [SOURCE: DBuffer after depth prepass, Surface Gradients for normals]. F: N/A. |
| General realism importance | Medium -- surface detail without geometry |
| Target-specific importance | High -- chisel marks on rock, tool damage patterns, terrain modification marks. Decals project impact detail without modifying geometry. |
| Prerequisites | Depth buffer (for projection), DBuffer targets (U, H) or cluster system (G, O) |
| Hidden dependencies | U and H require depth prepass for decal-receiving materials. H's Surface Gradients enable proper normal accumulation. |
| Cost characteristics | GPU: per-decal screen coverage. DBuffer approach (U, H) is bandwidth-heavy but decoupled from lighting. |
| Quality cliff | Decal stretching on surfaces nearly parallel to projection direction |
| Confidence | High |
| Confidence rationale | 4/5 engines (G, U, O, H). F has no decal system. |

### 12.3 Transparency (Back-to-Front Sorted)

| Field | Content |
|-------|---------|
| Technique name | Transparency Handling |
| Category | **Essential** |
| Engines that use it | G [SOURCE: alpha-sorted RENDER_LIST_ALPHA], F [SOURCE: blended pass, sorted by ~distanceBits], U [SOURCE: forward translucency, back-to-front per object, no OIT], O [SOURCE: TransparentPass KeyThenReverseDepth], H [SOURCE: pre-refraction + refraction + transparent passes with color pyramid] |
| General realism importance | Medium -- required for glass, water, particles |
| Target-specific importance | Medium -- water puddles, dust particles, glass windows in buildings |
| Prerequisites | Depth buffer, back-to-front sorting |
| Hidden dependencies | No engine has OIT in default path. All have sorting artifacts with intersecting transparent objects. |
| Cost characteristics | GPU: per-fragment lighting (forward) with overdraw multiplier. |
| Quality cliff | Intersecting transparent objects produce sorting artifacts in all 5 engines |
| Confidence | High |
| Confidence rationale | 5/5 engines use back-to-front sorting. No OIT in any default path. |

### 12.4 Camera-Relative Rendering

| Field | Content |
|-------|---------|
| Technique name | Camera-Relative Rendering |
| Category | **Common** |
| Engines that use it | U [SOURCE: Large World Coordinates with double precision], H [SOURCE: default, all coordinates translated relative to camera]. G: N/A. F: N/A. O: N/A. |
| General realism importance | Low at small scale; essential at large scale |
| Target-specific importance | Very high -- large world map means coordinates far from origin; float precision loss causes vertex jittering at distance without camera-relative rendering |
| Prerequisites | Transform pipeline modification to subtract camera position before GPU submission |
| Hidden dependencies | Must be applied consistently across all shaders and passes |
| Cost characteristics | CPU: matrix adjustment per frame, negligible. |
| Quality cliff | Without it, objects jitter visibly beyond ~5km from origin |
| Confidence | High |
| Confidence rationale | 2/5 engines (U, H). Both source-verified. |

---

## Summary A: "Essential for Our Target" Shortlist

Techniques specifically important for high-end visceral realism at RTS/isometric distance (quarry, workers, geological materials), ranked by impact:

### Tier 1 -- Non-Negotiable for the Target

1. **SSAO** -- At RTS distance, ambient occlusion is the primary depth cue. Without it, stacked rocks look flat, workers appear to hover, and tool contact reads as fake. Every engine implements it. The difference between "with AO" and "without AO" is larger than almost any other single technique at this camera distance.

2. **Cook-Torrance GGX BRDF + Energy Compensation** -- Geological materials (granite, shale, sandstone) have distinctive roughness profiles. GGX with multiscatter correction makes rough surfaces look correct at all angles. Without it, rock looks like painted plastic.

3. **Cascaded Shadow Maps + PCSS Filtering** -- Directional sun shadows with contact-hardening penumbra ground every object in the scene. At RTS distance, shadow detail communicates terrain shape. PCSS makes shadows physically believable (sharp near contact, soft at distance). 4/5 engines support PCSS.

4. **TAA / Temporal Upscaling** -- RTS scenes are fill-rate heavy with sub-pixel detail at distance. TAA resolves distant worker edges, thin debris, and tool glints. Temporal upscaling enables rendering at lower resolution without visible quality loss. Also required to denoise PCSS, SSR, and stochastic GI.

5. **Real-Time Diffuse GI** -- Bounced light in quarry crevices, under overhangs, between stacked blocks. GI transforms flat-lit scenes into believable environments. At RTS distance, the ambient fill in shadowed areas is clearly visible. 4/5 engines have some form of real-time GI.

6. **IBL (Split-Sum)** -- Baseline ambient and environment specular. Without it, shadowed areas are black. The foundation that every other lighting system builds on.

### Tier 2 -- Major Quality Contributors

7. **GPU Culling + HZB** -- Dense RTS scenes with hundreds of objects and significant overdraw. GPU occlusion culling prevents wasted shading. Only 2/5 engines have this, but both target high-end (U, H).

8. **GPU Instancing** -- 128 workers with identical meshes, repeated building blocks, terrain features. Instancing is the fundamental performance enabler for this content.

9. **Light Culling Structure** -- Many light sources (torches, fires, emissive materials) in a quarry. Clustered/tiled culling prevents per-fragment cost from scaling with total light count.

10. **Volumetric Fog** -- Quarry dust, morning mist, atmospheric depth. Communicates scale and atmosphere at RTS distance. 3/5 engines have froxel-based volumetric fog.

11. **Screen-Space Reflections** -- Wet rock, polished stone, water puddles. SSR provides dynamic reflections that static probes cannot. Important for "visceral" material feel.

12. **Contact Shadows** -- Small-scale shadow detail where shadow maps lack resolution: rock crevices, tool edges against stone, worker feet on ground. 3/5 engines have this.

13. **Decal System** -- Chisel marks, tool damage, terrain modification. Projects impact detail without geometry modification. 4/5 engines support decals.

14. **Bloom** -- Sun glinting off rock faces, fire glow, hot metal. Communicates brightness at distance. All 5 engines implement bloom.

### Tier 3 -- Important Supporting Techniques

15. **Camera-Relative Rendering** -- Large world map requires this to prevent vertex jittering at distance. Only 2/5 engines have it, but both target large worlds.

16. **Physical Light Units** -- Correct relative intensities between sun, torches, and emissives. Without physical units, balancing light sources is manual and fragile.

17. **Shadow Caching** -- Static geological features (cliff faces, quarry walls) benefit enormously from cached shadows. Near-zero runtime cost for persistent world.

18. **Motion Vectors** -- 128 moving workers need per-object motion vectors or TAA ghosts them all. 4/5 engines have per-object MV.

19. **Auto Exposure** -- Outdoor-to-cave transitions, dawn/dusk. Handles dynamic range automatically. 4/5 engines have built-in auto-exposure.

---

## Summary B: "Supporting Infrastructure That Enables Everything Else"

Non-visible systems ranked by how many visible techniques depend on them:

### 1. Depth Pre-Pass
**Dependents:** SSAO, SSIL, SSR, contact shadows, HZB, light culling (depth bounds), volumetric fog (depth integration), decals (projection), GI buffer mode
**Count:** 9+ visible techniques
**Priority:** Must be first geometry pass. All 5 engines implement it.

### 2. Motion Vectors
**Dependents:** TAA, temporal upscaling (TSR/FSR2), motion blur, SSR temporal denoising, SSGI temporal denoising, MegaLights temporal accumulation, GPU occlusion culling (previous-frame reprojection)
**Count:** 7+ temporal systems
**Priority:** Without motion vectors, the entire temporal stack degrades. F's camera-only approach is the weakest link.

### 3. Render Graph / Frame Graph
**Dependents:** All passes (resource lifetime management, barrier insertion, async compute scheduling, memory aliasing)
**Count:** Every pass in the pipeline
**Priority:** Not directly visible but enables efficient execution of the entire pipeline. 4/5 engines have declarative graphs.

### 4. DFG / BRDF LUT
**Dependents:** Energy compensation, IBL split-sum approximation, all indirect specular
**Count:** 3+ visible techniques
**Priority:** Single 128x128 texture that the entire PBR pipeline depends on. All 5 engines compute it.

### 5. Hierarchical Z-Buffer (HZB) / Depth Pyramid
**Dependents:** GPU occlusion culling, SSR hierarchical ray march, SSGI, contact shadows, Nanite two-pass culling
**Count:** 5+ techniques
**Priority:** Only U and H build HZB. Absence in G, F, O limits their screen-space effect quality.

### 6. Light Culling Data (Cluster/Tile/Froxel Buffers)
**Dependents:** All direct lighting evaluation, volumetric fog light contribution, transparent lighting
**Count:** 3+ passes
**Priority:** All 5 engines build light culling data. Format varies (G: bitmask SSBO, F: UBO, O: structured buffer, H: tile+cluster lists).

### 7. Previous-Frame Color Buffer
**Dependents:** SSR (all engines), SSIL/SSGI (G, H), TAA (all), temporal upscaling
**Count:** 4+ techniques
**Priority:** Persisted across frames. First frame has no history (SSR/SSGI produce no result).

### 8. Shadow Atlas / Page Table
**Dependents:** All shadow sampling, fullscreen shadow buffer, volumetric fog shadow integration
**Count:** 3+ techniques
**Priority:** Management strategy varies enormously: G uses quadrant-subdivided atlas, F uses 2D array, U uses virtual pages, O uses D32 arrays, H uses per-type atlases.

### 9. G-Buffer / Split Auxiliary Buffers
**Dependents:** Deferred lighting (U, H), screen-space effects consuming normals/roughness (all), GI integration, reflection probes
**Count:** 5+ techniques
**Priority:** Forward engines (G, F, O) export partial auxiliary buffers from depth prepass or forward pass. Deferred engines (U, H) have full G-buffers. The data is needed regardless of pipeline architecture.

### 10. Jitter Pattern (Halton 2,3)
**Dependents:** TAA, temporal upscaling, PCSS temporal noise, SSR jitter, all stochastic effects relying on temporal accumulation
**Count:** 5+ temporal systems
**Priority:** Simple to implement (Halton sequence) but must be applied consistently to projection matrix. All engines with TAA use Halton(2,3).
