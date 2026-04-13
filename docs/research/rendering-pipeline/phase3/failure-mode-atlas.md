# Phase 3: Failure Mode Atlas

```
Phase:          3 (Final Deliverables)
Scope:          Cross-engine artifact catalog with severity ratings for the RTS/quarry target
Target:         High-end visceral realism at RTS/isometric distance
Sources:        synthesis-realism.md, synthesis-temporal.md, synthesis-classification.md (Phase 2)
Engines:        Godot 4.6.2 (G), Filament v1.70.2 (F), Unreal 5.7 (U), O3DE 25.10.2 (O), Unity HDRP 6.3 LTS (H)
Date:           2026-04-02
```

---

## Severity Rating Scale (for target: RTS/quarry)

| Rating | Meaning |
|--------|---------|
| **CRITICAL** | Artifact breaks the visual target. Immediately visible at RTS distance. Must be mitigated. |
| **HIGH** | Artifact is visible and degrades quality noticeably. Should be mitigated. |
| **MEDIUM** | Artifact is occasionally visible under specific conditions. Worth mitigating if cost is low. |
| **LOW** | Artifact is rarely visible at RTS distance or affects only edge cases. |

---

## 1. Temporal Artifacts

### 1.1 TAA Ghosting on Dynamic Objects

**Description:** Stale history data creates visible trailing/smearing behind moving objects against contrasting backgrounds.

**Cause:** Reprojected history pixel does not match current frame due to object movement. Without per-pixel motion vectors, the TAA system cannot correctly locate the previous position.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | Per-pixel MV (Nanite/base pass) + neighborhood clamping + history resurrection + Temporal Responsiveness material output | Excellent. History resurrection recovers from disocclusion. Per-pixel MV covers all Nanite geometry. |
| H | Per-object MV (prepass) + motion vector rejection + neighborhood clamping | Good. Per-object MV covers moving meshes. Neighborhood clamping catches misses. |
| G | Per-object MV (RENDER_LIST_MOTION) + disocclusion detection + variance clamping + FSR2 reactive mask | Good. FSR2 path handles better than custom TAA. Split MV strategy efficient. |
| O | Camera + mesh MV + neighborhood clamping with Blackman-Harris weights | Adequate. No explicit disocclusion detection beyond clamping. |
| F | Camera-only reprojection + neighborhood AABB clamping | **Poor. ALL dynamic objects ghost regardless of mitigation.** Documented as "the engine's most significant temporal artifact." |

**Consensus mitigation:** Per-object motion vectors + neighborhood clamping. [CONVERGENT: 4/5]

**Conditions where mitigation fails:**
- F: Always fails on dynamic objects (no per-object MV).
- U: WPO materials without velocity output.
- G/H: Fast-moving objects against high-contrast backgrounds can overwhelm clamping.

**Target severity: CRITICAL** -- 128 moving workers against contrasting rock backgrounds produce guaranteed ghosting without per-object motion vectors. [Confidence: HIGH]

### 1.2 Temporal Shimmer on Thin Geometry / Subpixel Detail

**Description:** Flickering/shimmering on thin edges, wire fences, fine debris, distant worker limbs.

**Cause:** Sub-pixel geometry samples differently each frame due to TAA jitter. Neighborhood clamping/clipping removes the only stable history data, forcing each frame to "restart."

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | TSR thin geometry detection (extended to all shading models in 5.7) + temporal accumulation | Good. Thin geometry detection is the most targeted mitigation. |
| G | Screen-space roughness limiter (increases roughness from geometric derivatives) + TAA | Adequate. Roughness limiter reduces specular shimmer specifically. |
| F | TAA with Halton jitter + negative LOD bias during dynamic res + guard band | Limited. No targeted thin geometry handling. |
| O | MSAA 2x (default) + custom specular resolve with neighbor clamping (maxNeighborContrast: 1.5) | Different approach: MSAA handles geometric edges. No temporal shimmer because no TAA by default. |
| H | TAA + LOD crossfade (dithered) | Adequate. Crossfade prevents LOD-induced shimmer. |

**Target severity: HIGH** -- Distant workers, thin tool edges, small debris fragments are all subpixel at RTS distance. Shimmer on these elements degrades the perceived stability of the scene. [Confidence: HIGH]

### 1.3 Temporal Reconvergence After Camera Cuts

**Description:** Visible multi-frame "warming up" after teleportation or rapid camera changes: GI becoming splotchy, shadows noisy, reflections incomplete.

