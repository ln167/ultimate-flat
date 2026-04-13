# Phase 3: Consensus and Disagreement

```
Phase:          3 (Final Deliverables)
Scope:          Cross-engine convergence, divergence, open unknowns, and contradictions
Target:         High-end visceral realism at RTS/isometric distance
Sources:        All Phase 2 synthesis documents
Engines:        Godot 4.6.2 (G), Filament v1.70.2 (F), Unreal 5.7 (U), O3DE 25.10.2 (O), Unity HDRP 6.3 LTS (H)
Date:           2026-04-02
```

---

## 1. Where Engines Converge

### 1.1 Universal Convergence (5/5 engines)

| Technique | Confidence | Evidence |
|-----------|-----------|---------|
| Depth-first rendering (depth before lighting) | HIGH | G: explicit pre-pass. F: Structure Pass. U: Nanite VisBuffer depth. O: DepthPrePass. H: Prepass. |
| SSAO (half-res compute + blur) | HIGH | G: ASSAO deinterleaved. F: SAO/GTAO. U: GTAO. O: compute half-res. H: async compute. Algorithm varies; pattern is identical. |
| Shadow atlas for positional lights | HIGH | G: quadrant-subdivided. F: 2D array. U: VSM page pool. O: D32 arrays. H: per-type atlases. |
| CSM for directional lights | HIGH | G: 2-4 splits. F: max 4. U: VSM clipmap (equivalent concept). O: configurable count. H: 4 default. |
| Split-sum IBL (pre-filtered cubemap + DFG LUT) | HIGH | G: octahedral + 128x128. F: cubemap + SH + 128x128. U: Sky Light + LUT. O: IBL cubemap + BRDFTexture. H: sky cubemap + LUT. |
| Cook-Torrance GGX NDF + Smith-GGX V + Schlick F | HIGH | G: Hammon V (slightly different). F/U/O/H: full Smith-GGX correlated or height-correlated. All use GGX. |
| Energy compensation via DFG LUT | HIGH | G: Kulla-Conty. F: Kulla-Conty. U: standard GGX. O: split-sum. H: multi-scattering GGX. |
| Progressive-downsample bloom | HIGH | G: Gaussian 7 mip. F: 3-12 levels. U: Gaussian + FFT. O: Downsample-Blur-Composite. H: energy-conserving pyramid. |
| Color grading via 3D LUT | HIGH | F: 32^3 RGBA16F. U: runtime bake. O: LutGeneration. H: ACES-space bake. G: optional. |
| No OIT in default pipeline | HIGH | All 5 use back-to-front sorted alpha blending. No engine has OIT in its default path. |
| GPU instancing (some form) | HIGH | G: MultiMesh SSBO. F: RenderableManager instances. U: ISM/HISM + Nanite. O: optional. H: SRP Batcher + GPU Resident Drawer. |
| Draw call batching / material sorting | HIGH | G: material-sorted list. F: 64-bit radix sort. U: Nanite bins + merged draws. O: draw packets by tag. H: SRP Batcher. |
| CPU frustum culling | HIGH | G: linear AABB. F: SIMD batch. U: coarse frustum. O: octree. H: frustum + LOD. |
| Depth pre-pass (some form) | HIGH | All 5 write depth before main lighting. |
| Ghosting mitigation via neighborhood clamping | HIGH | All 5 engines implement some form of neighborhood clamping/clipping for TAA. |
| Halton(2,3) TAA jitter | HIGH | G, F, U, O all documented using Halton(2,3). H uses jittered projection (pattern not specified but Halton is standard). |

### 1.2 Strong Convergence (4/5 engines)

