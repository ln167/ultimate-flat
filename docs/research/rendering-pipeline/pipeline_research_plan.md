# Rendering Pipeline Research Plan

**Date:** 2026-04-02
**Status:** Approved, awaiting execution
**Goal:** Produce decision-ready knowledge about how modern game engines achieve realistic real-time rendering, structured so we can later make informed architecture choices for our own pipeline. No implementation decisions until synthesis is complete.

**Quality target:** High-end visceral realism at RTS/isometric camera distance. The world must feel real and tangible. This is not a cartoon. Visual fidelity is a core requirement, not polish.

---

## 1. Research Structure

### Two tracks (always parallel)

| Track | Question it answers |
|-------|-------------------|
| **Architecture** | How is the renderer built? Passes, data flow, frame graph, resource management, shader/material organization, CPU/GPU division. |
| **Image Quality** | Why does the result look real? Which features drive perceived realism, which artifacts they prevent, which conditions they require. |

### Three phases

| Phase | What | Parallelism | Exit gate |
|-------|------|-------------|-----------|
| **Phase 1: Engine Deep Dives** | One subagent per engine. Structured report using rigid shared schema. Both tracks. | 5 agents in parallel | See Section 9 |
| **Phase 2: Cross-Engine Synthesis** | 4 synthesis agents consume Phase 1 reports. Normalize, compare, extract patterns. | 4 agents in parallel | See Section 9 |
| **Phase 3: Master Synthesis** | Consume Phase 2 outputs. Produce final deliverables: executive summary, canonical pipeline map, realism decomposition, technique classification, consensus/disagreement, failure mode atlas, research debt. | Sequential | See Section 9 |

---

## 2. Version Pins

Every engine is pinned to an immutable release. No "main @ latest" or moving targets.

| Engine | Release Tag | Commit SHA | Source Access | Docs |
|--------|-------------|-----------|---------------|------|
| **Godot** | `4.6.2-stable` | Record at research start | Full source (C++) | `stable` branch (4.6) docs |
| **Filament** | `v1.70.2` | `c772b06` | Full source (C++) | Release-matched docs |
| **Unreal** | `5.7` | Record at research start | Source (Epic license) + public docs | `5.7` branch docs |
| **O3DE** | `25.10.2` | Record at research start | Full source (C++) | Release-matched docs |
| **Unity** | `6.3 LTS` | N/A (no full source) | Official docs + publicly inspectable package/shader sources; no full engine C++ source | LTS docs + exact `com.unity.render-pipelines.high-definition` package version from manifest |

### Immutable reference rule

For every engine, the report header must record:
- Exact release tag
- Commit SHA (where available)
- Exact docs branch or snapshot date
- Exact package version (Unity HDRP)
- Archived/local copy path if docs may change later

---

## 3. Citation & Evidence Rules

### Evidence hierarchy

| Rank | Source Type | Tag |
|------|-----------|-----|
| 1 (highest) | Source code + official documentation | `[SOURCE]` |
| 2 | Engine papers / official presentations (GDC, SIGGRAPH) | `[PAPER]` |
| 3 | Developer talks / official blog posts | `[TALK]` |
| 4 (lowest) | Third-party blog posts, videos, tutorials | `[3P]` |

### What counts as a "claim"

Anything substantive about:
- Pipeline structure
- Pass ordering or dependencies
- Data formats / layouts
- Algorithm choice
- Quality impact
- Performance / cost characteristics
- Limitations / failure modes

### Verification states

Every claim is tagged with one of:
- **verified-in-source** — traced to specific file + line range
- **verified-in-docs** — confirmed in official documentation
- **inferred** — derived from indirect evidence, stated as inference

### Confidence levels

Every claim is tagged: **high** / **medium** / **low**

### Conflict resolution

When source code, docs, and talks disagree:
1. Report all sides explicitly with evidence
2. Resolve by priority: source code > official docs > official talks/papers > third-party
3. If unresolvable, mark as a **contradiction**, not a conclusion

### Negative claims

If a report states an engine does NOT appear to use a technique:
- Phrase as: "not found in examined sources"
- Never phrase as: "engine does not use X" (unless directly verified as a deliberate omission documented in source/docs)

### Citation format