**Cause:** All temporal history (TAA, GI probes, volumetric fog, exposure) is invalidated simultaneously. Each subsystem converges at different rates.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | TSR history resurrection partially mitigates. History invalidation through MV magnitude + clamping. | Partial. History resurrection helps TAA but does not address GI, fog, or exposure. |
| G | No explicit reset. FSR2 has reset_accumulation but "FIXME: engine does not provide a way to reset." SDFGI requires multi-frame reconvergence. | Poor. SDFGI reconvergence is visually noticeable. |
| H | History buffer per-camera. Sharing Camera across views contaminates history. | Partial. Per-camera isolation helps but no cross-subsystem reset. |
| O | No explicit handling beyond clamping. | Poor (but also minimal temporal dependency in default path). |
| F | Null history detection (first frame fallback). Camera cuts left to application. | Minimal. |

**Consensus: No engine has a clean cross-subsystem temporal reset. This is a universal weakness.** [Confidence: MEDIUM]

**Target severity: HIGH** -- RTS games frequently switch camera views (jump to event, switch between workers). Each switch invalidates temporal state. [Confidence: HIGH]

### 1.4 PCSS Shadow Noise (Pre-TAA Resolution)

**Description:** Visible noise pattern in soft shadows from stochastic/jittered PCSS sampling.

**Cause:** PCSS uses jittered sample patterns that change each frame, relying on TAA to resolve the noise over multiple frames. Without TAA, the noise is directly visible.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| G | PCF disk rotation jittered by taa_frame_count; TAA resolves over frames. | Effective with TAA. Visible noise without TAA. |
| F | DPCF/PCSS temporalNoise offset. "Tolerable only with TAA temporal accumulation." | Effective with TAA. Documented as unacceptable without. |
| U | Stochastic shadow evaluation resolved by TSR. VSM avoids per-pixel noise. | VSM path avoids the problem entirely. MegaLights path temporal-dependent. |
| H | Not explicitly documented as temporal-dependent for shadows. PCSS at High quality. | Standard. |
| O | ESM (no per-frame noise). | N/A (different technique avoids the problem). |

**Target severity: MEDIUM** -- With TAA active (required for target), PCSS noise converges within a few frames. During rapid camera pans, convergence may lag. [Confidence: HIGH]

---

## 2. Shadow Artifacts

### 2.1 Shadow Acne / Peter-Panning

**Description:** Self-shadowing artifacts (shadow acne: dark speckling on lit surfaces) or gap between object and its shadow (peter-panning from excessive bias).

**Cause:** Depth bias too low causes self-shadowing; too high causes shadow detachment. Balancing requires per-cascade and per-light tuning.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | Normal bias, receiver plane bias, per-cascade tuning. VSM: Nanite rasterization precision. | Excellent. VSM's high resolution reduces aliasing that triggers acne. |
| H | Shadow bias, normal bias, per-light configuration. | Standard. |
| G | Configurable bias, normal offset. | Standard. |
| F | Polygon offset, normal bias, constant bias, stable cascade transitions. | Standard. |
| O | ESM inherently softer (reduces acne visibility). Bias per shadow map. | ESM hides acne but at cost of contact-hardening loss. |

**Consensus: Universal problem. All engines mitigate with depth + normal bias.** [CONVERGENT]

**Target severity: MEDIUM** -- At RTS distance, individual shadow acne spots are less visible. But peter-panning (shadow detachment) is visible because it breaks the grounding effect. [Confidence: HIGH]

### 2.2 Cascade Transition Banding

**Description:** Visible boundary where one CSM cascade transitions to the next, with a sudden change in shadow resolution or filter width.

**Cause:** Adjacent cascades have different shadow map resolutions. At the transition distance, the pixel coverage per shadow texel changes abruptly.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | VSM clipmap with page-level resolution. Smoother transition than discrete cascades. | Good. Per-page resolution avoids hard cascade boundaries. |
| H | Cascade blending (smooth transition between cascades). | Standard. |
| G | No smooth cascade blending documented. TAA partially masks. | Limited. |
| F | Cascade transition shadows fade. "Shadow far attenuation fades out." | Limited. |
| O | Configurable cascade count. No smooth blending documented. | Limited. |

**Target severity: MEDIUM** -- At RTS distance, the camera covers a wide depth range, making cascade transitions more likely to be visible. [Confidence: HIGH]

### 2.3 VSM Page Pool Overflow (Unreal-Specific)