| Technique | Engines | Outlier | Confidence | Evidence |
|-----------|---------|---------|-----------|---------|
| Per-object motion vectors | G, U, O, H | F (camera-only) | HIGH | F's camera-only approach explicitly identified as its worst temporal artifact. |
| PCSS contact-hardening shadows | G, F, U, H | O (ESM instead) | HIGH | O uses ESM which provides fixed-width soft shadows without contact hardening. |
| Real-time diffuse GI (some form) | G, U, O, H | F (IBL only) | HIGH | F has no GI system beyond a single IBL cubemap. |
| Physical light units | F, U, O, H | G (arbitrary intensity) | HIGH | G uses arbitrary intensity units; all others use lux/candela/lumen. |
| TAA as expected default | G, U, H, F (optional) | O (MSAA 2x default) | HIGH | O is the only engine defaulting to MSAA without temporal accumulation. |
| Auto-exposure (built-in) | G, U, O, H | F (application-driven) | HIGH | F provides EV100 math utilities only; does not compute exposure automatically. |
| Decal system | G, U, O, H | F (absent) | HIGH | F has no decal system at all. |
| Previous-frame color for SS effects | G, F, U, H | O (SSR disabled by default) | HIGH | G: SSR+SSIL. F: SSR. U: Lumen traces. H: SSR+SSGI. O: SSR exists but off by default. |
| Temporal upscaling available | G (FSR2), F (TAA upscale), U (TSR), H (DLSS) | O (none) | HIGH | O has no temporal upscaling mechanism. |

### 1.3 Common Convergence (3/5 engines)

| Technique | Engines | Missing From | Confidence | Evidence |
|-----------|---------|-------------|-----------|---------|
| Froxel-based volumetric fog | G, U, H | F (analytic), O (height-based disabled) | HIGH | G: 128^3 compute. U: froxel + temporal. H: 240x135x64. |
| Pre-exposure | F, U, H | G, O | HIGH | F/U/H multiply light by previous exposure before storage. |
| Shadow caching | G, U, H | F (recomputed), O (not found) | HIGH | G: dirty-flag. U: VSM page cache. H: static geometry. |
| Contact shadows | U, F (SSCT), H | G, O | HIGH | Screen-space depth ray march for fine self-shadowing. |
| SSS (screen-space blur) | G, U, O, H | F (wrap diffuse approx) | HIGH | G/U/O/H: fullscreen blur. F: inline forward approximation. |
| Fullscreen shadow buffer | U, O, H | G, F | HIGH | Screen-space shadow attenuation texture. |
| Camera-relative rendering | U (LWC), H (default) | G, F, O | HIGH | Prevents float precision loss at large world distances. |

---

## 2. Where Engines Diverge

### 2.1 Renderer Architecture

**Forward Camp:** G (forward+ clustered), F (pure forward with froxels), O (forward+ with split D/S outputs).
**Deferred Camp:** H (deferred with tile compute), U (deferred with visibility buffer + Nanite).

| Aspect | Forward (G, F, O) | Deferred (U, H) | Evidence |
|--------|-------------------|-----------------|---------|
| G-buffer bandwidth | Zero (no G-buffer) | High (4-6 targets in H; 5+ in U with Substrate) | G: single HDR target. H: 4 G-buffer targets. |
| Lighting evaluation | Per-fragment inline (all lights) | Per-pixel compute (deferred) | G/F: cluster/froxel lookup + loop. H: compute per tile. |
| Transparency | Same path as opaque (no special handling) | Requires separate forward pass | U/H: forward transparency. G/F/O: same shader. |
| MSAA | Compatible (G: 2x-8x, F: configurable, O: 2x default) | Incompatible (H: TAA or MSAA, not both. U: no MSAA with Nanite) | O's MSAA 2x default. H's explicit TAA/MSAA incompatibility. |
| Material expressiveness | Limited by forward shader complexity | Substrate adaptive GBuffer (U), material ID system (H) | U: per-pixel GBuffer format. H: material-ID-dependent GBuffer2. |

**Assessment:** Forward is simpler, MSAA-compatible, and bandwidth-efficient for moderate scenes. Deferred enables efficient many-light evaluation and complex material systems. For the RTS target with many lights and dense geometry on high-end hardware, deferred has an advantage. [Confidence: HIGH]

### 2.2 GI Architecture

| Engine | Approach | Requires RT HW | Multi-Bounce | Dynamic | Fallback |
|--------|---------|---------------|-------------|---------|---------|
| U | Lumen (screen probes + surface cache + SDF/HWRT) | No (SWRT deprecated); HWRT preferred | Yes | Yes | SSGI -> DFAO -> Baked |
| G | SDFGI (cascaded SDF + octahedral probes) | No | Limited | Yes | VoxelGI -> Lightmaps -> Ambient |
| H | SSGI (screen-space + optional HWRT) | No (HWRT optional) | Screen-space only | Yes | APV -> Probes -> Lightmaps -> Sky |
| O | DiffuseProbeGrid (RTXGI) | Yes (hard requirement) | Yes (RT probes) | Yes | IBL ambient only (hard cliff) |
| F | IBL only | N/A | N/A | N/A | SH -> cubemap -> dark |

