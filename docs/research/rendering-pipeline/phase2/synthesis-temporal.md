# Phase 2 Synthesis: Temporal Rendering Systems

```
Scope:        Temporal anti-aliasing, motion vectors, history management, temporal denoising,
              ghosting mitigation, failure cases, and temporal dependency classification
Engines:      Godot 4.6.2, Filament v1.70.2, Unreal 5.7, O3DE 25.10.2, Unity HDRP 6.3 LTS
Methodology:  Cross-engine comparison derived exclusively from Phase 1 reports
Terminology:  Normalized per glossary.md
Date:         2026-04-02
```

---

## 1. TAA / TSR / Temporal Approaches Compared

### 1.1 Method Summary

| Engine | Primary Temporal AA | Temporal Upscaling | Spatial AA | MSAA | Default AA |
|--------|--------------------|--------------------|-----------|------|------------|
| Godot | Custom TAA (taa_resolve.glsl) | FSR2, MetalFX Temporal | FXAA (in tonemap), SMAA (post-tonemap) | 2x/4x/8x | TAA or FSR2 (user-selected) |
| Filament | Custom TAA (optional, disabled by default) | TAA with upscaling (taaOptions.upscaling) | FXAA (post-LDR) | Hardware MSAA (configurable) | None (MSAA optional, TAA optional) |
| Unreal | TSR (Temporal Super Resolution) | TSR (primary function) | SMAA (experimental, 5.7) | N/A (not used with Nanite/deferred) | TSR |
| O3DE | TAA (disabled by default) | N/A | SMAA (disabled by default, pre-TAA) | 2x MSAA (default) | MSAA 2x |
| Unity HDRP | TAA (history reprojection, neighborhood clamping) | DLSS (three injection points) | FXAA (final pass), SMAA (alternative) | Incompatible with TAA | TAA |

[Godot:Section J:AA Methods], [Filament:Section J:AA Method], [Unreal:Section J:J.1], [O3DE:Section J:J.1], [Unity:Section J:J.1]

### 1.2 Sophistication Ranking

**Tier 1 -- Most sophisticated:** Unreal TSR. Custom temporal upscaler with history resurrection (Texture2DArray of older frames), per-pixel Temporal Responsiveness material output, thin geometry detection, Motion Vector World Offset node for pixel-shader velocity, exposure offset CVAR, and neighborhood clamping. TSR is the only engine with multi-frame history resurrection -- when single-frame reprojection fails due to disocclusion, it checks older persistent frames for a better match. [Unreal:Section J:J.1, J.3], [Unreal:Section B:B.17]

**Tier 2 -- Full-featured:** Unity HDRP TAA. Uses per-object and camera motion vectors, neighborhood clamping/clipping, quality levels, and integrates with SSR speed rejection (PBR Accumulation mode). Incompatible with MSAA and Dynamic Resolution. Improves SSAO and volumetric quality through temporal accumulation. DLSS integration provides external temporal upscaling. [Unity:Section J:J.1, J.2]

**Tier 2 -- Full-featured:** Godot TAA/FSR2. Custom TAA with disocclusion detection and variance clamping plus FSR2 integration with reactive mask support. Split motion vector strategy (per-object RENDER_LIST_MOTION + camera-only depth reprojection). The FSR2 path provides the most robust temporal upscaling available in Godot. [Godot:Section J:Motion Vector Generation, Ghosting Mitigation]

**Tier 3 -- Functional but limited:** O3DE TAA. Halton(2,3) jitter, Blackman-Harris filter weights, ping-pong accumulation, neighborhood clamping with deviation dampening. Disabled by default. No explicit disocclusion detection beyond clamping. Camera + mesh motion vectors available. [O3DE:Section J:J.1, J.4]

**Tier 3 -- Functional but limited:** Filament TAA. Highly configurable neighborhood clamping (AABB/AABB_VARIANCE, box clipping modes, varianceGamma, YCoCg color space, preventFlickering). Supports temporal upscaling. However, it has **no per-pixel motion vectors** -- only camera-only reprojection via matrix transform. This is the single most significant temporal limitation across all engines surveyed. Dynamic objects produce guaranteed ghosting. [Filament:Section J:Motion Vector Generation, Ghosting Mitigation]

### 1.3 Default AA Method Divergence

The engines diverge significantly on what ships as default:

- **Unreal** defaults to TSR, reflecting a design philosophy that temporal upscaling is foundational to the pipeline. Nearly every subsystem (Lumen, MegaLights, volumetric fog) assumes temporal accumulation is active.
- **Unity HDRP** defaults to TAA, making temporal AA the expected baseline for the highest quality tier.
- **Godot** offers TAA/FSR2 as user-selected options; no single default is mandated, but temporal AA is the expected choice for quality rendering.
- **O3DE** defaults to MSAA 2x with TAA disabled. This is the only engine where the default path does not use temporal accumulation, reflecting MSAA-first hardware AA philosophy.
- **Filament** has no AA enabled by default. TAA, FXAA, and MSAA are all optional. This reflects the mobile-first design where the application controls quality vs. performance tradeoffs.

---

## 2. Motion Vector Strategies Compared

### 2.1 Generation Methods