**Description:** Shadow data loss when too many virtual shadow map pages need updating in a single frame, exceeding the page pool capacity.

**Cause:** Dynamic objects invalidate cached pages. Many simultaneous dynamic shadow casters exhaust the page pool.

**Engine mitigations:**
| Engine | Mitigation |
|--------|-----------|
| U | Tunable pool size. Priority-based page allocation. Aggressive invalidation mode as fallback. |

**Target severity: HIGH** -- Quarrying produces continuous dynamic debris, potentially invalidating many shadow pages per frame. Pool size must be tuned for the destruction rate. [Confidence: MEDIUM -- depends on debris shadow budget]

### 2.4 ESM Light Bleeding (O3DE-Specific)

**Description:** Light leaking through thin geometry or at sharp shadow boundaries.

**Cause:** ESM's exponential depth comparison produces incorrect results when the depth distribution violates its assumptions (thin occluders, high-contrast transitions).

**Engine mitigations:**
| Engine | Mitigation |
|--------|-----------|
| O | ESM exponent tuning. Accepts light bleeding as tradeoff for uniform soft shadows. |

**Target severity: LOW** -- This is O3DE-specific and would not affect the target unless ESM were chosen as the shadow filtering method. [Confidence: HIGH]

---

## 3. Lighting Artifacts

### 3.1 GI Light Leaking Through Thin Geometry

**Description:** Indirect light bleeding through walls, floors, or thin rock formations.

**Cause:** SDF-based GI (U Lumen, G SDFGI) cannot represent sub-resolution geometry. SDFs smooth over thin features, allowing light to pass through.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | Lumen HWRT path avoids SDF limitation. Two-sided foliage materials. Mesh Distance Field quality tuning. | HWRT solves it. SWRT path (deprecated) leaks. |
| G | SDFGI cascade resolution tuning. | Limited. Cannot resolve sub-cascade-voxel geometry. |
| H | SSGI is screen-space (no SDF). Does not have this specific artifact. | N/A. |
| O | DiffuseProbeGrid uses RT rays (no SDF). | RT probes avoid this artifact. |

**Target severity: MEDIUM** -- Quarry walls are thick geological formations (not thin). Thin features (tool handles, scaffolding) may leak. [Confidence: MEDIUM]

### 3.2 GI Splotchy/Noisy Output at Low Settings

**Description:** Visible noise or splotchy patches in indirect lighting, especially in low-light conditions.

**Cause:** Insufficient ray budget for GI probes or screen-space samples. Temporal convergence requires many frames.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | Lumen quality settings (ray count, temporal accumulation frames). | Higher settings reduce noise at GPU cost. |
| G | SDFGI cascade resolution and update rate. | Higher resolution reduces splotching. |
| H | SSGI sample count and temporal denoising. | More samples improve quality. |
| O | DiffuseProbeGrid probe density and accumulation frames. | More probes, more frames. |

**Target severity: MEDIUM** -- At RTS distance, GI noise is less visible than at close range. However, nighttime quarry scenes with low indirect light amplify noise visibility. [Confidence: MEDIUM]

### 3.3 Single-IBL Incorrect Ambient (Filament-Specific)

**Description:** Indoor or shaded areas receive outdoor IBL ambient, producing incorrect lighting color and intensity.

**Cause:** Single global IBL cubemap cannot represent spatially-varying environments. No probe blending system.

**Target severity: CRITICAL (for Filament)** -- Any engine using single-IBL-only for the quarry target with caves and overhangs would have visibly incorrect ambient lighting. [Confidence: HIGH]

---

## 4. Geometry Artifacts

### 4.1 LOD Popping

**Description:** Visible discontinuity when a mesh switches between LOD levels.

**Cause:** Discrete LOD transition without crossfade. Mesh geometry changes abruptly at a distance threshold.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | Nanite: continuous LOD with sub-pixel error metric. No discrete transitions. | Eliminates the problem entirely for Nanite geometry. |
| H | Dithered LOD crossfade. | Effective. Transition is gradual. |
| G | Hysteresis (different transition thresholds for switching in vs out). TAA partially masks. | Limited. Pop is still visible on large LOD jumps. |
| O | Three LOD strategies but no crossfade documented. | Limited. |
| F | No crossfade. | Visible pop on LOD transitions. |

**Target severity: HIGH** -- RTS camera views many objects simultaneously at varying distances. LOD pop is noticeable when objects cross transition thresholds, especially in camera pans. [Confidence: HIGH]

