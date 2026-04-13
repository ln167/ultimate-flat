# Phase 3: Technique Classification

```
Phase:          3 (Final Deliverables)
Scope:          Definitive classification of rendering techniques with target-specific analysis
Target:         High-end visceral realism at RTS/isometric distance
Sources:        synthesis-classification.md, synthesis-realism.md, synthesis-architecture.md (Phase 2)
Engines:        Godot 4.6.2 (G), Filament v1.70.2 (F), Unreal 5.7 (U), O3DE 25.10.2 (O), Unity HDRP 6.3 LTS (H)
Date:           2026-04-02
```

---

## Classification Legend

| Category | Meaning |
|----------|---------|
| **Essential** | All or most engines use it. Quality suffers visibly without it. |
| **Common** | Most engines have it, but some achieve good results without it. |
| **Optional** | Available in some engines; nice-to-have but not required for baseline quality. |
| **Engine-specific** | Only one engine does it this way. Deliberate divergence. |
| **Emerging** | Newer technique, not yet widely adopted, but promising. |
| **Infrastructure** | Not directly visible but prerequisite for visible results. |

**Provenance Tags:**
- [CONVERGENT] -- Multiple engines independently arrived at the same solution
- [ORIGINATED: engine] -- Appears to originate from one engine
- [UNIQUE: engine] -- Only found in one engine
- [ACADEMIC] -- From published research
- [UNCLEAR-ORIGIN] -- Common in industry, origin unclear

---

## Full Classification Table

### 1. Pipeline Infrastructure

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 1.1 | Render Graph / Frame Graph | Essential | F, U, O, H (G has barrier-only) | Low | Medium | Explicit sync GPU API | All pass code must declare usage upfront | CPU: graph compile/frame. GPU: enables memory aliasing | N/A | HIGH: 4/5 declarative | [ACADEMIC] |
| 1.2 | Depth Pre-Pass | Essential | G, F, U, O, H (all 5) | Medium | High | None (first geometry pass) | Alpha-test materials force fragment execution in prepass | GPU: vertex-dominated | Disabling normal output degrades all SS effects | HIGH: 5/5 | [CONVERGENT] |
| 1.3 | Pipeline Configuration | Infrastructure | G, F, U, O, H (all 5) | Low | Medium | Render graph or pass management | Data-driven (O JSON, H Volumes) needs tooling | CPU only | N/A | HIGH: 5/5 | [CONVERGENT] |