| Engine | Camera Motion Vectors | Per-Object Motion Vectors | Skeletal Motion Vectors | WPO/Vertex Deformation MV | Coverage |
|--------|----------------------|--------------------------|------------------------|--------------------------|----------|
| Godot | Depth reprojection (motion_vectors_store.glsl) | Fragment shader: current vs previous clip-space | Via compute skinning (previous transforms) | N/A | Per-object + camera fallback |
| Filament | Matrix reprojection only (historyProjection * inverse(currentProjection)) | **None** | **None** | **None** | Camera-only |
| Unreal | Per-pixel in base pass / Nanite emit GBuffer | Per-pixel velocity from object motion | GPU skin cache bone-driven velocity | Opt-in via r.Velocity.EnableVertexDeformation; 5.7: Motion Vector World Offset node | Comprehensive per-pixel |
| O3DE | Fullscreen pass from depth + VP matrices | Raster pass with DrawListTag "motion" | Via compute skinning (MeshMotionVector) | Not found | Camera + mesh |
| Unity HDRP | Fullscreen pass from depth + VP matrices | Written during prepass for moving/skinned objects | Per-object MV from vertex skinning | Via custom shader output | Per-object + camera |

[Godot:Section J:Motion Vector Generation], [Filament:Section J:Motion Vector Generation], [Unreal:Section J:J.2], [O3DE:Section J:J.2], [Unity:Section J:J.2]

### 2.2 Velocity Buffer Format

All engines that generate motion vectors use RG16F (R16G16_SFLOAT) format for the velocity buffer. [Glossary:Velocity Buffer Format]

### 2.3 Impact of Missing Motion Vectors

**Filament** is the critical outlier. With camera-only reprojection, any dynamic object motion -- character movement, physics objects, animated vegetation -- produces ghosting artifacts. The Phase 1 report explicitly states: "dynamic objects produce ghosting since their motion is not tracked" and "this is the engine's most significant temporal artifact." [Filament:Section J:Motion Vector Generation, Known Temporal Instability]

**Godot** uses a split strategy where objects with motion are separated into RENDER_LIST_MOTION and rendered with per-object velocity output; static objects use camera-derived motion vectors. This means static-world camera motion is efficiently handled, but objects must be explicitly flagged for per-object motion. Transparent objects explicitly strip motion vector output. [Godot:Section B:Motion Vector Pass, Opaque Color Pass]

**Unreal** has the most comprehensive motion vector coverage. Nanite emits per-pixel velocity during GBuffer fill. Skeletal meshes write velocity from the GPU skin cache. WPO materials can opt into velocity output (r.Velocity.EnableVertexDeformation). In 5.7, a new "Motion Vector World Offset (Per-Pixel)" node enables pixel-shader velocity for arbitrary vertex deformation. Despite this, WPO without velocity output is a documented failure case causing ghosting on animated vegetation. [Unreal:Section J:J.2, J.4]

**O3DE** provides camera + mesh motion vectors but transparent objects have no separate motion vectors in the default configuration. [O3DE:Section J:J.4]

**Unity HDRP** generates per-object motion vectors during the prepass for moving/skinned objects. Camera motion vectors cover the static world. Motion vectors feed TAA, motion blur, SSR speed rejection, and SSGI temporal denoising. [Unity:Section J:J.2]

### 2.4 Consensus and Divergence

**Consensus:** Four of five engines generate both camera-only and per-object motion vectors. The split between fullscreen camera MV (from depth reprojection) and per-object MV (from rendering moving objects with previous transforms) is universal among engines with proper temporal AA.

**Divergence:** Filament's camera-only approach is a deliberate mobile-first tradeoff -- avoiding the cost of a per-object motion vector pass -- that fundamentally limits temporal quality on dynamic scenes. All other engines treat per-object motion vectors as a requirement for acceptable temporal AA.

---

## 3. History Buffer Management Compared

### 3.1 What Is Stored

| Engine | TAA/TSR History | SSR History | GI History | Fog History | Exposure History | Other |
|--------|----------------|-------------|------------|-------------|-----------------|-------|
| Godot | Color buffer (RGBA16F, internal res) | Previous frame color buffer | SDFGI cascade state (multi-frame) | Previous frame fog volume | Previous luminance (1x1) | Previous velocity buffer (double-buffered) |
| Filament | Color buffer (R11G11B10F or RGBA16F) | Previous frame color buffer | N/A (no dynamic GI) | N/A | N/A (app-driven exposure) | Projection matrix + jitter offset |
| Unreal | TSR history (RGBA16F Texture2DArray) | Reflection history | Lumen screen probes + radiance cache | Previous frame froxel grid | Previous exposure | VSM page table, HZB from previous frame |
| O3DE | 2x RGBA16F accumulation (ping-pong) | SSR history texture | DiffuseProbeGrid irradiance + distance | N/A | EyeAdaptation persistent buffer | N/A |
| Unity HDRP | Accumulated AA result | Previous frame color pyramid | SSGI previous frame color | Volumetric fog history [inferred] | Previous exposure | Depth history (GPU occlusion culling) |

[Godot:Section J:History Buffer Management], [Filament:Section J:History Buffer Management], [Unreal:Section B:B.17, Section J:J.5], [O3DE:Section J:J.3], [Unity:Section J:J.3]

### 3.2 Number of History Frames