### 4.2 Alpha-Test Foliage Aliasing

**Description:** Jagged, shimmering edges on alpha-tested geometry (leaves, grass, wire fences).

**Cause:** Binary alpha threshold creates hard edges that alias at sub-pixel scale. TAA jitter makes the threshold sample differently each frame.

**Engine mitigations:**
| Engine | Mitigation | Effectiveness |
|--------|-----------|--------------|
| U | Nanite foliage (experimental, 5.7) with voxelization. TSR thin geometry detection. | Best handling. Nanite foliage eliminates alpha-test aliasing by using real geometry. |
| H | Alpha-to-coverage via MSAA. TAA smooths alpha edges. LOD crossfade reduces distant geometry. | Good. Standard approach. |
| G | Alpha-test + TAA/MSAA. No specialized foliage path. | Adequate. Sorting issues with transparent foliage. |
| O | Standard alpha-test + MSAA 2x. No TAA by default. | Weak. MSAA 2x provides minimal edge smoothing. |
| F | Alpha-masked + MSAA. TAA ghosts on wind-animated foliage (no MV). | Weak. Animated foliage guaranteed to ghost. |

**Target severity: MEDIUM** -- Quarry environment has limited foliage. Relevant for vegetation around the quarry perimeter and any grass/bushes. [Confidence: HIGH]

### 4.3 Transparency Sorting Failures

**Description:** Incorrect draw order for overlapping transparent objects, producing visual "popping" or incorrect blending.

**Cause:** Per-object back-to-front sorting. Objects with large bounding boxes or intersecting volumes sort incorrectly.

**Engine mitigations:** None effective. All five engines use per-object sorted alpha blending. No OIT in any default path. [CONVERGENT failure mode]

**Target severity: MEDIUM** -- Transparent objects in the quarry target include water puddles, dust particles, glass windows. Intersecting transparent objects are relatively rare in RTS view. [Confidence: HIGH]

---

## 5. Material Artifacts

### 5.1 GBuffer Normal Precision Loss (Deferred Engines)

**Description:** Loss of fine normal detail due to normal compression in the G-buffer.

**Cause:** Octahedral encoding in 8-bit channels (12-12 bit packing in H) loses angular precision compared to full-precision normals.

