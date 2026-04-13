# Phase 3: Realism Decomposition

```
Phase:          3 (Final Deliverables)
Scope:          Per-bucket analysis of what drives visual realism across engines
Target:         High-end visceral realism at RTS/isometric distance
Sources:        synthesis-realism.md, synthesis-classification.md (Phase 2)
Engines:        Godot 4.6.2 (G), Filament v1.70.2 (F), Unreal 5.7 (U), O3DE 25.10.2 (O), Unity HDRP 6.3 LTS (H)
Date:           2026-04-02
```

---

## How to Read This Document

For each realism bucket:
- **What is doing the heavy lifting** identifies the techniques that carry the most perceptual impact.
- **Feature presence** (does the engine have it?) is kept separate from **quality contribution** (how much does it help?) and **robustness** (does it hold up under stress?).
- **General realism** vs **target-specific realism** are always distinguished. A technique can be important for general realism but irrelevant to the RTS/quarry target (e.g., DOF), or vice versa (e.g., SSAO is more critical at RTS distance than in first-person).
- All conclusions are confidence-ranked with evidence basis.

---

## Bucket 1: Geometry Density / LOD / Silhouette Quality

### What Is Doing the Heavy Lifting

Unreal's Nanite (virtual geometry with GPU-driven cluster DAG, sub-pixel error LOD, software + hardware rasterization) is in a category of its own. It eliminates manual LOD authoring entirely and delivers source-quality meshes at any distance with pixel-perfect silhouettes. No LOD pop. No other engine matches this. [ORIGINATED: Unreal] [Confidence: HIGH]

Unity HDRP's GPU Resident Drawer with automatic BRG-based batching and GPU Occlusion Culling (two-phase current+previous depth) is the second-most significant geometry investment. LOD crossfade eliminates pops. [Confidence: HIGH]

The remaining three engines (G, F, O) rely on traditional CPU-driven distance-based LOD. This is adequate for moderate scenes but imposes a hard ceiling on geometric fidelity and artist productivity. [Confidence: HIGH]

### Feature Presence vs Quality Contribution vs Robustness

| Technique | Engines | Quality Contribution | Robustness Under Stress |
|-----------|---------|---------------------|------------------------|
| Virtual Geometry (Nanite) | U only | Extremely high -- eliminates the most universal visual compromise in real-time rendering | Robust for static/skeletal geometry. Experimental for foliage. Poor WPO support. Translucent geometry excluded. |
| GPU Occlusion Culling | U, H | Moderate (performance, not visual) | U: near-zero cost for static scenes (caching). H: overhead on scenes with minimal occlusion. |
| LOD Crossfade (Dithered) | H | Medium -- eliminates pop artifacts | Standard, well-proven |
| Distance-Based LOD | G, F, O, H, U (non-Nanite) | Low-medium -- prevents distant geometry from dominating budget | G: no crossfade, TAA partially masks. F: negative LOD bias for TAA/dynamic res. O: three strategies. |

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| Virtual Geometry | Very High | Very High | Rock quarrying with fracture debris, geological terrain detail, hundreds of objects. Eliminates LOD authoring entirely. |
| GPU Occlusion Culling | Medium | Very High | Dense RTS scenes with massive overdraw from buildings, terrain, workers. GPU culling prevents wasted shading. |
| LOD Crossfade | Medium | High | Many objects at varying distances in RTS view. Pop artifacts break immersion. |
| Distance-Based LOD | High | Very High | RTS camera views objects at many simultaneous distances. |

### Foundational Pillars

GPU culling and instancing are the performance foundation that makes high geometric density affordable. Without them, the CPU becomes the bottleneck before visual quality matters. [Confidence: HIGH]

### Open Unknowns

- Nanite behavior under continuous mesh creation/destruction (fracture debris) is undocumented. [BLOCKING for target architecture decisions]
- GPU Resident Drawer interaction with dynamic mesh registration is underspecified. [IMPORTANT]

---

## Bucket 2: Materials / BRDF

### What Is Doing the Heavy Lifting

Cook-Torrance GGX with energy compensation is universally implemented (5/5 engines) and provides the foundation for all physically-based appearance. The quality differences come from specialized lobes and layering systems that build on this foundation. [CONVERGENT] [Confidence: HIGH]