| Engine | TAA/TSR Frames | Other History |
|--------|---------------|---------------|
| Godot | 1 (single previous frame) | FSR2 maintains internal multi-frame context |
| Filament | 1 (current + previous, rotated via commitFrameHistory) | SSR: 1 frame |
| Unreal | **Multiple** (Texture2DArray of older persistent frames for history resurrection) | Lumen: multi-frame accumulation; VSM: indefinite page cache |
| O3DE | 1 (ping-pong between two buffers) | DiffuseProbeGrid: accumulated over many frames |
| Unity HDRP | 1 (previous frame) | SSR PBR Accumulation: temporal accumulation over frames |

**Unreal is unique** in maintaining a Texture2DArray of multiple history frames for TSR. When standard single-frame reprojection fails (disocclusion), TSR can check older frames for a better match. This is called "history resurrection" and directly addresses the re-revealed geometry problem that plagues single-history-frame TAA. No other engine surveyed implements this. [Unreal:Section J:J.1, Section B:B.17]

### 3.3 Resolution of History Buffers

- **Godot:** History at internal render resolution (may differ from output when FSR2 active). [Godot:Section J:History Buffer Management]
- **Filament:** History same format/size as color buffer. When TAA upscaling is active, output (and history) is at upscaled resolution. [Filament:Section B:Pass TAA]
- **Unreal:** TSR history at output/display resolution (e.g., 4K), with rendering at reduced internal resolution (commonly 50-75%). [Unreal:Section B:B.17]
- **O3DE:** RGBA16F at full resolution (non-MSAA, post-resolve). [O3DE:Section J:J.3]
- **Unity HDRP:** At render resolution. DLSS manages its own history at target resolution. [Unity:Section J:J.3]

### 3.4 Camera Cut / Teleport Handling

| Engine | Camera Cut Behavior |
|--------|-------------------|
| Godot | TAA: No explicit reset mechanism found. FSR2: has reset_accumulation but noted with "FIXME: engine does not provide a way to reset." SDFGI requires multiple frames to reconverge. |
| Filament | Falls back to current frame as history when previous.color.handle is null (first frame). Camera cut detection left to application. |
| Unreal | TSR history resurrection mitigates some camera-cut effects. History invalidation implicit through motion vector magnitude and neighborhood clamping. |
| O3DE | No explicit camera cut handling found beyond clamping. |
| Unity HDRP | Not explicitly documented. History buffer per-camera; using one Camera across multiple Game Views causes history contamination. |

[Godot:Section N:Temporal Instability Under Fast Motion], [Filament:Section J:Known Temporal Instability], [Unreal:Section J:J.1], [O3DE:Section J:J.4], [Unity:Section J:J.3]

**Consensus gap:** No engine has a fully robust camera-cut reset mechanism documented in the Phase 1 reports. Godot explicitly has a FIXME for FSR2 reset. Filament relies on null history detection. Unreal's history resurrection partially addresses the problem but is designed for gradual disocclusion, not instantaneous teleportation. This is a cross-engine weakness.

---

## 4. Temporal Denoising Compared

### 4.1 Subsystems Using Temporal Denoising

| Subsystem | Godot | Filament | Unreal | O3DE | Unity HDRP |
|-----------|-------|----------|--------|------|------------|
| Anti-aliasing | TAA / FSR2 | TAA | TSR | TAA (if enabled) | TAA |
| Shadows | PCF jitter resolved by TAA | DPCF/PCSS jitter resolved by TAA | VSM page caching; MegaLights temporal accumulation | N/A | N/A |
| Diffuse GI | SDFGI multi-frame convergence; SSIL reads prev frame | N/A | Lumen screen probes temporal accumulation | DiffuseProbeGrid accumulation over frames | SSGI temporal denoising [inferred] |
| Reflections | SSR reads previous frame | SSR reads previous frame | Lumen reflections history-based denoising | SSR history buffer (when enabled) | SSR PBR Accumulation (temporal) |
| AO | No temporal filtering in SSAO | No temporal filtering in SSAO | GTAO optional temporal filter; Lumen AO inherently temporal | No temporal filtering in SSAO | Likely temporal accumulation [inferred] |
| Volumetric fog | Temporal filtering with prev frame volume | N/A (no volumetric fog) | Temporal reprojection (per-voxel jitter) | N/A (no volumetric fog in default) | Temporal reprojection [inferred] |
| Direct lighting | N/A | N/A | MegaLights temporal accumulation of stochastic samples | N/A | N/A |
| Auto-exposure | Temporal adaptation (lerp) | N/A (app-driven) | Temporal adaptation (histogram) | Temporal adaptation (persistent buffer) | Temporal adaptation |
| Color grading | N/A | Temporal dithering | N/A | N/A | N/A |

[Godot:Section J], [Filament:Section J:Temporal Denoising], [Unreal:Section J:J.5, Section E:MegaLights, Section H:H.3], [O3DE:Section J:J.5], [Unity:Section J:J.4]

### 4.2 Breadth of Temporal Denoising

**Most subsystems using temporal denoising: Unreal.** TSR, Lumen GI, Lumen Reflections, MegaLights, volumetric fog, GTAO, VSM caching, and auto-exposure all use temporal accumulation or caching. Unreal's architecture fundamentally assumes temporal stability -- every major visual subsystem is designed to converge over multiple frames.

**Moderate use: Godot and Unity HDRP.** Godot uses temporal denoising for TAA/FSR2, shadow jitter, SDFGI convergence, SSIL, SSR, volumetric fog, and auto-exposure. Unity HDRP uses it for TAA, SSR PBR Accumulation, SSGI, SSAO (inferred), volumetric fog (inferred), and auto-exposure.

