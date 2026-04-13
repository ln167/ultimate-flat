# Phase 3: Executive Summary

```
Phase:          3 (Final Deliverables)
Scope:          Decision-ready synthesis of cross-engine rendering pipeline research
Target:         High-end visceral realism at RTS/isometric distance
Sources:        Phase 2 synthesis documents (architecture, realism, temporal, classification)
Engines:        Godot 4.6.2, Filament v1.70.2, Unreal 5.7, O3DE 25.10.2, Unity HDRP 6.3 LTS
Date:           2026-04-02
```

---

## Top 10 Conclusions (Confidence-Ranked)

### 1. Diffuse GI is the single largest visual quality differentiator across engines [HIGH]

The gap between IBL-only lighting (Filament) and multi-bounce dynamic GI (Unreal Lumen, Godot SDFGI) is larger than any other single feature difference. Engines without real-time GI have a hard realism ceiling regardless of how good their other systems are. Evidence: Filament's Phase 1 report explicitly identifies this as its most significant realism limitation. All four engines with dynamic GI produce visibly more believable ambient environments than Filament's IBL-only path.

### 2. Cook-Torrance GGX with energy compensation is the universal PBR baseline [HIGH]

All five engines implement GGX NDF + Smith-GGX visibility + Schlick Fresnel with Kulla-Conty multiscatter energy compensation via a BRDF/DFG LUT. This is no longer a differentiator -- it is table stakes. The quality differences in material fidelity come from specialized lobes (Substrate layering, StackLit dual-lobe) and supplementary systems (clear coat, SSS), not from the core BRDF. Evidence: 5/5 engines source-verified with consistent implementation.

### 3. Temporal amortization is the dominant architectural trend in modern rendering [HIGH]

Every engine except Filament relies on temporal accumulation for multiple visual subsystems beyond just anti-aliasing. Unreal's design is the most extreme: TSR, Lumen GI, Lumen reflections, MegaLights direct lighting, and volumetric fog all require temporal convergence. The "correct single frame" is a fiction in modern rendering -- visual quality emerges from multi-frame convergence. Evidence: Cross-engine temporal dependency classification shows engines on a gradient from O3DE (temporal-optional default) to Unreal (temporal-mandatory architecture).

### 4. SSAO is the highest-impact single technique at RTS camera distance [HIGH]

At isometric/RTS viewing distance, ambient occlusion is the primary depth cue that communicates geometric relationships between objects. Without it, stacked rocks appear flat, workers appear to hover, and tool contact reads as fake. Every engine implements SSAO (half-res compute + blur), and the quality gap between "with AO" and "without AO" is larger than almost any other single technique at this camera distance. Evidence: 5/5 engines implement SSAO. Phase 2 realism analysis consistently identifies AO as the top depth cue at distance.

### 5. PCSS contact-hardening shadows transform perceived shadow quality from "game" to "cinematic" [HIGH]

Four of five engines support PCSS (percentage-closer soft shadows) with contact-hardening penumbra. The visual difference between hard PCF shadows and PCSS shadows is immediately apparent -- PCSS makes shadows physically believable with sharp edges near contact and soft edges at distance. Evidence: Godot, Filament, Unreal, and Unity HDRP all implement PCSS variants. Only O3DE relies on ESM (exponential shadow maps), which lacks contact hardening entirely.

### 6. Per-pixel motion vectors are a prerequisite for acceptable temporal AA on dynamic scenes [HIGH]

Four of five engines generate per-object or per-pixel motion vectors. Filament's camera-only approach is explicitly documented as "the engine's most significant temporal artifact" -- all dynamic objects produce guaranteed ghosting. With 128 moving workers in the target scenario, motion vectors are non-negotiable. Evidence: Filament Phase 1 report identifies this as the worst-performing temporal system. All other engines treat per-object motion vectors as required infrastructure.

### 7. The forward vs deferred choice is determined by target hardware and content model, not quality [HIGH]

Forward engines (Filament, Godot) target broad hardware; deferred engines (Unreal, Unity HDRP) target high-end. O3DE sits in between with forward+ plus split auxiliary buffers. G-buffer bandwidth is the central tradeoff -- acceptable only with high-bandwidth discrete GPUs. Neither architecture is inherently better for realism; the distinction determines scalability and lighting evaluation model. Evidence: Direct correlation between target hardware tier and pipeline architecture across all five engines.

### 8. GPU-driven rendering is the scalability frontier for high-density scenes [HIGH]

Only Unreal (Nanite) and Unity HDRP (GPU Resident Drawer) implement GPU-driven visibility and rendering. CPU-driven engines (Godot, Filament, O3DE) scale to thousands of instances; GPU-driven engines scale to millions. For the target scenario with hundreds of objects, dynamic debris, and geological terrain, GPU-driven rendering removes the CPU as the scene complexity bottleneck. Evidence: Nanite and GPU Resident Drawer both source-verified. Remaining engines explicitly lack GPU culling.

### 9. Camera cuts remain universally problematic -- no engine has a clean temporal reset [MEDIUM]