### 2. Geometry and Visibility

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 2.1 | CPU Frustum Culling | Essential | G, F, U, O, H (all 5) | Low | High | AABB per object | G/F brute-force O(n); spatial tree needed at scale | CPU: O(n) or O(log n) | N/A | HIGH: 5/5 | [CONVERGENT] |
| 2.2 | GPU Occlusion Culling (HZB) | Common | U, H | Medium | Very High | HZB / Depth Pyramid, previous-frame depth | One-frame visibility lag for appearing objects | GPU compute: culling + HZB build | Scenes with minimal occlusion see overhead without benefit | HIGH: 2/5 | [ORIGINATED: Unreal] |
| 2.3 | HZB / Depth Pyramid | Infrastructure | U, H | Low | Very High | Depth buffer from prepass | Must rebuild after each rasterization pass | GPU: single compute dispatch, cheap | N/A | HIGH: 2/5 | [UNCLEAR-ORIGIN] |
| 2.4 | Distance-Based LOD | Essential | G, F, U, O, H (all 5) | High | Very High | Multiple LOD meshes | Transitions cause pop; dithered crossfade (H) or TAA needed | CPU: per-object distance check, trivial | Aggressive settings = visible popping | HIGH: 5/5 | [CONVERGENT] |
| 2.5 | Virtual Geometry (Nanite) | Engine-specific | U only | Very High | Very High | Cluster DAG, GPU compute rasterizer, VisBuffer | Skeletal experimental; WPO poor; translucent excluded | GPU: 1-3ms typical | Imposter at ~12x12 px; WPO disables optimizations | HIGH: 1/5 | [UNIQUE: Unreal] |
| 2.6 | Visibility Buffer | Engine-specific | U only | Medium | High | Virtual geometry, compute material dispatch | Material classification pass needed | Memory: 8 bytes/pixel | N/A | HIGH: 1/5 | [UNIQUE: Unreal] |
| 2.7 | GPU Instancing | Essential | G, F, U, O, H (all 5) | Medium | Very High | Instance buffer with transforms | H: SRP Batcher incompatible; O: disabled by default | CPU: reduced draw calls. GPU: single draw per mesh | N/A | HIGH: 5/5 | [CONVERGENT] |
| 2.8 | GPU-Driven Rendering | Emerging | U, H | High | Very High | Compute, structured buffers, draw indirect | Requires restructuring submission to indirect | CPU: dramatically reduced. GPU: compute culling/dispatch | N/A | HIGH: 2/5 | [ORIGINATED: Unreal] |
| 2.9 | Draw Call Batching | Essential | G, F, U, O, H (all 5) | Medium | High | Material/shader sorting | F's 64-bit key is most sophisticated | CPU: sort cost. GPU: reduced state changes | N/A | HIGH: 5/5 | [CONVERGENT] |
| 2.10 | Compute Skinning | Essential | G, F, U, O, H (all 5) | Medium | High | Bone hierarchy, vertex weights | MV for skinned meshes needs previous-frame bones | GPU: O(vertices x bones_per_vertex) | N/A | HIGH: 5/5 | [CONVERGENT] |

### 3. Materials and Shading

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 3.1 | Cook-Torrance GGX BRDF | Essential | G, F, U, O, H (all 5) | Very High | Very High | Roughness/metallic params | G/F use different V terms (Hammon vs Smith-GGX) | GPU: ~15-20 ALU/light/fragment | Without GGX, specular wrong on rough surfaces | HIGH: 5/5 | [ACADEMIC] |
| 3.2 | Energy Compensation | Essential | G, F, U, O, H (all 5) | High | High | DFG/BRDF LUT | None beyond LUT | GPU: single LUT lookup, negligible | Rough metals/dielectrics lose energy visibly | HIGH: 5/5 | [ACADEMIC] |
| 3.3 | DFG / BRDF LUT | Infrastructure | G, F, U, O, H (all 5) | Low | Medium | None (computed at init) | Changing BRDF invalidates LUT | Memory: ~128KB | N/A | HIGH: 5/5 | [ACADEMIC] |
| 3.4 | Clear Coat | Common | G, F, U, O, H (all 5) | Medium | Low | Second GGX lobe | G non-energy-conserving (known gap) | GPU: ~10 extra ALU | N/A | HIGH: 5/5 | [CONVERGENT] |
| 3.5 | SSS (Screen-Space) | Common | G, U, O, H (full); F (wrap approx) | High (organic) | Low | Separate diffuse buffer, diffusion profiles | Screen-space underestimates at silhouettes | GPU: fullscreen blur pass | Halo at depth discontinuities | HIGH: 5/5 | [ACADEMIC] |
| 3.6 | Shader Permutation System | Infrastructure | G, F, U, O, H (all 5) | Low | Medium | Shader compilation pipeline | Variant explosion = long compile + memory | Disk: shader cache. CPU: compilation | Too few = branching; too many = explosion | HIGH: 5/5 | [CONVERGENT] |