**Assessment:** Unreal's Lumen and Godot's SDFGI handle dynamic scenes without RT hardware, making them more robust for the quarry target where RT hardware cannot be assumed. O3DE's hard RT requirement is a significant gap. Filament's IBL-only is insufficient. [Confidence: HIGH]

### 2.3 Shadow Architecture

| Engine | Primary Method | Soft Shadow | Caching | Contact Shadows |
|--------|---------------|-------------|---------|----------------|
| U | Virtual Shadow Maps (demand-paged 128x128, Nanite-rasterized) | SMRT/penumbra + MegaLights RT | Page cache: indefinite for static | Yes (depth ray march) |
| H | CSM 4 cascades + separate punctual/area atlases | PCSS at High quality | Static geometry cached | Yes (single light) |
| G | CSM 2-4 splits + quadrant-subdivided positional atlas | PCSS (blocker search + variable PCF) | Dirty-flag for omni/spot | None |
| F | CSM 4 cascades + 2D array atlas (64 layers) | DPCF (12-tap) and PCSS (16+16) | None (recomputed each frame) | SSCT (dominant light) |
| O | CSM + projected shadows + ESM | ESM (fixed-width soft) | None found | None |

**Assessment:** VSM (Unreal) is architecturally superior for large static worlds with caching. Traditional CSM+PCSS (G, F, H) is proven and sufficient. O3DE's ESM lacks contact hardening. For the quarry target with persistent geological features, shadow caching (U, G, H) provides significant savings. [Confidence: HIGH]

### 2.4 Temporal Philosophy

| Engine | Temporal Dependency | Default AA | Stochastic Systems | Temporal Failure Impact |
|--------|-------------------|-----------|-------------------|----------------------|
| U | Maximum: TSR + Lumen + MegaLights + VSM + volumetric fog all temporal | TSR | 4+ systems require temporal convergence | Compounding: bad MV corrupts TSR + Lumen + MegaLights simultaneously |
| H | High: TAA + SSGI + SSR PBR Accumulation | TAA | 3+ temporal-dependent systems | SSGI replaces baked GI, so temporal failure removes all GI |
| G | Moderate: TAA/FSR2 + SDFGI convergence + shadow jitter | TAA/FSR2 | SDFGI multi-frame, shadow jitter | SDFGI reconvergence visible; shadow noise exposed |
| F | Low: TAA optional, shadow jitter | None default | Shadow DPCF/PCSS jitter only | Shadow noise visible; dynamic object ghosting (always present) |
| O | Minimal: MSAA default, TAA disabled | MSAA 2x | DiffuseProbeGrid (RT only) | Nearly zero temporal failure modes in default path |

**Assessment:** Engines exist on a gradient from temporal-optional (O3DE) to temporal-mandatory (Unreal). Higher temporal dependency enables higher visual fidelity but creates compounding failure modes. For the target with many moving workers, moderate temporal dependency (G or H level) balances quality and robustness. [Confidence: HIGH]

### 2.5 Light Culling Method

| Engine | Method | Location | Limit | Approach |
|--------|--------|----------|-------|----------|
| G | Cluster (32x32 px, depth-sliced bitmasks) | GPU (raster + compute) | 512 shared | Traditional GPU clustered |
| F | Froxel (frustum-voxel, log-Z) | CPU (job system -> UBO) | 256 hard | Mobile-first CPU approach |
| U | Frustum 3D grid / MegaLights | GPU compute | Unlimited (MegaLights: fixed budget) | Moving toward stochastic |
| O | Tile-based | GPU compute | Per-tile budget | Standard tile culling |
| H | Hybrid tile (2D opaques) + cluster (3D transparents) | GPU compute (async) | Unlimited | Most versatile: tile+cluster |