- Source code: `file/path.cpp:123-145 [SOURCE]`
- Documentation: `doc URL or path + section title [SOURCE]`
- Papers/presentations: `title, speaker/org, year/event, timestamp or slide number [PAPER]`
- Talks: `title, speaker/org, year/event, timestamp [TALK]`
- Third-party: `title, author, URL, date accessed [3P]`

### Minimum citation density

Every section must have enough citations that a reviewer can trace the important conclusions without hunting. A section with only prose and no citations fails the exit gate.

---

## 4. Scope Boundaries

### In scope

1. **Rendering pipeline architecture** — pass structure, ordering, dependencies, full data flow
2. **Render graph / frame graph / pass scheduling** — how passes are declared, transient resource management, dependency resolution
3. **G-buffer and resource representations** — layouts, depth formats, normal encoding, lighting caches, probe structures, material parameter packing — wherever format affects quality
4. **BRDF / material model** — distribution function, geometry term, Fresnel, multiscatter, material system organization, shader permutation handling
5. **Lighting** — direct evaluation, light culling (clustered/tiled), area lights, punctual lights
6. **Shadows** — technique, resolution, filtering, cascade/page management, artifact prevention
7. **Ambient occlusion** — technique, integration point, quality/cost tradeoff
8. **Diffuse global illumination** — probes, radiance cascades, screen-space, voxel-based, hybrid, Lumen-style
9. **Specular reflections** (dedicated) — SSR, reflection probes, hardware RT reflections, reprojection, denoising, fallback blending, probe-to-SSR-to-RT fallback ladder
10. **IBL / environment lighting** — pre-filtered env maps, split-sum, diffuse irradiance, generation pipeline
11. **Temporal infrastructure** (first-class) — TAA/TSR/other accumulation, motion vectors, history buffers, reprojection, temporal denoising, jitter patterns, ghosting/shimmer tradeoffs, temporal instability failure cases
12. **Tonemapping / post-process** — operator choice, bloom, exposure adaptation, color grading, DOF, motion blur
13. **Geometry pipeline & visibility** — mesh submission, instancing, indirect draw, LOD, culling (frustum, occlusion, HZB), cluster/meshlet visibility, scene representation / acceleration structures (BVH, octree), ray tracing acceleration structures if used for real-time GI/shadows
14. **Scene categories that stress realism** — how each engine handles: foliage, translucency/transparency, particles/volumetrics, decals, emissives, skinned meshes, terrain/large scenes, nighttime/high-contrast
15. **Failure modes and artifact prevention** — shimmer, ghosting, shadow acne, light leaking, specular aliasing, temporal instability, LOD pop, transparency sorting — what each engine prevents and how
16. **Cost models** (per technique, not benchmarked) — GPU cost driver, CPU cost driver, memory/bandwidth, content assumptions, scaling behavior, hidden prerequisites, quality cliff conditions. Based on documented or source-inferable characteristics only.

### Out of scope (explicit exclusions)

1. **Our own engine code** — do not read, reference, or compare against
2. **Gameplay/runtime architecture** — unless it directly constrains rendering (e.g., ECS affecting draw submission)
3. **Editor/tooling UX** — entirely excluded
4. **Asset authoring / DCC workflows** — except where they impose runtime renderer constraints (e.g., "Nanite requires source meshes at millions of triangles")
5. **Build systems, project layout, general engine architecture** — unless directly required to understand rendering flow
6. **Vendor/API backend abstraction** (Vulkan vs D3D12 vs Metal) — unless backend choice materially changes rendering architecture
7. **Platform-specific optimization** (console, mobile) — prefer the engine's highest-fidelity mainstream desktop path; do not follow mobile/low-end fallbacks unless they are the default path for architectural reasons
8. **Offline / path-traced / final-frame rendering** — except as reference context
9. **No independent benchmarking or profiling** — only documented or source-inferable cost characteristics
10. **Feature wishlisting for our engine** — stays descriptive and comparative until synthesis is complete
11. **Legal / implementation copying decisions** — deferred to post-research; provenance tracked but not acted on
12. **Networking, audio, physics, AI** — entirely excluded
13. **Implementation planning** — no architecture recommendations for our engine until Phase 3 is complete, and even then only as decision-ready knowledge, not directives

---

## 5. Phase 1 — Engine Deep Dive Schema