### 4. Direct Lighting

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 4.1 | Light Culling (Clustered/Tiled/Froxel) | Essential | G, F, U, O, H (all 5) | High | Very High | Depth buffer, light list | F: 256 hard limit. G: 512 shared | F: CPU. Others: GPU compute | Exceeding limit = lights dropped silently | HIGH: 5/5 | [CONVERGENT] |
| 4.2 | Physical Light Units | Common | F, U, O, H | High | High | Calibrated exposure pipeline | Requires pre-exposure for HDR precision | Zero additional cost | Without: manual tuning per light, fragile | HIGH: 4/5 | [CONVERGENT] |
| 4.3 | Pre-Exposure | Common | F, U, H | Medium | Medium | Previous-frame exposure | One-frame latency | GPU: single multiply, negligible | Without: highlight clipping in R11G11B10F | HIGH: 3/5 | [UNCLEAR-ORIGIN] |
| 4.4 | Area Lights | Common | U, O, H | High | Medium | LTC, representative point, or stochastic | U MegaLights needs HWRT for area shadow | GPU: 2-5x punctual per light (LTC) | Point-source = unnaturally sharp highlights on large emitters | HIGH: 3/5 | [ACADEMIC] |
| 4.5 | Stochastic Light Sampling | Engine-specific | U only | High (many-light) | High | HWRT, temporal accumulation | Noisy without temporal; requires TSR/TAA | GPU: 1-4ms fixed budget | Too few rays = visible noise | HIGH: 1/5 | [UNIQUE: Unreal] |

### 5. Shadows

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 5.1 | CSM | Essential | G, F, U, O, H (all 5) | Very High | Very High | Directional light, geometry re-render | Cascade transitions need blending or PCSS | GPU: geometry per cascade | Too few cascades = mid-distance resolution drop | HIGH: 5/5 | [CONVERGENT] |
| 5.2 | Shadow Filtering: PCF | Essential | G, F, H (primary/fallback) | High | High | Shadow map, comparison sampler | Needs TAA jitter to resolve noise (G, F) | GPU: 1-4 samples, very cheap | Hard shadows (1-tap) look unrealistic | HIGH: 3/5 primary | [CONVERGENT] |
| 5.3 | Shadow Filtering: PCSS | Common | G, F, U, H | High | Very High | Shadow map, blocker search | Very noisy without TAA; F/G jitter with TAA frame count | GPU: 16-32 samples/fragment | Drops to hard PCF without PCSS -- immediately visible | HIGH: 4/5 | [ACADEMIC] |
| 5.4 | Virtual Shadow Maps | Engine-specific | U only | Very High (large scale) | Very High | Nanite, virtual memory paging | Page pool overflow with dynamic lights; ~10MB receiver masks | GPU: near-zero cached static; 1-5ms+ dynamic | Page pool overflow = shadow loss | HIGH: 1/5 | [UNIQUE: Unreal] |
| 5.5 | ESM | Engine-specific / Optional | O (primary), F (alternative) | Medium | Low | Separate moment buffer | Light bleeding artifacts | GPU: cheap lookup, extra pass for moment buffer | Light bleeding at shadow edges near thin geometry | HIGH: 2/5 | [ACADEMIC] |
| 5.6 | Fullscreen Shadow Buffer | Common | U, O, H | Medium | Medium | Shadow maps, depth buffer | O: depth-aware blur for edge preservation | GPU: fullscreen pass, cheap | N/A | HIGH: 3/5 | [UNCLEAR-ORIGIN] |
| 5.7 | Contact Shadows | Common | U, F (SSCT), H | Medium | High | Depth buffer | H: single light only | GPU: screen-space ray march, moderate | Screen-space: off-screen occluders missed | HIGH: 3/5 | [UNCLEAR-ORIGIN] |
| 5.8 | Shadow Caching | Common | G, U, H | Low (perf) | High | Dirty tracking per object | Incorrect invalidation = stale shadows | GPU: zero for cached static | Stale/phantom shadows if invalidation wrong | HIGH: 3/5 | [CONVERGENT] |