**Minimal use: Filament.** Only TAA (when enabled), shadow jitter resolved by TAA, SSR temporal reprojection, and temporal dithering in color grading. No volumetric fog, no dynamic GI, no temporal AO filtering. This is consistent with Filament's mobile-first philosophy of avoiding multi-frame dependencies.

**Minimal use: O3DE.** TAA (disabled by default), SSR history (disabled by default), DiffuseProbeGrid accumulation (hardware RT only), and eye adaptation. The default pipeline with MSAA has almost no temporal dependencies.

### 4.3 Direct Lighting Temporal Denoising

**Unreal is unique** in applying temporal denoising to direct lighting via MegaLights. MegaLights uses stochastic importance sampling with a fixed ray budget per pixel, then accumulates over frames with spatial denoising to converge. This decouples direct lighting cost from light count. No other surveyed engine uses temporal accumulation for direct lighting. [Unreal:Section E:MegaLights]

---

## 5. Ghosting / Shimmer Mitigation Strategies Compared

### 5.1 Anti-Ghosting Techniques by Engine

| Technique | Godot | Filament | Unreal | O3DE | Unity HDRP |
|-----------|-------|----------|--------|------|------------|
| Neighborhood clamping | Yes (variance-based) | Yes (AABB or AABB_VARIANCE) | Yes | Yes (Blackman-Harris weighted) | Yes |
| Variance clipping | Yes (variance_dynamic parameter) | Yes (varianceGamma, boxClipping ACCURATE) | Yes | Yes (m_clampGamma) | Yes (neighborhood clipping) |
| Confidence / speed weighting | N/A | preventFlickering (adaptive feedback) | Per-pixel Temporal Responsiveness material output | m_maxDeviationBeforeDampening | SSR speed rejection (PBR Accumulation) |
| Speed rejection | N/A | N/A | N/A (handled by Temporal Responsiveness) | N/A | SSR: Speed From Reflecting/Reflected Surface |
| Disocclusion detection | Velocity comparison | N/A (no motion vectors for detection) | History resurrection + neighborhood | N/A (relies on clamping) | Motion vector rejection |
| History resurrection | N/A | N/A | Yes (Texture2DArray of older frames) | N/A | N/A |
| Reactive mask | FSR2 reactive mask | N/A | N/A | N/A | N/A |
| Thin geometry detection | N/A | N/A | Yes (extended to all shading models in 5.7) | N/A | N/A |
| YCoCg color space rejection | N/A | Yes (useYCoCg option) | N/A (not documented) | N/A | N/A |
| Exposure offset control | N/A | N/A | Yes (CVAR reintroduced in 5.7) | N/A | N/A |

[Godot:Section J:Ghosting Mitigation], [Filament:Section J:Ghosting Mitigation], [Unreal:Section J:J.3], [O3DE:Section J:J.4], [Unity:Section N:N.2]

### 5.2 Sophistication Ranking

**Most sophisticated: Unreal TSR.** History resurrection, per-pixel Temporal Responsiveness material output, thin geometry detection, exposure offset CVAR, and neighborhood clamping. The per-pixel Temporal Responsiveness output (0-1 range) gives materials direct control over how much history to trust -- critical for panning textures, UV-animated effects, and procedural materials that have no motion vector representation. [Unreal:Section J:J.3, J.4]

**Second: Filament TAA** for configurability. Despite lacking motion vectors, Filament exposes the most configurable anti-ghosting parameter set: AABB vs AABB_VARIANCE box types, ACCURATE/CLAMP/NONE clipping, varianceGamma, YCoCg color space, preventFlickering adaptive feedback, history filtering, and input reconstruction filter. This configurability partially compensates for the fundamental motion vector absence. [Filament:Section J:Temporal Denoising, Ghosting Mitigation]

**Third: Unity HDRP.** Motion vector rejection, neighborhood clamping/clipping, and SSR-specific speed rejection parameters (Speed From Reflecting Surface, Speed From Reflected Surface, Speed Smooth Rejection, Accumulation Factor). [Unity:Section J:J.1, Section G:G.5.2]

**Fourth: Godot.** Disocclusion detection via velocity comparison, variance clamping, and FSR2 reactive mask. Straightforward but effective for the common cases. [Godot:Section J:Ghosting Mitigation]

**Fifth: O3DE.** Blackman-Harris filter weights with neighborhood clamping and deviation dampening. No explicit disocclusion detection. The TAA is disabled by default, so anti-ghosting sophistication is not a design priority. [O3DE:Section J:J.4]

### 5.3 Shimmer Mitigation

| Engine | Anti-Shimmer Approach |
|--------|---------------------|
| Godot | Screen-space roughness limiter (increases roughness from geometric derivatives); TAA temporal accumulation; best-fit normal encoding |
| Filament | TAA with Halton(2,3) x16 jitter; negative LOD bias during dynamic resolution; guard band padding (16px alignment) |
| Unreal | TSR thin geometry detection (5.7: extended to all shading models); temporal accumulation; screen percentage < 100% naturally anti-aliases |
| O3DE | MSAA 2x (default); custom MSAA resolve for specular with neighbor clamping (maxNeighborContrast: 1.5) |
| Unity HDRP | TAA with jitter; LOD crossfade (dithered) |