### Report header (mandatory)

```
Engine:           [name]
Release Tag:      [exact tag]
Commit SHA:       [if available]
Docs Version:     [branch / snapshot date / URL]
Package Version:  [Unity HDRP only — exact package version]
Default Path:     [explicit statement of what "default high-fidelity desktop path" means for this engine]
Researcher:       [subagent identifier]
Date:             [research date]
Entry Points:     [list of main directories, files, docs, talks, and papers actually examined]
```

### Research workflow order

Phase 1 agents must work in this order to prevent premature interpretation:

1. Establish renderer entry points and record version snapshot
2. Map top-level pipeline / pass graph
3. Identify core resources and dataflow
4. Trace major subsystems (Sections D through L)
5. Fill stressed-scene / failure-mode sections (Sections M, N)
6. Only then write realism-driver conclusions (Section P) and narrative insights (Section S)

### Depth stopping rule

- Trace all default high-fidelity desktop paths for the pinned version
- Follow side paths only when they materially affect default visual output or are required to understand a primary system
- For large engines (Unreal especially): budget depth toward the most important subsystems rather than attempting exhaustive coverage of every path

### Section A: Pipeline Overview

- Forward, deferred, hybrid, or other? Why?
- Complete pass list in execution order
- High-level data flow diagram (ASCII — what feeds what)
- Frame graph / render graph system: how passes are declared, how transient resources are allocated, how dependencies are resolved
- CPU/GPU division: what work happens where, how draw calls are submitted

### Section A.5: Renderer Identity / Design Intent

Before diving into passes, state what problem this renderer appears optimized for:
- Filmic high-end desktop visuals
- Broad scalability across hardware
- Large world / open world rendering
- Authoring convenience / rapid iteration
- Mobile efficiency
- Low-latency interaction
- Hybrid legacy compatibility
- Other

This section informs how to interpret later architectural choices.

### Section B: Per-Pass Dataflow Artifact

**For every pass in the pipeline**, a structured entry:

```
Pass: [name]
  Inputs:              [list with formats]
  Outputs:             [list with formats]
  Coordinate spaces:   [screen, world, view, light, clip]
  Temporal deps:       [reads history? which buffers? reprojection?]
  Resource formats:    [exact texture/buffer formats where known]
  Update frequency:    [per-frame / persistent / rebuilt on camera cut / static until scene change / streamed/paged]
  Later consumers:     [which subsequent passes read this output]
  Cost driver:         [what makes this pass expensive]
  Evidence:            [SOURCE/PAPER/TALK/3P] + citation
```

This is the single most important artifact in Phase 1. No pass may be listed without this entry.

### Section C: Resource Representations

- G-buffer layout (exact channels, bit depths, encoding — e.g., octahedral normals in RG16)
- Depth buffer format and usage (reverse-Z, linear, etc.)
- Normal encoding method
- Material parameter packing
- Lighting caches, probe structures, irradiance storage
- Any quality-affecting format choices and why they were made
- Evidence for each claim

### Section D: Material / Shader System

- BRDF: distribution (GGX/Beckmann), geometry term (Smith, Schlick), Fresnel, multiscatter correction
- Material model: what parameters exist, how they're stored, what ranges
- Shader organization: uber-shader vs permutations vs graph-based
- Permutation/variant management: how combinatorial explosion is handled
- Shader language and compilation pipeline
- Evidence for each claim

### Section E: Lighting

- Direct light evaluation: per-pixel, per-tile, per-cluster
- Light culling method and data structures
- Punctual vs area light support
- Light count scalability
- Evidence for each claim

### Section F: Shadows

- Technique (CSM, VSM, ray-traced, virtual shadow maps, etc.)
- Resolution, atlas/page management
- Filtering (PCF, PCSS, ESM, etc.)
- Bias strategy and artifact prevention (acne, peter-panning)
- Temporal shadow stability
- Cost model
- Fallback ladder: primary method, first fallback, last-resort fallback, when the engine switches
- Evidence for each claim

### Section G: Diffuse Global Illumination

- Technique (probes, radiance cascades, screen-space, voxel, Lumen-style, none)
- Scene constraints required (e.g., "needs signed distance fields" or "requires mesh cards")
- Integration point in pipeline
- Fallback when GI system can't solve (indoor vs outdoor, dynamic vs static)
- Fallback ladder: primary, first fallback, last-resort, switching conditions
- Quality vs cost tradeoff at different scales
- Evidence for each claim