### 6. Diffuse Global Illumination

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 6.1 | IBL (Split-Sum) | Essential | G, F, U, O, H (all 5) | Very High | Very High | Pre-filtered cubemap, DFG LUT | Single IBL = incorrect for spatially-varying scenes | GPU: per-fragment cubemap + SH, constant | Without IBL = black shadows; IBL-only = flat scenes | HIGH: 5/5 | [ACADEMIC] |
| 6.2 | Real-Time Diffuse GI | Common | G, U, O, H | Very High | Very High | Per-engine: SDF volumes (G), Surface Cache (U), RT hardware (O), depth+color history (H) | G: multi-frame convergence. U: temporal-dependent. O: hard RT requirement. H: screen-space limited. | GPU: 1-5ms engine-dependent | G: camera cuts. U: low-quality splotchy. O: no GI without RT. H: off-screen misses. | HIGH: 4/5 | Various |
| 6.3 | Baked GI (Lightmaps/APV) | Common | G, U, H | High (static) | Low | UV2 lightmap coords, baking pipeline | Cannot represent dynamic changes; quarrying invalidates baked data | GPU: single lookup, very cheap | Dynamic objects receive incorrect lighting from stale data | HIGH: 3/5 | [CONVERGENT] |
| 6.4 | Screen-Space GI (SSIL/SSGI) | Common | G, U, H | Medium | Medium | Previous frame color, depth, normals | One-frame latency; off-screen bounces missed | GPU: fullscreen ray march, moderate | Screen-space: camera turn reveals areas with no GI | HIGH: 3/5 | [ACADEMIC] |
| 6.5 | Surface Cache (Lumen) | Engine-specific | U only | High | High | Mesh card atlas, atlas management | Resolution limited; small emissives cause noise | GPU: atlas lookups. Memory: dozens MB | Low resolution = blurry GI; small emissives = noise | HIGH: 1/5 | [UNIQUE: Unreal] |

### 7. Specular Reflections

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 7.1 | SSR | Essential | G, F, U, O, H (all 5, O disabled default) | Very High | High | Previous frame color, depth, normals (HZB preferred) | Fails at screen edges, behind camera, high roughness. One-frame latency. | GPU: ray march per reflective pixel, moderate-expensive | Screen-space: turning reveals areas with no reflection | HIGH: 5/5 | [ACADEMIC] |
| 7.2 | Reflection Probes | Essential | G, U, O, H (F: single global IBL) | High | Medium | Cubemap capture pipeline, parallax correction | Manual placement. F: no probes = single-env only | GPU: cubemap lookup, cheap | Without probes: reflections fall through to sky only | HIGH: 4/5 | [CONVERGENT] |
| 7.3 | Hardware RT Reflections | Emerging | U, O, H | High | Medium | BLAS/TLAS, RT-capable GPU | U Hit Lighting very expensive; Surface Cache practical | GPU: RT trace per pixel, expensive | Without RT: SSR misses off-screen reflectors | HIGH: 3/5 | [ACADEMIC] |

### 8. Ambient Occlusion

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 8.1 | SSAO | Essential | G, F, U, O, H (all 5) | Very High | Very High | Depth buffer (linear preferred), optional normals | Half-res can miss small details. Needs bilateral blur. | GPU: 7-32 samples/pixel + blur | Low (7) to Ultra (32) is visible step. Half-res halos. | HIGH: 5/5 | [ACADEMIC] |
| 8.2 | Multi-Bounce AO / Specular AO | Common | F, H (explicit); U (Lumen implicit) | Medium | Medium | AO buffer, bent normals (optional) | F has most complete: 4 separate techniques | GPU: negligible over standard AO | Without: corners appear unnaturally dark | HIGH: 2/5 explicit | [ACADEMIC] |

### 9. IBL / Environment

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 9.1 | Split-Sum IBL | Essential | G, F, U, O, H (all 5) | Very High | Very High | DFG LUT, pre-filtered cubemap mips | Roughness-to-LOD mapping varies (F: quadratic fit) | GPU: cubemap + LUT lookup, negligible | N/A | HIGH: 5/5 | [ACADEMIC] |
| 9.2 | SH Diffuse Irradiance | Common | F, G, H | Medium | Medium | SH coefficient computation | Banding artifacts with sharp lighting (low-order SH) | GPU: dot product with 9 coefficients | L1 SH cannot represent hard edges -- ringing | HIGH: 3/5 | [ACADEMIC] |