**Assessment:** GPU compute is the clear consensus for desktop (4/5 engines). Filament's CPU approach is mobile-specific. Unity HDRP's hybrid tile+cluster is the most versatile design. Unreal's MegaLights represents the future direction (stochastic, cost-independent of count). [Confidence: HIGH]

### 2.6 Motion Vector Completeness

| Engine | Camera MV | Per-Object MV | Skeletal MV | WPO/Vertex Deformation MV |
|--------|----------|--------------|-------------|--------------------------|
| U | Per-pixel (base pass / Nanite) | Per-pixel | GPU skin cache bone-driven | Opt-in (r.Velocity.EnableVertexDeformation); 5.7: Motion Vector World Offset node |
| H | Fullscreen from depth | Written during prepass | Per-object from skinning | Via custom shader output |
| G | Depth reprojection | Fragment shader current vs previous | Via compute skinning | N/A |
| O | Fullscreen from depth + VP matrices | Raster pass DrawListTag "motion" | Via compute skinning | Not found |
| F | Matrix reprojection only | **None** | **None** | **None** |

**Assessment:** Unreal has the most comprehensive MV coverage (per-pixel for all Nanite geometry). Filament's camera-only approach is a well-documented failure mode. The remaining engines have adequate coverage for the target scenario with per-object and camera MV. [Confidence: HIGH]

---

## 3. Open Unknowns with Suggested Follow-Up

### 3.1 Virtual Geometry Under Dynamic World Modification

**What is unknown:** How Nanite's cluster DAG and caching respond to continuous mesh creation/destruction (fracture debris). Published data assumes mostly-static geometry.

**Why it matters:** The quarry target involves constant fracture and debris generation, potentially invalidating Nanite's caching assumptions and overwhelming BLAS/TLAS rebuild budgets.

**Suggested follow-up:** Stress-test Unreal's Chaos destruction system with Nanite-enabled debris at target scale (100+ fragments/second). Measure: cluster DAG rebuild cost, TLAS update frequency, and frame time stability.

### 3.2 Real-Time GI Convergence Under Active Geometry Destruction

**What is unknown:** How Lumen's Surface Cache, SDFGI's SDF volumes, and DiffuseProbeGrid's irradiance probes handle sustained high-rate geometry modification (quarrying).

**Why it matters:** All three systems build data structures from world geometry. Continuous quarrying modifies this geometry, potentially requiring constant rebuilds that exceed per-frame budgets.

**Suggested follow-up:** Instrument Lumen Surface Cache recapture frequency and SDFGI cascade rebuild timing during active terrain deformation. Measure convergence lag vs modification rate.

### 3.3 PCSS Noise Convergence Under Rapid Camera Movement at RTS Distance

**What is unknown:** How many TAA frames are needed for PCSS shadow noise to converge at typical RTS camera pan speeds. Published data covers static or slow-moving cameras.

**Why it matters:** RTS cameras pan frequently. If PCSS noise convergence takes many frames, shadow quality may be visibly degraded during camera motion.

**Suggested follow-up:** Measure PCSS noise visibility (e.g., PSNR of shadow buffer) vs TAA accumulation frame count at representative RTS pan speeds.

### 3.4 Camera-Cut Temporal Reset Across Subsystems

**What is unknown:** Whether any engine (including unreleased versions) has implemented a unified cross-subsystem temporal reset API.

**Why it matters:** RTS games frequently switch camera views (jump to event, switch between workers, zoom transitions). Each switch is a camera cut that invalidates temporal history.

**Suggested follow-up:** Search engine source code and developer forums for temporal reset APIs. Investigate FSR2/DLSS reset mechanisms that may be applicable cross-subsystem.

### 3.5 Contact Shadow Effectiveness at RTS Distance

**What is unknown:** Whether screen-space contact shadows resolve meaningful detail for small objects (worker feet, tool edges) at typical RTS/isometric camera distances.

**Why it matters:** Contact shadows use depth ray marching with limited screen-space range. At RTS distance, objects may cover too few pixels for contact shadows to contribute.

**Suggested follow-up:** Render representative quarry scene at RTS distance with/without contact shadows. Evaluate whether the technique provides visible benefit at that pixel coverage.

---

## 4. Contradictions with Evidence Preserved