Unreal's Substrate (principled BSDF slabs with IOR-derived F0) enables arbitrary layered material combinations (wet metal under clear coat, blood on skin) that fixed shading models cannot represent. [ORIGINATED: Unreal] [Confidence: HIGH]

Unity HDRP's material type library (StackLit dual-lobe, Hair Marschner, Fabric cotton/silk, Eye cinematic, AxF measured) provides the broadest range of specialized models. [Confidence: HIGH]

Filament's PBR implementation is the most rigorously documented and precisely correct per-pixel, despite having the fewest specialized lobes. [Confidence: HIGH]

### Feature Presence vs Quality Contribution vs Robustness

| Technique | Engines | Quality Contribution | Robustness |
|-----------|---------|---------------------|------------|
| Cook-Torrance GGX + Energy Comp. | All 5 | Very high -- foundation of all PBR | Universal, well-proven |
| DFG/BRDF LUT (split-sum) | All 5 | High (enables correct IBL specular) | Computed once, never fails |
| Substrate Layering | U only | High for complex materials | 10-30% overhead for complex layers; adaptive GBuffer |
| StackLit Dual-Lobe | H only | High for polished surfaces | Most expensive shader, not default |
| Clear Coat | All 5 | Medium for painted/lacquered surfaces | G is non-energy-conserving (known gap) |
| SSS (screen-space) | G, U, O, H | High for organic materials | Underestimates at silhouettes; halo at depth discontinuities |

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| GGX + Energy Compensation | Very High | Very High | Geological materials (granite, shale, sandstone) have distinctive roughness profiles. Without energy compensation, rough surfaces darken incorrectly. |
| Clear Coat | Medium | Low | Rock and geological materials rarely need clear coat. Relevant for worker equipment only. |
| Substrate/StackLit Layering | High | Low | Quarry materials are single-layer geological substances. Layering matters for characters at close range, not RTS. |
| SSS | High | Low | Stone, metal, and terrain do not need SSS. Could be relevant for worker skin at close zoom. |

### Foundational Pillars

GGX BRDF + energy compensation + DFG LUT form the universal material foundation. Everything else (specialized lobes, layering) builds on this. [CONVERGENT] [Confidence: HIGH]

---

## Bucket 3: Direct Lighting

### What Is Doing the Heavy Lifting

Light culling structures (clustered/tiled/froxel) enable many-light scenes in all five engines. This is the infrastructure that makes direct lighting affordable. [CONVERGENT] [Confidence: HIGH]

Physical light units (lux, candela, lumen) with pre-exposure produce correct lighting ratios automatically. Implemented by F, U, O, H. Godot uses arbitrary intensity units. [CONVERGENT: 4/5] [Confidence: HIGH]

Area lights (U, O, H) produce natural soft highlights and penumbrae that punctual lights cannot match. The visual difference is noticeable on large emitters (fires, forges, rectangle windows). [COMMON] [Confidence: HIGH]

Unreal's MegaLights (stochastic importance sampling with fixed ray budget) is a paradigm shift: cost decoupled from light count, enabling thousands of shadow-casting lights. [ORIGINATED: Unreal] [Confidence: HIGH]

### Feature Presence vs Quality Contribution vs Robustness

| Technique | Engines | Quality Contribution | Robustness |
|-----------|---------|---------------------|------------|
| Light Culling | All 5 | High (enables many lights) | F: 256 hard limit. G: 512 shared cluster elements. Others: effectively unlimited. |
| Physical Light Units | F, U, O, H | High (correct ratios) | Requires calibrated exposure pipeline |
| Pre-Exposure | F, U, H | Medium (prevents HDR precision loss) | One-frame latency |
| Area Lights | U, O, H | High for large emitters | U MegaLights requires temporal accumulation. O: widest type variety (polygon lights). |
| MegaLights | U only | Very high for many-light scenes | Beta in 5.7. Requires temporal stability. Noisy without accumulation. |

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| Light Culling | High | Very High | Quarry with torches, fires, ambient sources needs many lights efficiently. |
| Physical Light Units | High | High | Sun + torches + emissives require correct relative intensities for outdoor quarry. |
| Area Lights | High | Medium | Quarry torches and fires are area emitters, but punctual approximation may suffice at RTS distance. |
| MegaLights | High | High | Many light sources in quarry; fixed cost regardless of count is ideal. |