### 10. Temporal Systems

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 10.1 | TAA | Essential | G, F, U, O, H (all 5; O disabled default) | Very High | Very High | Motion vectors, jitter, history buffer | Ghosting without per-pixel MV (F). O disabled default. | GPU: fullscreen ~10-15 samples. Memory: history buffer. | Disabled TAA + stochastic effects = noise everywhere | HIGH: 5/5 | [ACADEMIC] |
| 10.2 | Temporal Upscaling | Common | G (FSR2), F (TAA upscale), U (TSR), H (DLSS) | Medium | High | TAA infra, motion vectors, sub-pixel jitter | Below ~50% res = blurriness/instability (U TSR) | GPU: 1-2ms for TSR; enables 50-75% res render | Very low input res = visible blur + temporal instability | HIGH: 4/5 | [UNCLEAR-ORIGIN] |
| 10.3 | Motion Vectors | Infrastructure | G, U, O, H (per-object); F (camera-only) | High | Very High | Previous-frame transforms per object | F's lack = most significant temporal limitation | GPU: re-render motion objects. Memory: RG16F/pixel | Without MV: all dynamic objects ghost | HIGH: 4/5 | [CONVERGENT] |
| 10.4 | Ghosting Mitigation | Essential | G, F, U, O, H (all 5) | Very High | Very High | TAA, motion vectors, neighborhood statistics | U history resurrection unique and effective | GPU: negligible within TAA pass | Aggressive clamping reduces ghosting but increases shimmer | HIGH: 5/5 | [CONVERGENT] |
| 10.5 | History Resurrection | Engine-specific | U only | Medium | Medium | Multiple history frames as Texture2DArray | Additional memory for multiple history frames | Memory: 2x+ output res for array. GPU: additional checks. | N/A | HIGH: 1/5 | [UNIQUE: Unreal] |

### 11. Post-Processing

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 11.1 | Bloom | Essential | G, F, U, O, H (all 5) | High | High | HDR color buffer | H: energy-conserving needs physical lighting. U: FFT enables artistic effects. | GPU: multi-pass mip chain, moderate | Excessive = washed out; insufficient = flat bright sources | HIGH: 5/5 | [CONVERGENT] |
| 11.2 | Auto Exposure | Essential | G, U, O, H (built-in); F (app-driven) | High | High | HDR scene color, previous-frame exposure | Too fast = pumping; too slow = clipping | GPU: histogram/mip reduction, negligible | Without: scenes clip or go dark at light changes | HIGH: 4/5 built-in | [CONVERGENT] |
| 11.3 | Tonemapping | Essential | G, F, U, O, H (all 5) | Very High | Very High | HDR color, exposure value | Reinhard crushes highlights. ACES shifts hues. PBR Neutral is hue-stable. | GPU: single fullscreen LUT lookup, negligible | Wrong tonemapper = highlight clipping or hue shift | HIGH: 5/5 | [CONVERGENT] |
| 11.4 | Color Grading (3D LUT) | Essential | G, F, U, O, H (all 5) | High | Medium | Tonemapping pipeline | F bakes entire pipeline into LUT at creation time | GPU: single 3D LUT lookup, negligible | N/A | HIGH: 5/5 | [CONVERGENT] |
| 11.5 | DOF | Common | G, F, U, O, H (all 5) | Medium | Low | Depth buffer, camera params | None significant for target | GPU: multi-pass, moderate-expensive | N/A for RTS | HIGH: 5/5 | [CONVERGENT] |
| 11.6 | Motion Blur | Optional | U, O, H | Medium | Low | Velocity buffer / motion vectors | G and F absent -- confirming optional | GPU: fullscreen tile-based, moderate | N/A for RTS | HIGH: 3/5 | [CONVERGENT] |
| 11.7 | Spatial AA (FXAA/SMAA) | Common | G, F, U, O, H (all 5) | Medium | Low | LDR color (FXAA) or edge buffers (SMAA) | FXAA blurs. SMAA preserves sharpness. | GPU: single fullscreen, cheap | Without any AA: sub-pixel shimmer | HIGH: 5/5 | [CONVERGENT] |

