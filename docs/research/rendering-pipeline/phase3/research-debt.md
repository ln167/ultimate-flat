# Phase 3: Research Debt

```
Phase:          3 (Final Deliverables)
Scope:          Unknowns sorted by importance with resolution paths
Target:         High-end visceral realism at RTS/isometric distance
Sources:        All Phase 2 synthesis documents, all Phase 1 engine reports
Engines:        Godot 4.6.2 (G), Filament v1.70.2 (F), Unreal 5.7 (U), O3DE 25.10.2 (O), Unity HDRP 6.3 LTS (H)
Date:           2026-04-02
```

---

## Classification

| Category | Meaning |
|----------|---------|
| **BLOCKING** | Must resolve before architecture decisions. Something is blocked by this unknown. |
| **IMPORTANT** | Should resolve. Will not stop progress but may cause rework if wrong. |
| **NICE-TO-KNOW** | Deepens understanding. Not decision-critical. |

---

## BLOCKING

### B1. Virtual Geometry Performance Under Continuous Mesh Creation/Destruction

**What is unknown:** How Nanite-style virtual geometry systems respond to high-rate dynamic mesh creation and destruction (fracture debris: 100+ fragments/second). Published documentation and performance data assume mostly-static scene graphs with infrequent mesh changes.

**Why it matters:** The quarry target involves continuous rock fracture generating debris fragments, each of which may need to be registered in the GPU-driven rendering pipeline. If cluster DAG rebuild, BLAS/TLAS update, or visibility buffer registration costs scale linearly with fragment creation rate, virtual geometry may not be viable for the interaction layer.

**What is blocked:** Architecture decision on whether to pursue virtual geometry for debris/fragment rendering or use a separate lightweight rendering path (instanced cubes, imposters) for transient fragments.

**Where to look next:**
- Unreal Chaos destruction system benchmarks with Nanite-enabled debris at scale
- BLAS/TLAS incremental update costs in Vulkan/D3D12 documentation
- Community benchmarks for Nanite with physics-driven dynamic meshes

**Estimated effort:** 1-2 days of targeted benchmarking in Unreal with destruction scenarios.

---

### B2. Real-Time GI Convergence Under Active Geometry Destruction

**What is unknown:** How Lumen Surface Cache recapture, SDFGI cascade SDF rebuild, and DiffuseProbeGrid irradiance accumulation behave when world geometry is being continuously modified (quarrying removes rock, changes cliff shape, opens caves).

**Why it matters:** All real-time GI systems build persistent data structures (surface cache atlas, SDF volumes, irradiance probes) from world geometry. Continuous quarrying modifies this geometry, potentially requiring constant rebuilds that exceed per-frame budgets or causing visible convergence artifacts during active work.

**What is blocked:** Architecture decision on GI approach. If Lumen's Surface Cache cannot keep up with quarrying rate, an alternative GI strategy (pre-computed with incremental updates, or simpler screen-space-only) may be necessary.

**Where to look next:**
- Instrument Lumen Surface Cache recapture cost during active terrain deformation in Unreal
- Measure SDFGI cascade rebuild latency when SDF source geometry changes in Godot
- Profile DiffuseProbeGrid convergence time after probe invalidation in O3DE

**Estimated effort:** 2-3 days of instrumented testing per engine.

---

### B3. Shadow Caching Invalidation Granularity for Terrain Modification

**What is unknown:** The invalidation granularity of shadow caching systems when terrain geometry is modified locally. VSM (Unreal) invalidates per-page (128x128 texels). Traditional shadow caching (G, H) invalidates per-object. If terrain is a single large mesh, local modification may invalidate the entire shadow cache.

**Why it matters:** Shadow caching is identified as a high-priority optimization for the quarry target (persistent geological features should have near-zero shadow cost). If local quarrying invalidates shadows for the entire terrain, caching provides no benefit.

**What is blocked:** Architecture decision on terrain representation for shadow rendering. May need to subdivide terrain into per-region meshes for granular shadow invalidation.