### 4.1 Render Graph Necessity vs Godot's Results

**Contradiction:** Four engines invest significantly in declarative render graphs (F, U, O, H). Godot produces competitive visual results with only an imperative barrier-insertion system.

**Evidence for render graphs:** F, U, O, H all achieve automatic dead-pass elimination, transient resource aliasing, and (U, H) async compute scheduling through their render graphs. These provide measurable memory and performance benefits.

**Evidence against necessity:** Godot's Phase 1 report demonstrates high-quality rendering without a declarative graph. The hardcoded pass ordering works because the pipeline's pass count is manageable and the pipeline does not need runtime reconfiguration by non-programmers.

**Resolution:** Render graphs improve engineering flexibility and GPU efficiency but are not prerequisites for visual quality. The benefit scales with pipeline complexity and team size, not with rendering fidelity.

### 4.2 ESM vs PCSS for Soft Shadows

**Contradiction:** O3DE uses ESM for soft shadows while four other engines use PCSS or equivalent.

**Evidence for ESM:** Cheap lookup (single tap). Smooth, uniform soft edges. No temporal noise to resolve. Hardware-filterable.

**Evidence for PCSS:** Contact-hardening penumbra (physically correct). Grounding effect at contact points. Four engines chose it. Noisy but resolved by TAA.

**Resolution:** ESM and PCSS solve different problems. ESM provides fixed-width softness (acceptable for some content). PCSS provides distance-dependent softness (physically correct). For the quarry target where shadow contact-hardening communicates physical grounding, PCSS is clearly associated with stronger visual results. O3DE's ESM choice reflects its conservative-defaults philosophy, not a technical argument against PCSS.

### 4.3 MSAA vs TAA as Baseline

**Contradiction:** O3DE defaults to MSAA 2x with TAA disabled. All other engines default to or strongly recommend TAA.

**Evidence for MSAA default:** Zero ghosting. Zero temporal artifacts. Clean single-frame output. No temporal coupling. Works with all content without motion vector requirements.

**Evidence for TAA default:** Sub-pixel anti-aliasing. Enables stochastic technique denoising (PCSS, SSR, GI noise). Temporal upscaling capability. Higher effective resolution.

**Resolution:** This is a genuine design philosophy difference, not a technical error. O3DE trades temporal quality improvements for temporal robustness. For the quarry target with moving workers and stochastic effects (GI, PCSS), TAA is clearly necessary -- but O3DE's MSAA-first approach serves different content targets.

### 4.4 Single IBL vs Probe Blending

**Contradiction:** Filament uses a single global IBL cubemap with no spatial blending. Four other engines support multiple reflection probes with spatial interpolation.

**Evidence for single IBL:** Simpler. Zero management overhead. Correct for uniform outdoor environments. Mobile-efficient.

**Evidence for probe blending:** Spatially-varying environments (indoors, overhangs, caves) need different IBL per region. Without blending, indoor scenes receive outdoor IBL (incorrect). Four engines invest in probe systems.

**Resolution:** Single IBL is adequate only for environments with uniform lighting (outdoor, single skybox). The quarry target has caves, overhangs, and indoor construction -- all requiring spatially-varying indirect lighting. This is not a contradiction but a scope limitation: Filament does not target these scenarios.

### 4.5 Temporal Upscaling as Default (Unreal) vs Optional (Everyone Else)

**Contradiction:** Unreal renders at reduced resolution by default (50-75%) and reconstructs via TSR. All other engines render at native resolution with temporal upscaling as optional.

**Evidence for default upscaling:** Frees GPU budget for higher-quality effects (Lumen, Nanite, MegaLights). TSR with history resurrection reconstructs high-quality output. Net visual quality increase despite lower rendering resolution.

**Evidence for native resolution:** No temporal reconstruction artifacts. No dependency on motion vector quality for base image quality. Simpler pipeline. No quality cliff at low render percentages.

**Resolution:** Default upscaling is a bet on temporal reconstruction quality being good enough to offset the reduced input resolution. Unreal's investment in TSR (history resurrection, thin geometry detection) supports this bet. Other engines have not invested comparably in temporal reconstruction quality, making native resolution the safer choice for them. This is an investment-level decision, not a correctness argument.