[Godot:Section N:Shimmer/Specular Aliasing], [Filament:Section N:Shimmer], [Unreal:Section J:J.3], [O3DE:Section N:N.1], [Unity:Section M:M.1]

---

## 6. Consensus on Temporal Best Practices vs Divergent Approaches

### 6.1 Universal Consensus (All or Nearly All Engines Agree)

**Halton(2,3) jitter sequence.** Every engine that implements TAA uses Halton(2,3) as the default or primary jitter pattern. Godot: Halton(2,3) with phase count based on resolution ratio. Filament: Halton(2,3) x16 default (also offers RGSS, Uniform Helix, x8, x32). Unreal: Halton sequence. O3DE: Halton(2,3) with 16 positions default. Unity: jittered projection (pattern not specified but Halton is standard). [Godot:Section J:Jitter Pattern], [Filament:Section J:Jitter Pattern], [Unreal:Section J:J.1], [O3DE:Section J:J.1]

**Neighborhood clamping/clipping as primary anti-ghosting.** All five engines use some form of neighborhood clamping or variance clipping to constrain reprojected history against the current frame's local neighborhood. This is the single most universally adopted temporal technique. [All engines, Section J]

**Camera motion vectors from depth reprojection.** Four of five engines (all except Filament) generate camera-only motion vectors via a fullscreen pass that reprojects depth using previous/current view-projection matrices. Even Filament uses a view-projection reprojection matrix, just without a separate pass. [All engines, Section J:Motion Vectors]

**Per-object motion vectors for acceptable TAA quality.** Four of five engines generate per-object motion vectors. Filament's documented failure to do so is explicitly called out as "the engine's most significant temporal artifact." [Filament:Section J:Known Temporal Instability, Section N:Ghosting]

**Shadow jitter resolved by TAA.** Godot (PCF disk rotation jittered by taa_frame_count), Filament (DPCF/PCSS temporalNoise offset), and Unreal (stochastic shadow evaluation) all rely on TAA to resolve per-frame shadow noise. This is a direct temporal dependency -- shadow quality degrades visibly without TAA. [Godot:Section F:Temporal Shadow Stability], [Filament:Section J:Temporal Denoising], [Unreal:Section J:J.5]

**Previous-frame color for screen-space effects.** Godot (SSR, SSIL), Filament (SSR), Unreal (Lumen screen traces), and Unity HDRP (SSR, SSGI) all read the previous frame's color buffer for screen-space ray marching. This introduces inherent one-frame latency. [Godot:Section B:Opaque Color Pass], [Filament:Section B:Pass SSR], [Unreal:Section B:B.14], [Unity:Section G:G.5.2]

### 6.2 Divergent Approaches

**Temporal upscaling as default vs optional.** Unreal designs the entire pipeline around TSR as the default temporal upscaler -- rendering at reduced resolution is the expected mode. All other engines treat temporal upscaling as optional or external (Godot offers FSR2; Unity offers DLSS; Filament supports TAA upscaling; O3DE has no temporal upscaling). This is the deepest philosophical split: Unreal assumes reduced-resolution rendering compensated by temporal reconstruction, while others assume full-resolution rendering with temporal AA as polish.

**MSAA vs TAA as baseline.** O3DE defaults to MSAA 2x with TAA disabled. All other engines either default to TAA or treat it as the expected quality choice. O3DE's MSAA-first approach avoids all temporal artifacts (ghosting, shimmer from history mismatch) but provides no sub-pixel anti-aliasing and cannot improve noisy stochastic effects. [O3DE:Section J:J.1]

**Motion vector completeness spectrum.** The engines form a clear spectrum: Filament (camera-only) -> Godot/O3DE (camera + per-object, with gaps for transparent objects) -> Unity HDRP (camera + per-object + skeletal) -> Unreal (camera + per-pixel for all Nanite geometry + skeletal + opt-in WPO + pixel-shader velocity). Unreal's per-pixel velocity from Nanite GBuffer emission is fundamentally more complete than per-object velocity from a separate motion pass.

**History depth.** Unreal (Texture2DArray of multiple frames) vs everyone else (single previous frame). This is an architectural divergence: Unreal pays memory and bandwidth for multiple history frames to solve the re-revealed geometry problem. No other engine surveyed invests in multi-frame history.

**Temporal denoising of direct lighting.** Unreal's MegaLights applies temporal accumulation to stochastic direct lighting -- a fundamentally different approach from every other engine, which evaluates direct lighting deterministically per frame. This enables Unreal to scale to thousands of shadow-casting lights with a fixed per-pixel ray budget, but creates a hard dependency on temporal stability. [Unreal:Section E:MegaLights]

---

## 7. Temporal Failure Cases: Cross-Engine Comparison

### 7.1 Fast Motion

| Engine | Behavior | Mitigation |
|--------|----------|------------|
| Godot | TAA: ghosting behind fast objects; FSR2: handles better via internal motion estimation | Disocclusion detection, variance clamping, FSR2 reactive mask |
| Filament | Guaranteed ghosting on all dynamic objects regardless of speed | Neighborhood clamping only (no motion vectors to detect speed) |
| Unreal | TSR: fast-moving thin geometry causes smearing due to insufficient motion vector coverage | Thin geometry detection (5.7), Temporal Responsiveness output |
| O3DE | Standard ghosting risk on fast motion with thin geometry | Clamping, deviation dampening |
| Unity HDRP | Ghosting on fast objects against contrasting backgrounds | Motion vector rejection, neighborhood clamping |