No engine has a documented cross-subsystem "reset all temporal history" API. Temporal state is distributed across TAA, GI, reflections, fog, shadows, and exposure. Resetting one system does not reset others. Godot's FSR2 has an explicit FIXME for accumulation reset. This is a cross-engine weakness with no established solution. Evidence: Phase 2 temporal synthesis documents failure cases for all five engines.

### 10. Volumetric fog adds meaningful atmospheric depth but is not yet universal [MEDIUM]

Three of five engines (Godot, Unreal, Unity HDRP) implement froxel-based volumetric fog with temporal filtering. The remaining two (Filament, O3DE) use only analytical distance/height fog. For the quarry target with dust, morning mist, and atmospheric depth, froxel-based volumetric fog communicates scale that analytical fog cannot. Evidence: 3/5 engines with froxel fog; all three use temporal reprojection and 3D texture injection.

---

## Top 5 Disagreements Across Engines

### 1. Forward vs Deferred Rendering

**Forward camp:** Filament (pure forward), Godot (forward+ clustered), O3DE (forward+ with split D/S outputs).
**Deferred camp:** Unity HDRP (deferred with tile compute lighting), Unreal (deferred with visibility buffer).

**Why they diverged:** Forward eliminates G-buffer bandwidth cost (critical for mobile/integrated GPUs). Deferred decouples geometry complexity from lighting complexity (critical for many-light scenes with compute-shader evaluation).

**Stronger evidence:** Neither is objectively better. For the RTS target with many lights and dense geometry on high-end desktop hardware, deferred has an advantage because it avoids re-evaluating all lights per overdraw fragment. However, O3DE demonstrates that forward+ with auxiliary buffers can achieve deferred-like composition while maintaining MSAA compatibility.

### 2. IBL-Only vs Dynamic GI

**IBL-only:** Filament (deliberate mobile-first simplicity).
**Dynamic GI:** Unreal (Lumen), Godot (SDFGI/VoxelGI), O3DE (DiffuseProbeGrid), Unity HDRP (SSGI).

**Why they diverged:** Filament prioritizes battery life and guaranteed-clean single-frame output on mobile. The others prioritize visual quality on capable hardware.

**Stronger evidence:** Dynamic GI is associated with dramatically stronger visual results for spatially-varying environments. Filament's single-IBL approach produces incorrect ambient in any scene with spatial lighting variation (indoors, overhangs, caves). For the quarry target, dynamic GI is clearly associated with the desired visual quality.

### 3. Temporal Upscaling as Default vs Optional

**Default:** Unreal (TSR renders at reduced resolution, reconstructs to output).
**Optional/External:** Godot (FSR2 opt-in), Unity HDRP (DLSS integration), Filament (TAA upscaling), O3DE (none).

**Why they diverged:** Unreal designed every subsystem around temporal convergence at reduced resolution. Others designed for full-resolution rendering with temporal AA as polish.

**Stronger evidence:** Unreal's approach enables higher visual fidelity per GPU-ms by amortizing more work temporally. But it creates deep coupling -- when temporal stability breaks (bad motion vectors, camera cuts), all subsystems degrade simultaneously. The optional approach is more robust to failure but leaves performance on the table.

### 4. MSAA vs TAA as Baseline Anti-Aliasing

**MSAA first:** O3DE (MSAA 2x default, TAA disabled).
**TAA first:** Unreal (TSR), Unity HDRP (TAA), Godot (TAA/FSR2 expected).
**Neither default:** Filament (application chooses).

**Why they diverged:** MSAA requires no temporal history and produces zero ghosting artifacts. TAA provides sub-pixel anti-aliasing and enables stochastic technique denoising (PCSS, SSR, GI). O3DE chose MSAA to avoid temporal complexity; others chose TAA to enable higher-quality stochastic effects.

**Stronger evidence:** TAA/temporal upscaling is associated with higher overall visual quality because it enables stochastic techniques. But O3DE's MSAA-first approach is more temporally robust. For the target scenario with many moving workers, TAA with per-object motion vectors is clearly the stronger choice.

### 5. Shadow Architecture: Virtual Shadow Maps vs Traditional CSM+Atlas

**Virtual:** Unreal (demand-paged 128x128 tiles at 16K virtual resolution, Nanite-rasterized, cached).
**Traditional:** Godot (CSM + quadrant atlas), Filament (CSM + 2D array), O3DE (CSM + D32 arrays), Unity HDRP (CSM + per-type atlases).

**Why they diverged:** VSM requires Nanite for efficient per-page rasterization and a virtual memory paging system. No other engine has the infrastructure to support it.

**Stronger evidence:** VSM produces per-pixel shadow quality at extreme virtual resolutions with near-zero cost for cached static geometry. For the quarry target with large persistent geological features, VSM's caching model is a significant advantage. However, traditional CSM + PCSS produces good results at lower implementation complexity. VSM's page pool can overflow under heavy dynamic shadow load.

---