---

## Bucket 4: Shadows

### What Is Doing the Heavy Lifting

CSM for directional light is universal (5/5 engines). This provides the foundational sun shadow that communicates terrain shape and object placement. [CONVERGENT] [Confidence: HIGH]

PCSS (contact-hardening penumbra) transforms shadow quality from "game" to "cinematic." Implemented by G, F, U (SMRT/penumbra), H. O3DE uses ESM instead (fixed-width soft, no contact hardening). [CONVERGENT: 4/5] [Confidence: HIGH]

Virtual Shadow Maps (U only) provide per-pixel shadows at 16K virtual resolution with indefinite caching for static geometry. Architecturally unique. [ORIGINATED: Unreal] [Confidence: HIGH]

Contact shadows (screen-space depth ray march) capture fine self-shadowing that shadow maps miss. Implemented by U, F (SSCT), H. Critical for small-scale contact grounding. [COMMON: 3/5] [Confidence: HIGH]

### Feature Presence vs Quality Contribution vs Robustness

| Technique | Engines | Quality Contribution | Robustness |
|-----------|---------|---------------------|------------|
| CSM | All 5 | Very high | Visible cascade transitions without blending |
| PCSS | G, F, U, H | Very high (contact hardening) | Noisy without TAA; 16-32 texture samples expensive |
| VSM | U only | Very high for large static scenes | Page pool overflow with many dynamic lights |
| Contact Shadows | U, F, H | Medium (fine-scale grounding) | Screen-space limited; H: single light only |
| Shadow Caching | G, U, H | Performance (not visual) | Incorrect invalidation = stale shadows |
| ESM | O, F | Medium (soft but uniform) | Light bleeding on thin geometry |

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| CSM + PCSS | Very High | Very High | Sun shadows with contact hardening ground every object. At RTS distance, shadow softness communicates depth and scale. |
| Contact Shadows | Medium | High | Rock crevices, tool edges on stone, worker feet on ground. Fine contact detail. |
| Shadow Caching | Low (perf) | High | Persistent geological features are static; caching their shadows is massive savings. |
| VSM | Very High | Very High | Per-pixel shadows at distance for Nanite-detail geology. Cache-friendly for persistent quarry walls. |

---

## Bucket 5: Diffuse Global Illumination

### What Is Doing the Heavy Lifting

This is the highest-impact bucket after geometry. The difference between IBL-only and multi-bounce GI is dramatic and transforms flat-lit scenes into believable spaces. [Confidence: HIGH]

**Ranking by perceptual impact:**
1. Lumen (U): screen probes + surface cache + SDF/HWRT, multi-bounce, responds to destruction. Gold standard.
2. SDFGI (G): cascaded SDF volumes with octahedral probes. No RT requirement. Multi-frame convergence.
3. SSGI (H): screen-space + optional HWRT. Replaces all baked GI when active. Screen-space limited.
4. DiffuseProbeGrid (O): RTXGI-based, high quality but hard RT dependency. Ambient-only without RT.
5. IBL only (F): incorrect for spatially-varying environments. Hard realism ceiling.

### Feature Presence vs Quality Contribution vs Robustness

| Technique | Engines | Quality Contribution | Robustness |
|-----------|---------|---------------------|------------|
| Lumen | U | Extremely high | Noise in low light; temporal-dependent; surface cache resolution limits |
| SDFGI | G | Very high | Multi-frame convergence; camera-cut visible reconvergence |
| SSGI | H | High | Screen-space misses off-screen bounces; replaces (not supplements) baked GI |
| DiffuseProbeGrid | O | High (when available) | No RT hardware = no GI at all (hard cliff) |
| IBL only | F | Low for varying scenes | Incorrect for any spatially-varying environment |
| Baked GI (lightmaps/APV) | G, U, H | High for static scenes | Invalidated by dynamic world modification (quarrying) |

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| Real-time diffuse GI | Very High | Very High | Bounced light in quarry crevices, under overhangs, between stacked blocks. GI makes rock look like rock instead of plastic. |
| Baked GI | High | Low | Dynamic world modification invalidates baked data. Quarrying is continuous. |
| Screen-space GI | Medium | Medium | Color bleeding from visible surfaces; limited by screen coverage at RTS angle. |