[Godot:Section N:Ghosting], [Filament:Section N:Ghosting], [Unreal:Section J:J.4], [O3DE:Section J:J.4], [Unity:Section N:N.2]

### 7.2 Disocclusion

| Engine | Behavior | Mitigation |
|--------|----------|------------|
| Godot | Newly revealed areas have no history; visible convergence for SDFGI | TAA disocclusion threshold, FSR2 internal handling |
| Filament | Brief instability; falls back to current frame | Current frame used as history when no valid history exists |
| Unreal | **History resurrection** checks older frames for previously-visible data | Texture2DArray older-frame lookup; neighborhood clamping |
| O3DE | No explicit handling beyond clamping | Clamping only |
| Unity HDRP | Not explicitly documented | Neighborhood clamping |

[Godot:Section N:Temporal Instability], [Filament:Section J:Known Temporal Instability], [Unreal:Section J:J.1], [O3DE:Section J:J.4]

### 7.3 Camera Cuts

| Engine | Behavior | Mitigation |
|--------|----------|------------|
| Godot | All history invalid; SDFGI requires multi-frame reconvergence; FSR2 has reset_accumulation FIXME | No robust mechanism documented |
| Filament | History is null on first frame (handled); subsequent cuts: application must signal | Null history detection only |
| Unreal | TSR history resurrection partially mitigates; neighborhood clamping rejects stale history | History resurrection, motion vector magnitude rejection |
| O3DE | No explicit handling | N/A |
| Unity HDRP | History buffer is per-camera; sharing Camera across views contaminates history | Per-camera history isolation |

[Godot:Section N:Temporal Instability Under Fast Motion], [Filament:Section J:Known Temporal Instability], [Unreal:Section J:J.1], [Unity:Section J:J.1]

**Cross-engine finding:** Camera cuts are a universally weak area. No engine has a documented clean "reset all temporal history" API that is integrated across all temporal subsystems (TAA, GI, reflections, fog, shadows). Godot's FSR2 has a FIXME for this. The problem is that temporal state is distributed across many subsystems, and resetting one (TAA) does not reset others (SDFGI, volumetric fog, exposure).

### 7.4 Thin Geometry / Subpixel Detail

| Engine | Behavior | Mitigation |
|--------|----------|------------|
| Godot | Shimmer without TAA/MSAA; screen-space roughness limiter helps specular | Roughness limiter (geometric derivatives), TAA, MSAA |
| Filament | Shimmer without TAA+MSAA; thin geometry in motion particularly bad | TAA jitter, MSAA, negative LOD bias |
| Unreal | TSR thin geometry shimmer documented as failure case | Thin geometry detection extended to all shading models in 5.7 |
| O3DE | MSAA edge shimmer on alpha-tested edges | MSAA 2x default, custom specular resolve with neighbor clamping |
| Unity HDRP | TAA smooths alpha edges; LOD crossfade (dithered) | TAA, LOD system |

[Godot:Section N:Shimmer], [Filament:Section N:Shimmer], [Unreal:Section J:J.4, Section M:M.1], [O3DE:Section M:M.1], [Unity:Section M:M.1]

### 7.5 Alpha-Tested Geometry (Foliage)

| Engine | Behavior | Mitigation |
|--------|----------|------------|
| Godot | Alpha-test aliasing at leaf edges; sorting issues for transparent foliage | TAA/MSAA; alpha-to-coverage via MSAA |
| Filament | Alpha-to-coverage requires MSAA; without MSAA: aliasing; TAA causes ghosting on wind-animated foliage (no motion vectors) | FXAA + temporal dithering as fallback |
| Unreal | Traditional foliage: WPO ghosting (no velocity output by default); Nanite foliage: proper velocity via skinning | TSR thin geometry detection; Nanite foliage eliminates WPO ghosting |
| O3DE | Standard alpha-test aliasing; TAA off by default | MSAA 2x |
| Unity HDRP | Alpha testing causes jagged edges without TAA; SSR/SSGI may miss thin geometry | TAA smooths alpha edges; LOD reduces geometry |

[Godot:Section M:Foliage], [Filament:Section M:Foliage], [Unreal:Section M:M.1], [O3DE:Section M:M.1], [Unity:Section M:M.1]

**Cross-engine finding:** Foliage is a universal temporal stress test. Alpha-tested edges alias, wind animation lacks motion vectors in most engines, and thin leaves shimmer. Unreal's Nanite foliage (5.7 experimental) is the only approach that fundamentally solves the foliage-temporal interaction by using skeletal skinning instead of WPO, providing correct velocity output.

### 7.6 Specular Highlights Under Motion

| Engine | Behavior | Mitigation |
|--------|----------|------------|
| Godot | Specular aliasing on thin geometry; SSR one-frame latency | Screen-space roughness limiter |
| Filament | Firefly artifacts from specular highlights; TAA instability on bright emissives | preventFlickering option; bloom threshold; firefly reduction |
| Unreal | Reflections change faster than history can adapt on highly specular surfaces with fast camera motion | Temporal accumulation; roughness-dependent ray count |
| O3DE | Custom MSAA resolve for specular with neighbor clamping (maxNeighborContrast: 1.5) | Specular-specific MSAA resolve |
| Unity HDRP | N/A (not explicitly documented as failure case) | N/A |