**Where to look next:**
- VSM page invalidation behavior documentation for terrain actors in Unreal
- Unity/Godot shadow cache dirty-tracking granularity (per-mesh vs per-material vs per-region)
- Test: modify one vertex of a large terrain mesh and observe which shadow pages/atlas regions are re-rendered

**Estimated effort:** 1 day per engine for targeted testing.

---

### B4. GPU Culling Pipeline Interaction with High-Frequency Object Registration

**What is unknown:** The cost of registering/unregistering objects in GPU-driven rendering pipelines (Nanite instance buffer, GPU Resident Drawer BRG) when objects are created and destroyed frequently (debris, fragments).

**Why it matters:** GPU-driven rendering assumes a relatively stable instance list. If registration/deregistration has non-trivial CPU or GPU overhead per object, high-frequency fragment creation (quarrying, explosions) may overwhelm the pipeline.

**What is blocked:** Architecture decision on whether debris fragments should participate in the main GPU-driven pipeline or use a separate lightweight path.

**Where to look next:**
- Nanite instance registration cost profiling (AddComponent/RemoveComponent overhead)
- Unity GPU Resident Drawer BatchRendererGroup add/remove batch cost
- Community reports on dynamic instance management in GPU-driven pipelines

**Estimated effort:** 1-2 days of profiling.

---

## IMPORTANT (Non-Blocking)

### I1. PCSS Noise Convergence Rate at RTS Camera Pan Speeds

**What is unknown:** How many TAA frames are needed for PCSS shadow noise to converge to perceptually-clean output at typical RTS camera pan speeds. All engines that use PCSS rely on TAA temporal accumulation to resolve the stochastic noise, but convergence frame counts under motion are not documented.

**Why it matters:** If PCSS requires 8+ frames to converge but the camera pans at a rate that invalidates most history data each frame, shadow quality during panning may be worse than expected.

**Where to look next:** Render PCSS shadows at fixed jitter patterns, measure per-frame noise (PSNR or variance) relative to a reference (high sample count), and plot convergence curves at representative pan speeds.

**Estimated effort:** 0.5 days with a test harness.

---

### I2. Contact Shadow Effectiveness at RTS Camera Distance

**What is unknown:** Whether screen-space contact shadows (depth ray march) resolve meaningful detail for small objects at typical RTS/isometric camera distances. At RTS distance, worker feet may cover 2-3 pixels, and tool edges may be sub-pixel.

**Why it matters:** Contact shadows are identified as a HIGH priority for the target (grounding workers, tool contact). If pixel coverage at RTS distance is too small for contact shadows to contribute, the GPU cost is wasted.

**Where to look next:** Render representative quarry scene at target RTS camera distance. Compare with/without contact shadows. Measure pixel coverage of contact shadow effects on target objects (worker feet: ~3px, tool edges: ~1px).

**Estimated effort:** 0.5 days with a test scene.

---

### I3. Pre-Exposure Interaction with Rapid Luminance Changes