### 12. Stressed Scene Handling

| # | Technique | Category | Engines | General Imp. | Target Imp. | Prerequisites | Hidden Dependencies | Cost | Quality Cliff | Confidence | Provenance |
|---|-----------|----------|---------|-------------|------------|---------------|-------------------|------|--------------|-----------|------------|
| 12.1 | Volumetric Fog (froxel) | Common | G, U, H | High | High | 3D texture, light/shadow data, temporal history | Temporal trails on fast-moving lights (U). F/O lack true volumetric. | GPU: 3D compute passes, moderate | Coarse voxelization (64 slices) = aliasing at fog boundaries | HIGH: 3/5 | [UNCLEAR-ORIGIN] |
| 12.2 | Decal System | Common | G, U, O, H | Medium | High | Depth buffer (projection), DBuffer (U, H) or cluster (G, O) | H: Surface Gradients for proper normal accumulation. U/H: depth prepass required. | GPU: per-decal screen coverage | Stretching on near-parallel surfaces | HIGH: 4/5 | [CONVERGENT] |
| 12.3 | Transparency (sorted) | Essential | G, F, U, O, H (all 5) | Medium | Medium | Depth buffer, back-to-front sort | No OIT in any default path. Sorting artifacts universal. | GPU: per-fragment lighting with overdraw | Intersecting transparent objects = sorting artifacts in all 5 | HIGH: 5/5 | [CONVERGENT] |
| 12.4 | Camera-Relative Rendering | Common | U (LWC), H (default) | Low (small) / Essential (large) | Very High | Transform pipeline modification | Must be consistent across all shaders | CPU: matrix adjustment, negligible | Without: vertex jitter beyond ~5km from origin | HIGH: 2/5 | [CONVERGENT] |

---

## Summary A: "Essential for Our Target" Shortlist

### Tier 1 -- Non-Negotiable for Visceral Realism at RTS Distance

| Rank | Technique | Why Non-Negotiable | Engine Coverage |
|------|-----------|-------------------|-----------------|
| 1 | SSAO | Primary depth cue at RTS distance. Without it, everything looks flat. | 5/5 [CONVERGENT] |
| 2 | Cook-Torrance GGX + Energy Compensation | Geological materials need correct roughness response or they look like plastic. | 5/5 [CONVERGENT] |
| 3 | CSM + PCSS | Sun shadows with contact hardening ground every object and communicate terrain shape. | 5/5 CSM, 4/5 PCSS [CONVERGENT] |
| 4 | TAA + Per-Object Motion Vectors | Sub-pixel detail at distance + denoise stochastic effects + 128 moving workers. | 5/5 TAA, 4/5 MV [CONVERGENT] |
| 5 | Real-Time Diffuse GI | Bounced light in quarry crevices. Transforms flat scenes into believable spaces. | 4/5 [COMMON] |
| 6 | IBL (Split-Sum) | Baseline ambient. Without it, shadowed areas are black. Foundation for all indirect. | 5/5 [CONVERGENT] |

### Tier 2 -- Major Quality Contributors