**Engine mitigations:**
| Engine | Mitigation |
|--------|-----------|
| U | Substrate adaptive GBuffer: variable precision per pixel. Legacy: octahedral or scaled/biased in RGBA8. |
| H | High Precision Normal Buffer option (R16G16B16A16). Default 12-12 octahedral has known precision loss. |
| G | N/A (forward, no GBuffer normal compression). |
| F | N/A (forward). |
| O | Octahedral R10G10B10A2_UNORM (higher precision than H's default). |

**Target severity: LOW** -- At RTS distance, fine normal detail is less perceptible. Geological materials typically have large-scale normal variation rather than fine detail. [Confidence: HIGH]

### 5.2 Clear Coat Energy Non-Conservation (Godot-Specific)

**Description:** Clear coat layer in Godot does not properly account for energy conservation, causing the underlying surface to appear too bright.

**Cause:** Godot source code contains a TODO for clear coat energy conservation. The implementation adds a second GGX lobe without attenuating the base layer.

**Target severity: LOW** -- Clear coat is rarely needed for geological materials. Only relevant for painted worker equipment. [Confidence: HIGH]

---

## 6. Post-Processing Artifacts

### 6.1 Auto-Exposure Temporal "Pumping"

**Description:** Rapid oscillation of scene brightness when the camera view alternates between very bright and very dark areas.

**Cause:** Auto-exposure adaptation speed causes overshoot/undershoot when luminance distribution changes rapidly.

**Engine mitigations:**
| Engine | Mitigation |
|--------|-----------|
| U | Histogram with clamped adaptation range. Manual override CVARs. |
| H | Histogram percentile clipping. Metering masks. Curve mapping mode. Physical Camera mode. |
| G | Temporal adaptation with configurable speed (min/max EV). |
| O | Eye adaptation with persistent buffer, configurable speed. |
| F | Application-driven (no built-in adaptation = no pumping, but also no auto response). |

**Target severity: MEDIUM** -- RTS camera panning between sunlit quarry and shaded cave interior could trigger pumping. Histogram percentile clipping (H) is the most robust mitigation. [Confidence: MEDIUM]

### 6.2 HDR Precision Loss (Highlight Clamping)

**Description:** Bright specular highlights or sun reflections lose detail by clamping to maximum value in the HDR buffer.

**Cause:** R11G11B10F format has limited range. Without pre-exposure, physical sun intensity can exceed representable range.

**Engine mitigations:**
| Engine | Mitigation |
|--------|-----------|
| F | Pre-exposure (previous frame exposure applied before storage). |
| U | Pre-exposure. |
| H | Pre-exposure. |
| G | RGBA16F format (larger range). No pre-exposure. |
| O | R16G16B16A16_FLOAT (largest range). No pre-exposure. |

**Target severity: LOW** -- Mitigated by format choice (RGBA16F) or pre-exposure. Becomes a concern only with R11G11B10F without pre-exposure. [Confidence: HIGH]

---

## 7. Screen-Space Artifacts

### 7.1 Screen-Space Effect Edge Failure

**Description:** SSAO, SSR, SSGI, and contact shadows produce incorrect results or gaps at screen edges because off-screen data is unavailable.

**Cause:** Screen-space techniques can only use data visible in the current frame. Objects, reflectors, and occluders outside the viewport are invisible to these techniques.

**Engine mitigations:**
| Engine | Mitigation |
|--------|-----------|
| U | Lumen HWRT for off-screen GI and reflections. |
| H | SSR Mixed mode with RT fallback for off-screen. APV/probes for off-screen GI. |
| G | SDFGI/VoxelGI specular as fallback for off-screen reflections. Reflection probes. |
| O | Probe-based reflections as fallback. |
| F | Single IBL cubemap as sole fallback. |

**Consensus: Fallback chains (probes, IBL, RT) mitigate screen-space edge failure.** The quality of the fallback determines how visible the artifact is. [Confidence: HIGH]

**Target severity: HIGH** -- Isometric/RTS cameras show a fixed viewport angle. Screen edges are always present. Workers and objects frequently enter and leave the viewport. Robust fallback chains are essential. [Confidence: HIGH]

### 7.2 SSAO Halo at Depth Discontinuities

**Description:** Light/dark halo artifacts at sharp depth transitions (object silhouettes against distant backgrounds).

**Cause:** Half-resolution SSAO sampling blends foreground and background depth values, producing incorrect AO at discontinuities. Bilateral blur helps but cannot fully eliminate.

**Engine mitigations:**
| Engine | Mitigation |
|--------|-----------|
| G | Deinterleaved rendering reduces halo. Depth-aware blur. |
| F | Quality settings control sample count. Bilateral blur. |
| U | GTAO with optional temporal filter. |
| O | Half-res R8_UNORM (lowest precision). Bilateral blur. |
| H | Async compute SSAO with multi-bounce correction. |

**Target severity: MEDIUM** -- At RTS distance, individual halos are small. But with many objects (workers, buildings, debris), cumulative halos can degrade the scene. Higher SSAO resolution or depth-aware upsampling mitigates. [Confidence: HIGH]

---

## Summary: Target-Critical Artifacts

| Rank | Artifact | Severity | Primary Cause | Consensus Mitigation |
|------|----------|----------|--------------|---------------------|
| 1 | TAA ghosting on dynamic objects | CRITICAL | Missing/incorrect per-object motion vectors | Per-object MV + neighborhood clamping [4/5] |
| 2 | Screen-space effect edge failure | HIGH | Off-screen data unavailable | Fallback chains: probes, RT, IBL [CONVERGENT] |
| 3 | Temporal reconvergence on camera cuts | HIGH | No cross-subsystem temporal reset | No robust solution exists [UNIVERSAL GAP] |
| 4 | LOD popping | HIGH | Discrete LOD transitions | Nanite (U), dithered crossfade (H), TAA (G) |
| 5 | Thin geometry shimmer | HIGH | Sub-pixel TAA instability | Thin geometry detection (U), roughness limiter (G) |
| 6 | Cascade transition banding | MEDIUM | CSM resolution discontinuity | VSM (U), cascade blending (H) |
| 7 | Shadow acne / peter-panning | MEDIUM | Depth bias tuning | Normal + depth bias [CONVERGENT] |
| 8 | SSAO halo at depth edges | MEDIUM | Half-res depth blending | Depth-aware blur, higher res [CONVERGENT] |
| 9 | PCSS shadow noise | MEDIUM | Stochastic sampling pre-convergence | TAA temporal resolve [CONVERGENT] |
| 10 | GI light leak through thin geometry | MEDIUM | SDF resolution limitation | HWRT (U), thicker geometry |