### Foundational Pillars

Real-time diffuse GI (any implementation) is the #2 foundational system after SSAO for the target. Without it, quarry scenes lack the light bouncing that communicates geological depth and material interaction. [Confidence: HIGH]

---

## Bucket 6: Specular Reflections

### What Is Doing the Heavy Lifting

SSR (screen-space reflections) is universally high-impact for smooth surfaces and is the most consistent reflection source across engines. All five engines implement some form of SSR. [CONVERGENT] [Confidence: HIGH]

Reflection probes provide the critical fallback where SSR fails (off-screen, behind camera). 4/5 engines have probe systems; Filament has only a single global IBL cubemap. [CONVERGENT: 4/5] [Confidence: HIGH]

Lumen Hit Lighting (U) provides the most noticeable quality jump for mirror-like surfaces by performing full material evaluation at ray hit points. [ORIGINATED: Unreal] [Confidence: HIGH]

### Feature Presence vs Quality Contribution vs Robustness

| Technique | Engines | Quality Contribution | Robustness |
|-----------|---------|---------------------|------------|
| SSR | All 5 | Very high for smooth surfaces | Fails at screen edges, behind camera, high roughness. One-frame latency. O: disabled by default. |
| Reflection Probes | G, U, O, H | High (fallback for SSR miss) | Manual placement burden. Static only without realtime update. |
| Planar Probes | H only | High for flat reflectors | 2D render texture, expensive per probe |
| Lumen Hit Lighting | U only | Very high for mirrors | Very expensive; Surface Cache mode is practical alternative |
| Hardware RT Reflections | U, O, H | High (solves screen-space limits) | RT hardware required. U: included in Lumen budget. |
| GI Specular (SDFGI/VoxelGI) | G only | Medium (unique intermediate fallback) | Lower resolution than SSR but covers off-screen |

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| SSR | Very High | High | Wet rock, polished stone, water puddles in quarry need dynamic reflections. |
| Reflection Probes | High | Medium | Outdoor quarry has limited enclosed spaces; sky reflection often suffices. Indoor buildings need probes. |
| Hardware RT Reflections | High | Medium | Outdoor scenes with mostly sky reflections benefit less than indoor scenes. |

---

## Bucket 7: Atmospheric Effects / Volumetrics

### What Is Doing the Heavy Lifting

Froxel-based volumetric fog (G, U, H) adds significant depth perception and mood. Its absence (O, F) is noticeable in any outdoor or atmospheric scene. [COMMON: 3/5] [Confidence: HIGH]

Physically-based sky atmosphere (O Bruneton LUTs, H PBS, U sky atmosphere) provides correct aerial perspective and sky color that sells outdoor scale. [COMMON: 3/5] [Confidence: HIGH]

Volumetric clouds (U, H) add significant atmospheric realism but are optional for the quarry target where ground-level atmosphere matters more. [Confidence: MEDIUM]

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| Volumetric Fog (froxel) | High | High | Quarry dust, morning mist, atmospheric depth at RTS distance. Sells "outdoor industrial." |
| Physically-based Sky | Medium | Medium | Correct sky color and aerial perspective for outdoor quarry. |
| Volumetric Clouds | Medium | Low | Ground-level quarry view; clouds are background, not focal. |

---

## Bucket 8: Post-Processing / Exposure / Tonemapping

### What Is Doing the Heavy Lifting

Pre-exposure (F, U, H) prevents highlight clamping that would undermine physical lighting. Without it, bright scenes cause precision loss in 16-bit float buffers. [COMMON: 3/5] [Confidence: HIGH]

Auto-exposure with histogram-based adaptation (U, H) handles dynamic range changes smoothly. Simpler mip-reduction approaches (G, O) work but with less precise adaptation. [Confidence: HIGH]