| Rank | Technique | Why Important | Engine Coverage |
|------|-----------|---------------|-----------------|
| 7 | GPU Culling + HZB | Dense RTS scenes need GPU occlusion culling to prevent wasted shading. | 2/5 [EMERGING] |
| 8 | GPU Instancing | 128 workers, repeated buildings, terrain. Fundamental performance enabler. | 5/5 [CONVERGENT] |
| 9 | Light Culling | Many light sources in quarry. Prevents per-fragment cost scaling with total lights. | 5/5 [CONVERGENT] |
| 10 | Volumetric Fog | Quarry dust, morning mist, atmospheric depth at RTS distance. | 3/5 [COMMON] |
| 11 | SSR | Wet rock, polished stone, water puddles. Dynamic reflections probes cannot provide. | 5/5 [CONVERGENT] |
| 12 | Contact Shadows | Rock crevices, tool edges, worker feet. Fine-scale grounding. | 3/5 [COMMON] |
| 13 | Decals | Chisel marks, tool damage. Surface detail without geometry modification. | 4/5 [COMMON] |
| 14 | Bloom | Sun glint off rock, fire glow. Communicates brightness at distance. | 5/5 [CONVERGENT] |

### Tier 3 -- Important Supporting Techniques

| Rank | Technique | Why Important | Engine Coverage |
|------|-----------|---------------|-----------------|
| 15 | Camera-Relative Rendering | Large world map prevents vertex jitter at distance. | 2/5 [COMMON] |
| 16 | Physical Light Units | Correct sun vs torch vs emissive ratios for outdoor quarry. | 4/5 [COMMON] |
| 17 | Shadow Caching | Static geological features benefit enormously from cached shadows. | 3/5 [COMMON] |
| 18 | Auto Exposure | Outdoor-to-cave transitions, dawn/dusk. | 4/5 [CONVERGENT] |
| 19 | Temporal Upscaling | Fill-rate heavy RTS scenes benefit from rendering at lower internal resolution. | 4/5 [COMMON] |

---

## Summary B: Supporting Infrastructure Ranked by Dependency Count

Non-visible systems ranked by how many visible techniques depend on them:

| Rank | Infrastructure | Dependent Techniques | Count | Priority |
|------|---------------|---------------------|-------|----------|
| 1 | **Depth Pre-Pass** | SSAO, SSIL, SSR, contact shadows, HZB, light culling (depth bounds), volumetric fog, decals, GI | 9+ | Must be first geometry pass. 5/5 engines. |
| 2 | **Motion Vectors** | TAA, temporal upscaling, motion blur, SSR temporal, SSGI temporal, MegaLights temporal, GPU occlusion | 7+ | Without MV, entire temporal stack degrades. |
| 3 | **Render Graph** | All passes (resource lifetime, barriers, async compute, memory aliasing) | All | Not visible but enables efficient execution. 4/5 declarative. |
| 4 | **DFG / BRDF LUT** | Energy compensation, IBL split-sum, all indirect specular | 3+ | Single 128x128 texture that entire PBR depends on. 5/5. |
| 5 | **HZB / Depth Pyramid** | GPU occlusion culling, SSR hierarchical march, SSGI, contact shadows, Nanite culling | 5+ | Only U and H build HZB. Absence limits SS effect quality. |
| 6 | **Light Culling Data** | All direct lighting, volumetric fog light contribution, transparent lighting | 3+ | All 5 engines build it. Format varies. |
| 7 | **Previous-Frame Color** | SSR, SSIL/SSGI, TAA, temporal upscaling | 4+ | Persisted across frames. First frame has no history. |
| 8 | **Shadow Atlas / Page Table** | All shadow sampling, fullscreen shadow buffer, volumetric fog shadows | 3+ | Management varies: atlas (G), array (F), virtual pages (U), per-type (H). |
| 9 | **G-Buffer / Auxiliary Buffers** | Deferred lighting, screen-space effects consuming normals/roughness, GI, probes | 5+ | Forward engines export partial auxiliary buffers from prepass/forward. |
| 10 | **Jitter Pattern (Halton 2,3)** | TAA, temporal upscaling, PCSS noise, SSR jitter, all stochastic effects | 5+ | Simple to implement but must be consistent across projection matrix. |