## Top 5 Open Unknowns

### 1. Exact GPU cost of real-time GI techniques under target scene conditions

**Why it matters:** The target requires dynamic GI for quarry crevices and bounced light, but cost data is engine-internal and scene-dependent. Published "2-5ms for Lumen" numbers may not apply to a quarry with continuous world modification invalidating GI caches.

**Where to look:** Instrument actual scenes in Unreal/Godot with quarry-representative geometry and measure GI cost under active modification (cache invalidation stress test).

### 2. Temporal convergence behavior during continuous world modification

**Why it matters:** Quarrying continuously destroys and creates geometry, invalidating temporal history, shadow caches, GI caches, and surface caches simultaneously. No engine's published behavior addresses sustained high-rate world modification.

**Where to look:** Voxel destruction stress tests in Unreal (Nanite terrain modification), observing convergence artifacts in Lumen and VSM under continuous geometry change.

### 3. GPU-driven rendering interaction with dynamic geometry creation/destruction

**Why it matters:** Nanite and GPU Resident Drawer assume relatively stable scene graphs. Continuous fracture debris creation (hundreds of fragments per second) may overwhelm GPU culling pipelines or BLAS/TLAS rebuild budgets.

**Where to look:** Unreal destruction benchmarks (Chaos destruction system with Nanite), TLAS rebuild cost measurements with high fragment counts.

### 4. Contact shadow effectiveness at RTS camera distance

**Why it matters:** Contact shadows use screen-space depth ray marching, which has limited range. At RTS viewing distance, the screen-space pixel coverage of small objects (worker feet, tool edges) may be too small for contact shadows to resolve meaningful detail.

**Where to look:** Screen-space shadow resolution analysis at isometric camera distances for representative object sizes.

### 5. Pre-exposure interaction with dynamic range of geological materials

**Why it matters:** Sunlit granite (very bright specular) and deep quarry shadows (very dark) coexist in the same view. Pre-exposure prevents HDR precision loss, but the one-frame latency between exposure measurement and application may cause errors during rapid lighting changes (dynamite flash, entering cave).

**Where to look:** HDR precision analysis with R11G11B10F vs RGBA16F formats under extreme dynamic range scenes.

---

## Top 5 Foundational Systems for the Target Quality

These five systems, if missing, would make visceral realism impossible at RTS distance with rock quarrying, hundreds of workers, and geological materials:

### 1. Screen-Space Ambient Occlusion (SSAO)

At RTS camera distance, SSAO is the primary visual cue that communicates depth relationships, surface contact, and geometric detail. Without it, the entire scene reads as flat. Every engine implements it. It is the single highest-impact technique for the target viewing distance.

### 2. Real-Time Diffuse Global Illumination

Without dynamic GI, quarry walls, overhangs, and crevices receive only flat ambient light. The bounce lighting that makes rock surfaces read as three-dimensional geological formations -- warm sunlight reflecting off quarry floors into shaded walls -- requires real-time GI. Four of five engines implement it; the one that does not (Filament) has a documented hard ceiling on realism.

### 3. Temporal Anti-Aliasing + Per-Object Motion Vectors

At RTS distance, sub-pixel geometry is ubiquitous (distant worker limbs, thin tool edges, small debris). TAA resolves this detail and denoises stochastic effects (PCSS shadows, SSR, GI). Without per-object motion vectors, 128 moving workers ghost visibly. This infrastructure also enables temporal upscaling, which is critical for fill-rate-heavy RTS scenes.

### 4. Cascaded Shadow Maps with Contact-Hardening Filtering (PCSS)

Directional sun shadows with PCSS provide the primary spatial grounding for every object in the scene. At RTS distance, shadow shape communicates terrain topology and object placement. Without contact-hardening penumbra, shadows look artificially uniform -- destroying the geological realism of cliff faces and quarry walls.

### 5. GPU Culling + Instancing for Dense Scene Throughput

Hundreds of workers, buildings, terrain features, and debris fragments require either GPU-driven culling (Nanite/GPU Resident Drawer) or at minimum efficient GPU instancing with spatial culling. Without this, the CPU becomes the scene complexity bottleneck long before visual quality matters. This is the performance foundation that makes everything else affordable.

---

## Reading Guide

| Question | Read This Deliverable |
|----------|-----------------------|
| What does the consensus rendering pipeline look like? | **canonical-pipeline-map.md** -- Full ASCII pass graph with per-stage analysis |
| What techniques matter most for realism in general vs our target? | **realism-decomposition.md** -- Per-bucket analysis with general vs target importance |
| Which specific techniques are essential vs optional? | **technique-classification.md** -- Definitive classification table with tiers and provenance |
| Where do engines agree and disagree? | **consensus-disagreement.md** -- Convergence/divergence with evidence for each side |
| What can go wrong and how do engines handle it? | **failure-mode-atlas.md** -- Artifact catalog with severity ratings for our target |
| What do we still not know? | **research-debt.md** -- Unknowns sorted by blocking/important/nice-to-know with resolution paths |