### Section G.5: Specular Reflections

Dedicated section — specular reflections are a distinct subsystem in modern engines:
- Screen-space reflections (SSR): method, quality, failure cases
- Reflection probes: placement, blending, parallax correction
- Hardware ray-traced reflections (if present)
- Reprojection and temporal denoising for reflections
- Fallback ladder: SSR → probes → IBL → skybox (or engine-specific order)
- When does the engine switch between methods?
- Denoising for ray-traced reflections
- Evidence for each claim

### Section H: Ambient Occlusion

- Technique (SSAO, GTAO, HBAO, ray-traced)
- Integration point: what it modifies (diffuse only? specular? IBL?)
- Temporal filtering if any
- Fallback ladder
- Evidence for each claim

### Section I: IBL / Environment Lighting

- Pre-filtered environment maps: generation method (GGX importance sampling, compute, offline)
- Split-sum approximation details
- Diffuse irradiance: SH probes, irradiance maps, other
- How IBL blends with dynamic GI
- Relationship to specular reflections fallback chain
- Evidence for each claim

### Section J: Temporal Infrastructure

- Anti-aliasing method (TAA, TSR, FXAA, MSAA, other)
- Jitter pattern (Halton, blue noise, other)
- Motion vector generation (per-object, per-pixel, camera-only)
- History buffer management (what's stored, how many frames, resolution)
- Reprojection method
- Temporal denoising: which subsystems use it (shadows, GI, AO, reflections) and how
- Ghosting mitigation (neighborhood clamping, variance clipping, confidence weighting)
- Known temporal instability failure cases and how they're handled
- Shimmer/flicker prevention
- Which systems depend on temporal accumulation to look acceptable at all?
- Evidence for each claim

### Section K: Tonemapping & Post-Process

- Tonemapping operator and why
- Bloom method
- Auto-exposure / adaptation
- Color grading pipeline
- DOF, motion blur if present
- Post-process ordering
- Evidence for each claim

### Section L: Geometry Pipeline & Visibility

- Mesh representation and submission (traditional, indirect, meshlets/clusters)
- Instancing strategy
- LOD system (discrete, continuous, Nanite-style)
- Culling (frustum, occlusion, HZB hierarchies)
- Cluster/meshlet visibility structures
- Scene representation / acceleration structures (BVH, octree, etc.)
- Ray tracing acceleration structures if used for real-time GI/shadows
- Evidence for each claim

### Section M: Stressed Scene Categories

For each category, how does this engine handle it, what artifacts/compromises exist, and what fallback applies:

- **Foliage** — alpha test, alpha-to-coverage, two-sided, wind animation
- **Translucency / transparency** — OIT, sorted, stochastic, hybrid
- **Particles / volumetrics** — rendering method, lighting integration, depth interaction
- **Decals** — deferred decals, screen-space, mesh-based
- **Emissives** — bloom interaction, exposure, contribution to GI
- **Skinned meshes** — GPU skinning, shadow interaction, temporal stability
- **Terrain / large scenes** — virtual texturing, streaming, LOD, draw distance
- **Nighttime / high-contrast** — exposure handling, shadow precision, noise/grain

### Section N: Failure Modes & Artifact Prevention

Dedicated section — what problems is this renderer designed to prevent:
- Shimmer / specular aliasing
- Ghosting from temporal accumulation
- Shadow acne / peter-panning / light leaking
- LOD pop / transition artifacts
- Transparency sorting failures
- Temporal instability under fast motion or disocclusion
- Any engine-specific known issues documented in source comments or bug trackers
- For each: what is the mitigation, and under what conditions does it fail?
- Evidence for each claim

### Section O: Cost Models

Per-technique summary (documented or source-inferable only):
- GPU cost driver
- CPU cost driver
- Memory / bandwidth cost
- Content assumptions (what must the art/content pipeline provide)
- Scales well / poorly with what (light count, triangle count, screen resolution, etc.)
- Hidden prerequisites (what other systems must exist for this to work)
- **Quality cliff**: the condition where this technique degrades sharply (too many lights, too much motion, thin geometry, alpha-heavy scenes, large disocclusions, low-resolution inputs, sparse probe coverage, etc.)

### Section P: Image Quality — Realism Drivers

Architecture track describes *how*. This section describes *why it looks real*:
- Geometry density / LOD / silhouette quality
- Material fidelity
- Direct lighting quality
- Shadow realism
- Indirect lighting contribution
- Atmospheric effects
- Post / exposure / tonemapping
- Temporal stability
- Scene composition dependencies
- **What is doing the heavy lifting visually?** Name the top 3-5 systems carrying most of the perceptual realism.
- What is this engine's single biggest visual strength?
- What is its most visible weakness?

This section must be written LAST, after all other sections are complete.

### Section Q: Unresolved Questions & Assumptions

- **Unresolved questions:** What couldn't be determined from available sources
- **Contradictions:** Found between source, docs, and talks — with evidence for each side
- **Assumptions made:** What assumptions were necessary, why, what evidence supports them, what would falsify them
- **Confidence gaps:** Areas where confidence is low and targeted follow-up would help

### Section R: Debuggability / Observability

Where source reveals it (not tooling UX, but renderer internals):
- Built-in debug views (G-buffer visualization, light complexity, overdraw)
- RenderDoc-friendly markers or GPU debug regions
- Pass visualization / frame graph inspection
- This section reveals renderer maturity — a renderer with rich debug views was built by someone who needed to diagnose it.

### Section S: Narrative Insights

This is the narrative half of the hybrid output format. Sections A-R are structured and comparable across engines. This section captures what does NOT fit in a template:

- What is unique, surprising, or non-obvious about this engine's rendering approach?
- What design decisions only make sense once you understand the full pipeline?
- What tradeoffs are deliberately accepted that wouldn't be obvious from the structured sections?
- What would you tell someone about this renderer that they couldn't learn from the template alone?

This section is free-form prose, but every substantive claim still requires a citation. Its purpose is to capture the "aha" insights that structured analysis tends to flatten.

### Empty section rule

An empty or minimal section is only allowed when explicitly marked:
- "Not applicable for this engine" (with reason), OR
- "Could not be determined from examined sources" (with description of what was searched)

Filling a heading with a single sentence or vague placeholder does NOT satisfy the exit gate.

---

## 6. Phase 2 — Cross-Engine Synthesis

Phase 2 agents consume all five Phase 1 reports. They do NOT read source code or research engines directly. Their job is normalization, comparison, and pattern extraction.

### Normalization rule

Before synthesis, each Phase 2 agent must adopt the shared glossary and canonical term map produced by Synthesis Agent 1. Terminology must not drift within or across synthesis documents.

### Synthesis Agent 1: Pipeline Architecture & Dataflow

- Normalize terminology across engines (build the glossary)
- Compare frame graph / render graph approaches
- Compare pass ordering and why engines chose different orders
- Map equivalent passes across engines (e.g., Godot's "sky pass" vs O3DE's "skybox pass" vs Unreal's "atmosphere pass")
- Identify structural patterns all/most engines share vs engine-specific choices
- Compare CPU/GPU division strategies
- Compare renderer design intent (from Section A.5) — how does stated intent explain architectural divergence?
- **Produce a cross-engine canonical pipeline map**: one synthesized pass graph showing common stages, optional stages, where engines diverge, where equivalent stages occur in different orders

### Synthesis Agent 2: Realism Drivers & Image Quality

- Cross-engine realism decomposition: for each realism bucket (geometry, materials, direct lighting, shadows, GI, atmospherics, post/exposure, temporal stability), which engines invest most and what techniques they use
- Separate three dimensions: **feature presence** vs **quality contribution** vs **robustness under stressed scenes**
- Identify what's "doing the heavy lifting" across engines — is it the same systems everywhere or do engines achieve realism through different combinations?
- Compare failure modes — which artifacts are universal concerns vs engine-specific
- Compare fallback ladders — how robust is each renderer when primary systems degrade
- Quality cliffs: cross-engine comparison of where things break down
- Stressed scene categories: which engines handle which edge cases well/poorly

### Synthesis Agent 3: Temporal Stability & Accumulation

- Compare TAA/TSR/temporal approaches across all engines
- Compare motion vector strategies
- Compare history buffer management
- Compare temporal denoising (which subsystems use it, how)
- Compare ghosting/shimmer mitigation strategies
- Identify consensus on temporal best practices vs divergent approaches
- Temporal failure cases: cross-engine comparison
- **Which systems depend on temporal accumulation to look acceptable at all?** Cross-engine answer.

### Synthesis Agent 4: Essential vs Optional Techniques

For every technique found across engines, classify into:
- **Essential** — all/most engines use it, quality suffers visibly without it
- **Common but optional** — most engines have it, some achieve good results without it
- **Engine-specific bet** — only one engine does it this way, deliberate divergence
- **Emerging** — newer technique, not yet widely adopted, promising
- **Supporting infrastructure** — not a visible technique but a prerequisite for visible results (motion vectors, HZB, probe management, page tables, surface caches, etc.)

For each classification:
- Distinguish: **necessary for realism in general** vs **necessary for our specific target** (high-end visceral realism at RTS distance)
- State prerequisites and hidden dependencies
- State cost characteristics (consensus or disagreement across engines)
- **Confidence rationale**: number of engines supporting it, evidence rank quality, whether directly source-verified, whether contradicted elsewhere
- Open unknowns: what couldn't be resolved, where targeted follow-up would help

---

## 7. Phase 3 — Master Synthesis & Deliverables

Phase 3 consumes all Phase 2 outputs. No subagents. This is where interpretation happens.

### Deliverable 0: Executive Summary

One concise document:
- Top 10 conclusions
- Top 5 disagreements across engines
- Top 5 open unknowns
- Top 5 likely foundational systems for our quality target
- Reading guide for the rest of the deliverables

### Deliverable 1: Cross-Engine Canonical Pipeline Map

Built from Synthesis Agent 1. One unified pass graph:
- Common stages (present in all/most engines)
- Optional stages (present in some, absent in others)
- Divergence points (fundamentally different choices)
- Ordering differences (equivalent stages at different pipeline positions)
- Annotated with which engines do what at each stage

### Deliverable 2: Realism Decomposition

For each realism bucket (geometry, materials, direct lighting, shadows, GI, atmospherics, post/exposure, temporal stability, scene composition):
- What's doing the heavy lifting across engines
- Feature presence vs quality contribution vs robustness under stress (kept separate)
- Which techniques are necessary for realism in general vs necessary for our specific target
- Which systems are foundational pillars that other systems depend on to look acceptable

### Deliverable 3: Technique Classification

Every technique found across all engines, classified with:
- Category (essential / common-but-optional / engine-specific-bet / emerging / supporting-infrastructure)
- Confidence level, evidence basis, and confidence rationale
- Prerequisites and hidden dependencies
- Cost characteristics (consensus or disagreement)
- Quality cliff conditions
- Distinction: essential-for-realism-in-general vs essential-for-our-target

### Deliverable 4: Consensus & Disagreement Report

- Where engines converge: technique, evidence count, confidence
- Where engines diverge: what each chose, why (if determinable), which approach appears associated with stronger visual results where assessable from the evidence
- Open unknowns: things that couldn't be resolved, where targeted follow-up would help
- Contradictions: findings where sources disagreed, with evidence for each side preserved

### Deliverable 5: Failure Mode Atlas

Cross-engine catalog:
- Every major rendering artifact identified
- How each engine prevents or mitigates it
- Which mitigations are consensus (most engines do the same)
- Which are engine-specific solutions
- Conditions where mitigation fails (quality cliffs)

### Deliverable 6: Terminology Glossary

Normalized vocabulary mapping engine-specific terms to common concepts. Produced during Phase 2 (by Synthesis Agent 1), finalized for the Phase 3 package, and stored at the output root (`glossary.md`) because all phases and deliverables reference it.

### Deliverable 7: Research Debt

Unknowns sorted by importance:
- **Blocking unknowns** — must be resolved before architecture decisions
- **Important but non-blocking** — should be resolved but won't stop progress
- **Nice-to-know** — would deepen understanding but not decision-critical

Each entry: what is unknown, why it matters, where to look next.

---

## 8. Subagent Briefing Structure

### Common briefing header (all Phase 1 agents)

```
ROLE: You are a rendering pipeline researcher. Your job is to produce
a structured deep-dive report on [ENGINE]'s rendering pipeline.

DEPTH: Full deep dive. Read actual source code where full source is
available. Trace data flow line-by-line. Do not summarize from
secondary sources when primary sources are available — understand
and document from source. Unity is the standing exception: it has
no full engine C++ source, so rely on official docs, publicly
inspectable package/shader sources, and presentations. Most Unity
findings will be verified-in-docs or inferred — this is expected.

OUTPUT: Follow the attached schema exactly (Sections A through S).
Every section mandatory. Every claim cited. Every pass gets the full
dataflow artifact. Empty sections must be explicitly marked as
"not applicable" or "could not be determined."

VERSION PIN: [exact tag + SHA]. Do not reference any other version.
Cite file paths and line ranges from this version only. For Unity,
cite package paths and doc URLs instead.

RESEARCH ORDER:
1. Establish renderer entry points and record version snapshot
2. Map top-level pipeline / pass graph
3. Identify core resources and dataflow
4. Trace major subsystems (Sections D through L)
5. Fill stressed-scene / failure-mode sections (M, N)
6. Only then write realism-driver conclusions (P)

DEPTH RULE:
- Trace all default high-fidelity desktop paths for the pinned version
- Follow side paths only when they materially affect default visual
  output or are required to understand a primary system
- For large engines: budget depth toward the most important subsystems
  rather than attempting exhaustive coverage of every path

EVIDENCE RULES:
- Tag every finding: [SOURCE], [PAPER], [TALK], [3P]
- Confidence: high / medium / low
- Verification state: verified-in-source / verified-in-docs / inferred
- Negative claims: "not found in examined sources"
  Never "engine does not use X" unless directly verified
- Conflicts: report both sides, resolve by priority
  (source > docs > talks > 3P), mark unresolved contradictions
- Minimum citation density: every section must have enough citations
  that a reviewer can trace important conclusions
- Talks/presentations: cite title, speaker/org, year/event, timestamp
  or slide number

ASSUMPTIONS:
- When you must infer, state the assumption explicitly:
  what you assumed, why it was necessary, what evidence supports it,
  what would falsify it

DO NOT:
- Read or reference any code in this project's own engine
- Make implementation recommendations
- Compare to other engines (that is Phase 2's job)
- Benchmark or profile the engine
- Research editor UX, build systems, or asset authoring workflows
  (except where they impose runtime rendering constraints)
- Follow mobile/low-end fallback paths unless they are the default
  desktop path for architectural reasons
```

### Per-engine additions

**Godot (4.6.2-stable):**
Full source access. Primary research: source reading + official docs. Start from `servers/rendering/renderer_rd/` (RenderingDevice-based renderer). Note: Godot uses its own shading language, not HLSL — document the translation layer and how it maps to SPIR-V/GLSL.

**Filament (v1.70.2, c772b06):**
Full source access. Primary research: source reading + official material/design docs (Filament has excellent architecture documentation in `docs/`). Start from `filament/src/` and `filament/backend/`. Note: Filament is mobile-first — document where the desktop path diverges from mobile defaults and state which path the report covers.

**Unreal (5.7):**
Source available but massive. Primary research: source + official docs + GDC/SIGGRAPH presentations (heavily documented in talks). Focus on the default deferred path with Nanite/Lumen/VSM enabled. State explicitly what "default high-fidelity desktop" means before proceeding. Budget depth: prioritize Nanite, Lumen, VSM, temporal, and material systems. Note: Unreal's renderer is extremely large — trace the critical path, not every branch.

**O3DE (25.10.2):**
Full source access. Primary research: source reading + official docs. Start from the Atom renderer (`Gems/Atom/`). Note: O3DE's Atom renderer uses a feature processor / pass system with an explicit frame graph — document this organizational model as it directly addresses our architecture track.

**Unity (6.3 LTS + exact HDRP package version):**
No full engine C++ source. Primary research: official docs + HDRP shader source (publicly inspectable in package sources) + official presentations + SRP architecture docs. Package source and shader source may be inspected where publicly available. Engine internals beyond that must not be treated as source-verified. Record the exact `com.unity.render-pipelines.high-definition` package version. Most findings will be `verified-in-docs` or `inferred` — this is expected and acceptable if clearly marked.

### Phase 2 agent briefing

```
ROLE: You are a synthesis researcher. You consume Phase 1 engine
reports and produce cross-engine analysis.

INPUT: Five structured engine reports following the Phase 1 schema.

NORMALIZATION: Before beginning synthesis, adopt the shared glossary
and canonical term map. Apply normalized terminology consistently
throughout your output.

TRACEABILITY: Every synthesized claim must trace back to a specific
Phase 1 report section + evidence tag.

DO NOT:
- Read source code or research engines directly
- Make implementation recommendations
- Flatten disagreements into false consensus
- Introduce new terminology not in the glossary

CONFLICT: When Phase 1 reports conflict, preserve both sides with
evidence. State which has stronger evidence support, but do not
silently resolve.
```

---

## 9. Exit Gates

### Phase 1 exit — ALL of these must be true:

1. Every engine report satisfies the full schema (all sections A through S present and populated)
2. Every pass has the complete dataflow artifact (inputs, outputs, coordinate spaces, temporal deps, resource formats, update frequency/lifetime, consumers, cost driver)
3. Evidence ranking applied to every finding (`[SOURCE]`/`[PAPER]`/`[TALK]`/`[3P]` + confidence + verification state)
4. Version pin cited in header with commit SHA, docs version, entry points examined, default path definition
5. Unresolved questions section (Q) and assumptions-made block are populated — not left empty
6. Empty sections are only allowed when explicitly marked "not applicable for this engine" (with reason) or "could not be determined from examined sources" (with description of what was searched). Minimal placeholders do not satisfy this gate.

### Phase 2 exit — ALL of these must be true:

1. Terminology glossary complete and applied consistently to all synthesis documents
2. Every synthesized claim traces back to a specific Phase 1 report section + evidence tag
3. Consensus patterns explicitly state how many engines agree and which diverge, with evidence
4. Disagreements preserved with evidence for each side, not silently resolved
5. Cross-engine canonical pipeline map produced (Agent 1) and adopted by other synthesis agents
6. "Essential vs optional" classifications distinguish general realism from our specific quality target

### Phase 3 exit — ALL of these must be true:

1. Executive summary produced (top conclusions, disagreements, unknowns, foundational systems)
2. All conclusions confidence-ranked with evidence basis and confidence rationale
3. Disagreements preserved and called out
4. "Essential vs optional" stated for both general realism AND our specific quality target (high-end visceral realism at RTS distance)
5. No implementation planning, no feature wishlisting, no references to our own engine
6. Research debt list produced, sorted by importance (blocking / important-but-non-blocking / nice-to-know)

---

## 10. Clean-Room Provenance

Every technique documented gets a provenance tag:

| Tag | Meaning |
|-----|---------|
| `[CONVERGENT]` | Multiple engines arrived at the same solution independently |
| `[ORIGINATED: engine]` | Technique appears to originate from one engine, adopted by others |
| `[UNIQUE: engine]` | Only found in one engine |
| `[ACADEMIC]` | Derived from published research, implemented by engines |
| `[UNCLEAR-ORIGIN]` | Common technique, origin cannot be confidently assigned |

Later implementation work (outside this research) will record whether each idea came from source study, a paper, official docs, or independent derivation. This research phase tracks provenance; the implementation phase acts on it.

---

## 11. Output Structure

```
docs/research/rendering-pipeline/
+-- pipeline_research_plan.md            # This document
+-- glossary.md                          # Built during Phase 2
+-- phase1/
|   +-- godot-4.6.2.md
|   +-- filament-v1.70.2.md
|   +-- unreal-5.7.md
|   +-- o3de-25.10.2.md
|   +-- unity-6.3-lts.md
+-- phase2/
|   +-- synthesis-architecture.md
|   +-- synthesis-realism.md
|   +-- synthesis-temporal.md
|   +-- synthesis-classification.md
+-- phase3/
    +-- executive-summary.md
    +-- canonical-pipeline-map.md
    +-- realism-decomposition.md
    +-- technique-classification.md
    +-- consensus-disagreement.md
    +-- failure-mode-atlas.md
    +-- research-debt.md
```

All outputs are Markdown. Tables for structured comparisons, prose for nuance. ASCII diagrams for pipeline/dataflow (no external image dependencies). Every file is self-contained and readable without cross-referencing, though citations trace back to source reports.