**What is unknown:** How pre-exposure (applying previous frame's exposure before HDR storage) behaves during rapid luminance changes (dynamite flash, entering cave, transitioning from shadow to sunlight).

**Why it matters:** Pre-exposure uses the previous frame's exposure value. If luminance changes dramatically between frames, the pre-exposure value is stale, potentially causing one-frame highlight clipping or darkening.

**Where to look next:** Document exposure adaptation speed and pre-exposure error during rapid luminance transitions in engines with pre-exposure (F, U, H). Measure worst-case error in terms of EV stops.

**Estimated effort:** 0.5 days of analysis.

---

### I4. Volumetric Fog Temporal Trail Artifacts During Active Destruction

**What is unknown:** How froxel-based volumetric fog with temporal reprojection handles rapidly-appearing/disappearing light sources and density changes (explosion flash, dust cloud from rock fracture).

**Why it matters:** Unreal's documentation warns that temporal reprojection causes trails on fast-moving lights (flashlights, muzzle flashes). Quarrying with dynamite creates sudden, bright, short-lived light events that may produce visible fog trails.

**Where to look next:** Test volumetric fog behavior with rapidly-spawning/despawning point lights and density sources in Unreal, Godot, and Unity HDRP. Document trail duration and visibility.

**Estimated effort:** 0.5 days per engine.

---

### I5. Decal System Performance with Many Simultaneous Active Decals

**What is unknown:** Scalability of decal systems (cluster-indexed, DBuffer, tile-culled) when hundreds of decals are active simultaneously (chisel marks, tool damage patterns accumulated over play sessions).

**Why it matters:** The quarry target accumulates surface modifications over time. If decal count scales linearly in rendering cost without a budget/culling mechanism, performance degrades as the quarry is worked.

**Where to look next:** Benchmark decal rendering cost vs active decal count in G (cluster-indexed), U (DBuffer), H (DBuffer + Surface Gradients). Identify per-engine scalability limits and LOD/culling strategies.

**Estimated effort:** 1 day of benchmarking.

---

### I6. Camera-Relative Rendering Precision Threshold for Target World Size

**What is unknown:** At what world size (in meters from origin) floating-point precision loss becomes visible as vertex jitter without camera-relative rendering.

**Why it matters:** The target has a large world map. Without camera-relative rendering, objects far from origin (>5km) jitter visibly. The exact threshold depends on vertex precision requirements at the target camera distance.

**Where to look next:** Calculate worst-case vertex position error at target world extents using 32-bit float. Compare to pixel coverage at RTS camera distance. Determine if jitter would be visible.

**Estimated effort:** 0.5 days of analysis.

---

### I7. Tonemapper Hue Shift Impact on Geological Material Perception

**What is unknown:** Whether ACES tonemapping hue shift (known to shift blues toward purple and saturated reds toward orange) visually impacts the perception of geological materials at the target quality level.

**Why it matters:** Geological materials (reddish sandstone, blueish shale, gray granite) have specific expected color ranges. If ACES shifts these colors noticeably, an alternative tonemapper (AgX, PBR Neutral) may be necessary for geological accuracy.

**Where to look next:** Side-by-side comparison of ACES, AgX, and PBR Neutral tonemapping on representative geological material swatches with known reference colors.

**Estimated effort:** 0.5 days with test materials.

---

### I8. Multi-Bounce AO vs Lumen-Implicit AO Quality Comparison

**What is unknown:** Whether explicit multi-bounce AO correction (Filament's 4-technique approach, Unity HDRP's multi-bounce approximation) provides visible improvement over Lumen's inherently multi-bounce GI.

**Why it matters:** If the GI system already handles multi-bounce correctly, explicit AO multi-bounce correction may be redundant computation.

**Where to look next:** Compare AO-only pass output in engines with and without multi-bounce correction, holding GI constant. Evaluate whether the correction is visible with and without GI active.

**Estimated effort:** 0.5 days of comparison.

---

## NICE-TO-KNOW

### N1. Exact BRDF Quality Difference: Hammon V vs Full Smith-GGX Correlated V

**What is unknown:** The perceptual difference between Godot's Hammon visibility term and Filament/Unity's full Smith-GGX correlated visibility term on geological materials.

**Why it matters:** If the difference is negligible at RTS distance, a simpler visibility term saves ALU per fragment per light. If visible, the more expensive term is justified.

**Where to look next:** Render identical geological materials with both V terms. Compare at RTS distance and close-up. The difference is expected to be in grazing-angle specular on rough surfaces.

**Estimated effort:** 0.25 days.

---

### N2. Filament's 64-Bit Sort Key Design for Draw Call Optimization

**What is unknown:** The full decomposition of Filament's 64-bit radix-sorted command key and whether its material-id grouping strategy achieves lower state change counts than other engines' approaches.

**Why it matters:** Understanding the most sophisticated sort key design could inform draw call batching strategy.

**Where to look next:** Filament source code (RenderPass.h, CommandStream.h). Analyze key bit layout and compare state change counts to Unity SRP Batcher and Godot material-sorted lists.

**Estimated effort:** 0.5 days of source analysis.

---

### N3. O3DE FallbackConnection Mechanism Implementation Details

**What is unknown:** How O3DE's FallbackConnection in JSON pass templates handles data format and resolution mismatches when bypassing a disabled pass.

**Why it matters:** Understanding the most flexible pipeline configuration mechanism could inform data-driven pass management design.

**Where to look next:** O3DE source code for FallbackConnection resolution. Test cases: disable a pass that changes format or resolution, observe how downstream consumers handle the bypass.

**Estimated effort:** 0.5 days.

---

### N4. Unity HDRP Surface Gradients for Decal Normal Accumulation

**What is unknown:** The full implementation details of Unity HDRP's Surface Gradient technique for accumulating decal normals without the 45-degree constraint of additive normal blending.

**Why it matters:** If decals are heavily used for tool damage marks, correct normal blending across many overlapping decals becomes important for visual quality.

**Where to look next:** Unity HDRP source (DecalSystem.cs, DecalNormalBuffer shader). MJP's Surface Gradient paper referenced by Unity documentation.

**Estimated effort:** 0.5 days.

---

### N5. Exact Memory Overhead of TSR History Resurrection

**What is unknown:** The memory cost of maintaining the Texture2DArray of multiple history frames for TSR history resurrection.

**Why it matters:** Understanding the memory-quality tradeoff informs whether multi-frame history is worth the memory cost at target resolution.

**Where to look next:** Measure TSR Texture2DArray allocation size at 1080p, 1440p, 4K in Unreal. Count number of history frames stored.

**Estimated effort:** 0.25 days.

---

### N6. SH Ringing Artifacts on Geological Materials with Sharp Ambient Transitions

**What is unknown:** Whether L1 (3-band) spherical harmonics produce visible ringing artifacts on geological materials in scenes with sharp ambient transitions (cave mouth, deep shadow edge).

**Why it matters:** If SH-based ambient probes ring visibly on rock surfaces at shadow boundaries, higher-order SH or alternative representations may be needed.

**Where to look next:** Render SH-based ambient on geological test scene with sharp indoor/outdoor transition. Evaluate ringing visibility at RTS distance.

**Estimated effort:** 0.25 days.

---

### N7. Temporal Dithering in Color Grading (Filament-Specific)

**What is unknown:** How Filament's temporal dithering in the color grading pipeline interacts with TAA to reduce banding in low-contrast gradients.

**Why it matters:** Banding in sky gradients or large flat surfaces at RTS distance may be visible. Temporal dithering + TAA could be an effective low-cost mitigation.

**Where to look next:** Filament source code for temporal dithering implementation in color grading pass. Test visibility of banding with/without temporal dithering on flat geological surfaces.

**Estimated effort:** 0.25 days.

---

## Summary by Priority

| Priority | Count | Items |
|----------|-------|-------|
| BLOCKING | 4 | B1 (virtual geometry + destruction), B2 (GI + destruction), B3 (shadow cache granularity), B4 (GPU culling + registration) |
| IMPORTANT | 8 | I1 (PCSS convergence), I2 (contact shadow distance), I3 (pre-exposure latency), I4 (volumetric fog trails), I5 (decal scalability), I6 (camera-relative threshold), I7 (tonemapper hue shift), I8 (multi-bounce AO redundancy) |
| NICE-TO-KNOW | 7 | N1 (BRDF V term), N2 (sort key design), N3 (FallbackConnection), N4 (Surface Gradients), N5 (TSR memory), N6 (SH ringing), N7 (temporal dithering) |

**Total estimated effort to resolve all BLOCKING items:** 5-8 days of targeted testing and profiling.
**Total estimated effort to resolve all IMPORTANT items:** 4-5 days.
**Total estimated effort to resolve all NICE-TO-KNOW items:** 2-3 days.

All four BLOCKING items share a common theme: **how do rendering systems designed for mostly-static scenes behave under the continuous dynamic world modification that defines the quarry target?** This is the central open question that Phase 1/2 research could not answer because no engine explicitly documents this scenario.