[Godot:Section N:Shimmer], [Filament:Section N:Temporal Instability], [Unreal:Section J:J.4], [O3DE:Section N:N.1]

---

## 8. Temporal Dependency Classification

### 8.1 Classification Framework

**Temporal-dependent:** The system fundamentally requires multi-frame accumulation to produce acceptable results. A single frame in isolation produces visibly noisy, incomplete, or broken output. Disabling temporal accumulation makes the system unusable or requires a completely different algorithm.

**Temporal-enhanced:** The system produces acceptable single-frame results but benefits from temporal accumulation for improved quality (reduced noise, better AA, smoother transitions). Disabling temporal accumulation degrades quality but does not break the system.

### 8.2 Classification by Engine

#### Godot 4.6.2

| System | Classification | Rationale |
|--------|---------------|-----------|
| TAA | Temporal-dependent | Accumulation is the mechanism |
| FSR2 | Temporal-dependent | Multi-frame reconstruction is fundamental to upscaling |
| SDFGI | **Temporal-dependent** | Multi-frame convergence required for clean probes; camera cuts cause visible convergence artifacts |
| Shadow PCF jitter | **Temporal-dependent** | Jitter keyed to taa_frame_count; without TAA, noise from rotated Poisson disk is not resolved |
| SSIL | Temporal-enhanced | Reads previous frame for indirect bounce color; single frame produces partial result |
| SSR | Temporal-enhanced | Reads previous frame color; single frame still produces reflections (with one-frame latency) |
| Volumetric fog | Temporal-enhanced | Temporal filtering smooths noise; disabling produces noisier but functional fog |
| Auto-exposure | Temporal-enhanced | Temporal adaptation is smooth but single-frame luminance is usable |
| SSAO | Neither | No temporal filtering; pure single-frame spatial computation |

[Godot:Section J:Systems Dependent on Temporal Accumulation, Section F:Temporal Shadow Stability, Section B:Volumetric Fog]

#### Filament v1.70.2

| System | Classification | Rationale |
|--------|---------------|-----------|
| TAA | Temporal-dependent | Accumulation is the mechanism |
| DPCF/PCSS shadow noise | **Temporal-dependent** | temporalNoise offset produces per-frame jitter that is "tolerable only with TAA temporal accumulation" |
| SSR | Temporal-enhanced | Previous frame color provides reflection source; functional per-frame but noisy |
| Temporal dithering | Temporal-enhanced | Color grading dithering smoothed by TAA over frames |
| SSAO | Neither | No temporal filtering; spatial bilateral filter only |
| Bloom | Neither | Single-frame computation; firefly reduction skipped when TAA active (TAA handles fireflies) |

[Filament:Section J:Systems Depending on Temporal Accumulation, Temporal Denoising]

#### Unreal 5.7

| System | Classification | Rationale |
|--------|---------------|-----------|
| TSR | **Temporal-dependent** | Core operation is multi-frame reconstruction; rendering at 50-75% resolution without temporal upscaling produces unacceptable quality |
| Lumen Screen Probes | **Temporal-dependent** | 32 rays per 16x16 probe block produces noisy irradiance; temporal accumulation across frames is required for convergence |
| Lumen Reflections | **Temporal-dependent** | History-based denoising essential for rough surface reflections; single-frame produces splotchy artifacts |
| MegaLights | **Temporal-dependent** | Fixed ray budget per pixel with stochastic sampling; single frame produces visible noise, especially with many lights |
| Volumetric Fog | Temporal-enhanced | Temporal reprojection filter smooths per-voxel jitter; disabling produces noisier but functional fog (causes trails on fast-moving lights) |
| Virtual Shadow Maps | Temporal-enhanced | Page caching across frames amortizes rendering cost; single-frame renders all needed pages (expensive but functional) |
| GTAO | Temporal-enhanced | Optional temporal filter (r.GTAO.TemporalFilter); AO is functional without it |
| Auto-exposure | Temporal-enhanced | Smooth adaptation; single-frame histogram usable |

[Unreal:Section J:J.5, Section B:B.13, B.14, B.17, Section E:MegaLights, Section H:H.3]

#### O3DE 25.10.2

| System | Classification | Rationale |
|--------|---------------|-----------|
| TAA (when enabled) | Temporal-dependent | Accumulation is the mechanism |
| DiffuseProbeGrid | **Temporal-dependent** | RTXGI-style irradiance probe accumulation over frames; single frame produces incomplete irradiance |
| SSR (when enabled) | Temporal-enhanced | History buffer for temporal filtering; functional per-frame |
| Eye adaptation | Temporal-enhanced | Smooth adaptation from persistent buffer |
| Motion blur | Neither | Consumes motion vectors but no temporal accumulation |
| SSAO | Neither | No temporal filtering |

[O3DE:Section J:J.5]

#### Unity HDRP 6.3 LTS

| System | Classification | Rationale |
|--------|---------------|-----------|
| TAA | Temporal-dependent | Accumulation is the mechanism |
| SSR PBR Accumulation | **Temporal-dependent** | Physically-based temporal accumulation is the defining quality difference from SSR Approximation mode; without it, only the lower-quality Approximation mode is available |
| SSGI | **Temporal-dependent** | Accumulation-based architecture; replaces all baked GI when active, so convergence via temporal denoising is required for acceptable quality |
| SSAO | Temporal-enhanced | Likely temporal accumulation [inferred]; TAA improves AO quality |
| Volumetric fog | Temporal-enhanced | Temporal reprojection for noise reduction [inferred] |
| Auto-exposure | Temporal-enhanced | Previous frame exposure for smooth adaptation; pre-exposure uses previous frame |
| GPU occlusion culling | Temporal-enhanced | Uses previous frame depth; falls back to conservative culling without it |