ACES-family tonemapping is available in all engines. AgX (G) and PBR Neutral (F) are modern alternatives that avoid ACES hue shift. [CONVERGENT] [Confidence: HIGH]

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| Pre-Exposure | Medium | Medium | Physical sun + dark cave interiors create extreme dynamic range. |
| Auto Exposure | High | High | Outdoor-to-cave transitions, dawn/dusk time-of-day changes. |
| Tonemapping | Very High | Very High | Correct highlight handling on sunlit rock. Wrong tonemapper ruins the image. |
| Bloom | High | High | Sun glinting off rock, fire glow. Communicates brightness at RTS distance. |
| DOF | Medium | Low | RTS camera is typically in sharp focus across the scene. DOF would blur the strategic view. |
| Motion Blur | Medium | Low | RTS camera is typically static or slowly panning. Optional visceral enhancement. |

---

## Bucket 9: Temporal Stability

### What Is Doing the Heavy Lifting

TAA with per-object motion vectors is the universal foundation (4/5 engines). It resolves sub-pixel detail, denoises stochastic effects, and enables temporal upscaling. [CONVERGENT: 4/5] [Confidence: HIGH]

Neighborhood clamping/clipping is the one universal temporal technique -- all five engines implement it for ghosting mitigation. [CONVERGENT: 5/5] [Confidence: HIGH]

TSR with history resurrection (U) is the most sophisticated temporal system, enabling multi-frame recovery from disocclusion. [ORIGINATED: Unreal] [Confidence: HIGH]

### General vs Target-Specific Importance

| Technique | General Realism | Target Importance | Rationale |
|-----------|----------------|-------------------|-----------|
| TAA | Very High | Very High | Sub-pixel workers, thin debris, tool edges at RTS distance. Also denoises PCSS, SSR, GI. |
| Per-Object Motion Vectors | High | Very High | 128 moving workers require per-object MV or everything ghosts. |
| Temporal Upscaling | Medium | High | Fill-rate heavy RTS scenes benefit from rendering at lower resolution. |
| Ghosting Mitigation | Very High | Very High | Workers against contrasting rock backgrounds will ghost without it. |

---

## Bucket 10: Scene Composition Dependencies

### What Is Doing the Heavy Lifting

Scene composition (how assets, lights, and volumes are arranged) determines the realism ceiling in every engine. But the severity of composition dependency varies:

- U: Least setup-dependent. Nanite, Lumen, VSM, TSR all "just work" without manual configuration.
- H: Moderate. Physical light units require correct values. Volume framework spatially configures environment.
- G: High. SDFGI/VoxelGI/ReflectionProbe nodes require manual placement and configuration.
- O: High. DiffuseProbeGrid requires RT hardware and explicit configuration. SSR and TAA off by default.
- F: Highest. Single IBL cubemap must match the environment. No spatial variation possible.

### Target-Specific Impact

For the quarry target with its dynamic world, automated GI (Lumen, SDFGI) is preferable to baked GI (lightmaps, APV) because quarrying continuously modifies world geometry. Systems that require baking would need constant re-baking as the quarry changes. [Confidence: HIGH]

---

## Cross-Bucket Summary: What Matters Most at RTS Distance

Ranked by perceptual impact at isometric/RTS viewing distance for the quarry target:

1. **SSAO** -- Primary depth cue at distance. [CONVERGENT: 5/5]
2. **Real-time diffuse GI** -- Makes rock look three-dimensional. [COMMON: 4/5]
3. **CSM shadows + PCSS** -- Ground every object, communicate terrain shape. [CONVERGENT: 5/5 CSM, 4/5 PCSS]
4. **TAA + motion vectors** -- Resolve sub-pixel detail, denoise stochastic effects. [CONVERGENT: 4/5]
5. **GGX BRDF + energy compensation** -- Correct material response for geological surfaces. [CONVERGENT: 5/5]
6. **Volumetric fog** -- Atmospheric depth, quarry dust. [COMMON: 3/5]
7. **Bloom** -- Bright light communication at distance. [CONVERGENT: 5/5]
8. **SSR** -- Wet rock, polished stone, water puddles. [CONVERGENT: 5/5]
9. **Decals** -- Tool damage, chisel marks without geometry modification. [COMMON: 4/5]
10. **Contact shadows** -- Fine-scale grounding at close inspection. [COMMON: 3/5]

Techniques important for general realism but NOT critical at RTS distance: DOF, motion blur, SSS, clear coat, hair/fabric/eye shading models, Substrate layering.