[Unity:Section J:J.4, Section G:G.1, Section G:G.5.2]

### 8.3 Cross-Engine Temporal Dependency Summary

| Category | Systems |
|----------|---------|
| **Universally temporal-dependent** | TAA/TSR (by definition) |
| **Temporal-dependent in engines that have them** | Temporal upscaling (FSR2, TSR, DLSS); stochastic GI (Lumen probes, SSGI, SDFGI, DiffuseProbeGrid); stochastic direct lighting (MegaLights); temporal reflection accumulation (SSR PBR Accumulation, Lumen reflections) |
| **Temporal-dependent but often unrecognized** | Shadow jitter patterns (Godot PCF, Filament DPCF/PCSS) -- these produce visible noise without TAA |
| **Universally temporal-enhanced** | Volumetric fog (all engines with volumetric fog use temporal filtering); auto-exposure (all engines with auto-exposure use temporal adaptation); GTAO (Unreal optional temporal filter) |
| **Universally temporal-independent** | PCF shadow filtering (without jitter); forward lighting evaluation; bloom; DOF; motion blur; tonemapping; color grading; depth pre-pass; G-buffer fill |

### 8.4 Critical Finding: The Temporal Dependency Gradient

Engines exist on a spectrum from "temporal-optional" to "temporal-mandatory":

**Least temporal-dependent: O3DE (default path).** MSAA 2x, TAA disabled, no volumetric fog, no SSGI. The default pipeline produces acceptable results with zero temporal accumulation. The cost is no sub-pixel anti-aliasing, no temporal upscaling, and no stochastic effect denoising. [O3DE:Section J:J.1]

**Moderate: Filament.** TAA optional, no dynamic GI, no volumetric fog. Without TAA, shadow noise from DPCF/PCSS becomes visible and SSR is noisier, but the core rendering path (forward PBR + IBL + SSAO) produces clean single-frame output. [Filament:Section J:Systems Depending on Temporal Accumulation]

**Moderate: Godot.** TAA/FSR2 recommended but not required. Without temporal AA, SDFGI convergence becomes visible, shadow jitter is exposed, and SSR/SSIL lose their temporal smoothing. The core forward+ path with VoxelGI or lightmaps works without temporal accumulation. [Godot:Section J:Systems Dependent on Temporal Accumulation]

**High: Unity HDRP.** TAA is the default and expected mode. SSGI (which replaces all baked GI when active) and SSR PBR Accumulation are temporal-dependent. Disabling TAA also disables some quality improvements to SSAO and volumetrics. [Unity:Section J:J.1, J.4]

**Most temporal-dependent: Unreal 5.7.** TSR is the default upscaler. Lumen GI and reflections require temporal accumulation for convergence. MegaLights requires temporal accumulation for stochastic direct lighting. Volumetric fog uses temporal reprojection. Disabling temporal accumulation in Unreal 5.7 would require replacing TSR (with SMAA or native resolution), replacing Lumen (with baked lightmaps), disabling MegaLights, and accepting noisier volumetric fog. The engine's core visual identity depends on temporal stability. [Unreal:Section J:J.5, Section A.5]

---

## Summary of Key Findings

1. **Neighborhood clamping** is the one universal temporal technique -- all five engines implement it.

2. **Per-pixel motion vectors** are a prerequisite for acceptable temporal AA on dynamic scenes. Filament's camera-only approach is the documented worst-performing temporal system across all engines surveyed.

3. **Unreal TSR** is the most sophisticated temporal system, with history resurrection (multi-frame history), per-pixel Temporal Responsiveness material output, thin geometry detection, and the deepest integration with subsystems (Lumen, MegaLights, volumetric fog).

4. **Camera cuts remain universally problematic.** No engine has a clean, cross-subsystem temporal reset API documented in the Phase 1 reports.

5. **The temporal dependency gradient** ranges from O3DE (temporal-optional default) to Unreal (temporal-mandatory architecture). This is not a quality ranking but a design philosophy distinction -- O3DE achieves temporal independence by foregoing stochastic techniques, while Unreal achieves higher visual fidelity by embracing temporal dependency.

6. **Shadow jitter is a hidden temporal dependency** in Godot and Filament. PCF/DPCF/PCSS noise patterns are keyed to TAA frame count and rely on temporal accumulation for convergence. Without TAA, shadows become visibly noisy.

7. **Stochastic techniques universally require temporal accumulation.** Lumen (GI, reflections), MegaLights (direct lighting), SSGI (Unity), and DiffuseProbeGrid (O3DE) all produce unacceptable single-frame noise. This is the fundamental tradeoff: stochastic sampling enables scaling to complex scenes (many lights, dynamic GI) but creates a hard dependency on temporal stability.

8. **Foliage is the universal temporal stress test.** Alpha-tested edges, wind animation without motion vectors, and thin geometry shimmer stress every engine's temporal system. Unreal's Nanite foliage (skeletal skinning instead of WPO) is the only approach that addresses the root cause.
