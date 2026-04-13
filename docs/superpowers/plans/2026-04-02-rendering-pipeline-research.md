# Rendering Pipeline Research — Execution Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Execute the three-phase rendering pipeline research plan defined in `docs/research/rendering-pipeline/pipeline_research_plan.md`, producing structured engine reports, cross-engine synthesis, and decision-ready deliverables.

**Architecture:** Phase 1 dispatches 5 parallel research subagents (one per engine), each producing a structured report following a rigid schema. Phase 2 dispatches 4 synthesis subagents consuming Phase 1 outputs. Phase 3 is sequential master synthesis producing 8 deliverables. Each phase has an explicit exit gate that must pass before proceeding.

**Tech Stack:** Web research, source code reading (GitHub), official documentation, GDC/SIGGRAPH papers. All outputs are Markdown.

**Spec:** `docs/research/rendering-pipeline/pipeline_research_plan.md`

---

## File Map

All outputs live under `docs/research/rendering-pipeline/`:

| File | Created In | Responsibility |
|------|-----------|---------------|
| `phase1/godot-4.6.2.md` | Task 1 | Godot 4.6.2 deep dive report |
| `phase1/filament-v1.70.2.md` | Task 2 | Filament v1.70.2 deep dive report |
| `phase1/unreal-5.7.md` | Task 3 | Unreal 5.7 deep dive report |
| `phase1/o3de-25.10.2.md` | Task 4 | O3DE 25.10.2 deep dive report |
| `phase1/unity-6.3-lts.md` | Task 5 | Unity 6.3 LTS deep dive report |
| `glossary.md` | Task 8 | Normalized terminology (built Phase 2, stored at root) |
| `phase2/synthesis-architecture.md` | Task 8 | Pipeline architecture comparison + canonical pipeline map |
| `phase2/synthesis-realism.md` | Task 9 | Realism drivers & image quality comparison |
| `phase2/synthesis-temporal.md` | Task 10 | Temporal stability & accumulation comparison |
| `phase2/synthesis-classification.md` | Task 11 | Essential vs optional technique classification |
| `phase3/executive-summary.md` | Task 13 | Top conclusions, disagreements, unknowns, foundational systems |
| `phase3/canonical-pipeline-map.md` | Task 14 | Unified cross-engine pass graph |
| `phase3/realism-decomposition.md` | Task 15 | Per-bucket realism analysis |
| `phase3/technique-classification.md` | Task 16 | Full technique classification with confidence |
| `phase3/consensus-disagreement.md` | Task 17 | Convergence/divergence report |
| `phase3/failure-mode-atlas.md` | Task 18 | Cross-engine artifact catalog |
| `phase3/research-debt.md` | Task 19 | Prioritized unknowns |

---

## Phase 1: Engine Deep Dives

Tasks 1-5 are independent and MUST be dispatched in parallel.

Each subagent receives the full briefing from the research plan (Section 8) plus the complete schema (Section 5, Sections A through S). The briefing is reproduced in full below for each task — do not abbreviate or summarize it.

---

### Task 1: Godot 4.6.2 Deep Dive

**Files:**
- Create: `docs/research/rendering-pipeline/phase1/godot-4.6.2.md`

- [ ] **Step 1: Dispatch research subagent**

Dispatch a subagent with the following prompt. The subagent must have access to web search and web fetch tools (for reading GitHub source and documentation). The subagent should be run in the background.

```
ROLE: You are a rendering pipeline researcher. Your job is to produce
a structured deep-dive report on Godot's rendering pipeline.

DEPTH: Full deep dive. Read actual source code where full source is
available. Trace data flow line-by-line. Do not summarize from
secondary sources when primary sources are available — understand
and document from source.

OUTPUT: Follow the schema exactly (Sections A through S as defined
below). Every section mandatory. Every claim cited. Every pass gets
the full dataflow artifact. Empty sections must be explicitly marked
as "not applicable" or "could not be determined."

VERSION PIN: Godot 4.6.2-stable. Do not reference any other version.
Cite file paths and line ranges from this version only. The source
is at https://github.com/godotengine/godot/tree/4.6.2-stable

RESEARCH ORDER:
1. Establish renderer entry points and record version snapshot
2. Map top-level pipeline / pass graph
3. Identify core resources and dataflow
4. Trace major subsystems (Sections D through L)
5. Fill stressed-scene / failure-mode sections (M, N)
6. Only then write realism-driver conclusions (P) and narrative
   insights (S)

DEPTH RULE:
- Trace all default high-fidelity desktop paths for the pinned version
- Follow side paths only when they materially affect default visual
  output or are required to understand a primary system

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
- Read or reference any code in the ultimate-flat or ultimate-engine
  repositories
- Make implementation recommendations
- Compare to other engines (that is Phase 2's job)
- Benchmark or profile the engine
- Research editor UX, build systems, or asset authoring workflows
  (except where they impose runtime rendering constraints)
- Follow mobile/low-end fallback paths unless they are the default
  desktop path for architectural reasons

ENGINE-SPECIFIC NOTES:
- Primary research: source reading + official docs
- Start from servers/rendering/renderer_rd/ (RenderingDevice-based
  renderer)
- Godot uses its own shading language, not HLSL — document the
  translation layer and how it maps to SPIR-V/GLSL
- Focus on the Vulkan/RD (RenderingDevice) backend, which is the
  modern high-fidelity path

REPORT STRUCTURE:
Write one Markdown document with the following sections in this exact
order. Every section is mandatory.

REPORT HEADER:
Engine:           Godot
Release Tag:      4.6.2-stable
Commit SHA:       [record from GitHub]
Docs Version:     [record stable docs URL and date]
Default Path:     [state what "default high-fidelity desktop path"
                   means for Godot — likely Forward+ with RD backend]
Researcher:       [your identifier]
Date:             [today's date]
Entry Points:     [list main directories, files, docs, talks, papers
                   actually examined]

SECTIONS (follow this order exactly):

Section A: Pipeline Overview
- Forward, deferred, hybrid, or other? Why?
- Complete pass list in execution order
- High-level data flow diagram (ASCII — what feeds what)
- Frame graph / render graph system: how passes are declared, how
  transient resources are allocated, how dependencies are resolved
- CPU/GPU division: what work happens where, how draw calls are
  submitted

Section A.5: Renderer Identity / Design Intent
- What problem is this renderer optimized for? (filmic visuals, broad
  scalability, large worlds, authoring convenience, mobile, etc.)
- How does this inform later architectural choices?

Section B: Per-Pass Dataflow Artifact
For EVERY pass in the pipeline, provide:

  Pass: [name]
    Inputs:              [list with formats]
    Outputs:             [list with formats]
    Coordinate spaces:   [screen, world, view, light, clip]
    Temporal deps:       [reads history? which buffers? reprojection?]
    Resource formats:    [exact texture/buffer formats where known]
    Update frequency:    [per-frame / persistent / rebuilt on camera
                          cut / static / streamed]
    Later consumers:     [which subsequent passes read this output]
    Cost driver:         [what makes this pass expensive]
    Evidence:            [SOURCE/PAPER/TALK/3P] + citation

Section C: Resource Representations
- G-buffer layout (exact channels, bit depths, encoding)
- Depth buffer format (reverse-Z, linear, etc.)
- Normal encoding method
- Material parameter packing
- Lighting caches, probe structures, irradiance storage
- Quality-affecting format choices and rationale

Section D: Material / Shader System
- BRDF: distribution, geometry term, Fresnel, multiscatter correction
- Material model: parameters, storage, ranges
- Shader organization: uber-shader vs permutations vs graph-based
- Permutation/variant management
- Shader language and compilation pipeline

Section E: Lighting
- Direct light evaluation method
- Light culling method and data structures
- Punctual vs area light support
- Light count scalability

Section F: Shadows
- Technique (CSM, VSM, etc.)
- Resolution, atlas/page management
- Filtering (PCF, PCSS, etc.)
- Bias strategy and artifact prevention
- Temporal shadow stability
- Cost model
- Fallback ladder: primary, first fallback, last-resort, switching
  conditions

Section G: Diffuse Global Illumination
- Technique
- Scene constraints required
- Integration point in pipeline
- Fallback ladder
- Quality vs cost tradeoff at different scales

Section G.5: Specular Reflections
- SSR: method, quality, failure cases
- Reflection probes: placement, blending, parallax correction
- Hardware RT reflections (if present)
- Reprojection/temporal denoising
- Fallback ladder

Section H: Ambient Occlusion
- Technique
- Integration point: what it modifies
- Temporal filtering
- Fallback ladder

Section I: IBL / Environment Lighting
- Pre-filtered environment maps: generation method
- Split-sum approximation details
- Diffuse irradiance method
- How IBL blends with dynamic GI
- Relationship to specular reflections fallback chain

Section J: Temporal Infrastructure
- AA method (TAA, TSR, FXAA, MSAA, etc.)
- Jitter pattern
- Motion vector generation
- History buffer management
- Reprojection method
- Temporal denoising: which subsystems, how
- Ghosting mitigation
- Known temporal instability failure cases
- Shimmer/flicker prevention
- Which systems depend on temporal accumulation to look acceptable?

Section K: Tonemapping & Post-Process
- Tonemapping operator and rationale
- Bloom method
- Auto-exposure / adaptation
- Color grading pipeline
- DOF, motion blur
- Post-process ordering

Section L: Geometry Pipeline & Visibility
- Mesh representation and submission
- Instancing strategy
- LOD system
- Culling (frustum, occlusion, HZB)
- Cluster/meshlet visibility structures
- Scene representation / acceleration structures
- RT acceleration structures if used

Section M: Stressed Scene Categories
For each: how handled, artifacts/compromises, fallback:
- Foliage
- Translucency / transparency
- Particles / volumetrics
- Decals
- Emissives
- Skinned meshes
- Terrain / large scenes
- Nighttime / high-contrast

Section N: Failure Modes & Artifact Prevention
- Shimmer / specular aliasing
- Ghosting
- Shadow acne / peter-panning / light leaking
- LOD pop
- Transparency sorting failures
- Temporal instability under fast motion / disocclusion
- Engine-specific known issues
- For each: mitigation + conditions where it fails

Section O: Cost Models
Per technique:
- GPU cost driver
- CPU cost driver
- Memory / bandwidth cost
- Content assumptions
- Scales well / poorly with what
- Hidden prerequisites
- Quality cliff condition

Section P: Image Quality — Realism Drivers
- Geometry density / LOD / silhouette quality
- Material fidelity
- Direct lighting quality
- Shadow realism
- Indirect lighting contribution
- Atmospheric effects
- Post / exposure / tonemapping
- Temporal stability
- Scene composition dependencies
- Top 3-5 systems carrying most perceptual realism
- Single biggest visual strength
- Most visible weakness
(Write this section LAST)

Section Q: Unresolved Questions & Assumptions
- Unresolved questions
- Contradictions found (with evidence for each side)
- Assumptions made (what, why, evidence, falsifier)
- Confidence gaps

Section R: Debuggability / Observability
- Built-in debug views
- RenderDoc markers / GPU debug regions
- Pass visualization / frame graph inspection

Section S: Narrative Insights
Free-form prose capturing:
- What is unique/surprising/non-obvious about this renderer?
- Design decisions that only make sense with full pipeline context?
- Deliberately accepted tradeoffs not obvious from structured sections?
- What would you tell someone that they couldn't learn from the
  template alone?
(Still requires citations for substantive claims)

SAVE THE COMPLETE REPORT to:
docs/research/rendering-pipeline/phase1/godot-4.6.2.md
```

- [ ] **Step 2: Verify report completeness**

After the subagent completes, read `docs/research/rendering-pipeline/phase1/godot-4.6.2.md` and verify:
1. All sections A through S are present and populated
2. Report header has: release tag, commit SHA, docs version, default path definition, entry points examined
3. Every pass in Section B has the full dataflow artifact (inputs, outputs, coordinate spaces, temporal deps, resource formats, update frequency, consumers, cost driver, evidence)
4. Evidence tags (`[SOURCE]`/`[PAPER]`/`[TALK]`/`[3P]`) + confidence + verification state on every finding
5. Section Q (unresolved questions) and assumptions block are populated, not empty
6. No empty sections without explicit "not applicable" or "could not be determined" marking
7. No references to our own engine code
8. No implementation recommendations or cross-engine comparisons

If any check fails, send the subagent back with specific corrections needed.

- [ ] **Step 3: Mark Task 1 complete**

Only after Step 2 passes all checks.

---

### Task 2: Filament v1.70.2 Deep Dive

**Files:**
- Create: `docs/research/rendering-pipeline/phase1/filament-v1.70.2.md`

- [ ] **Step 1: Dispatch research subagent**

Dispatch a subagent with the same common briefing as Task 1, but with these engine-specific overrides:

```
VERSION PIN: Filament v1.70.2, commit c772b06.
Source: https://github.com/nicebyte/niceshade or official repo
at https://github.com/nicebyte/ — verify the correct Google
Filament repo URL at research time. The canonical repo is:
https://github.com/nicebyte/niceshade — NO. The correct repo is:
https://github.com/nicebyte — NO.

CORRECTION: The correct Filament repository is:
https://github.com/nicebyte — this is WRONG.

Use: https://github.com/nicebyte — STOP.

The correct Google Filament repo is the one at:
https://github.com/nicebyte — I am generating incorrect URLs.

INSTRUCTION TO SUBAGENT: Search the web for "Google Filament
renderer GitHub" to find the correct repository URL. Pin to
release tag v1.70.2 (commit c772b06). Do not use any URL I
provided — find the canonical repository yourself via web search.

ENGINE-SPECIFIC NOTES:
- Full source access. Primary research: source reading + official
  material/design docs (Filament has excellent architecture
  documentation in docs/)
- Start from filament/src/ and filament/backend/
- Filament is mobile-first — document where the desktop path
  diverges from mobile defaults and state which path the report
  covers
- Filament's own design docs (e.g., Filament Material System
  doc) are high-quality primary sources

REPORT HEADER:
Engine:           Filament
Release Tag:      v1.70.2
Commit SHA:       c772b06
Docs Version:     [record from repo]
Default Path:     [state what "default high-fidelity desktop path"
                   means — likely OpenGL/Vulkan desktop backend with
                   highest quality settings]
```

The rest of the briefing (schema Sections A-S, evidence rules, DO NOT list, research order, depth rule, assumptions rule) is identical to Task 1.

Save report to: `docs/research/rendering-pipeline/phase1/filament-v1.70.2.md`

- [ ] **Step 2: Verify report completeness**

Same 8-point verification as Task 1 Step 2, applied to the Filament report.

- [ ] **Step 3: Mark Task 2 complete**

---

### Task 3: Unreal Engine 5.7 Deep Dive

**Files:**
- Create: `docs/research/rendering-pipeline/phase1/unreal-5.7.md`

- [ ] **Step 1: Dispatch research subagent**

Dispatch a subagent with the same common briefing as Task 1, but with these engine-specific overrides:

```
VERSION PIN: Unreal Engine 5.7.
Source: Search the web for "Unreal Engine 5.7 source" — Epic
provides source access via GitHub to registered developers, and
extensive public documentation. Use official docs at
docs.unrealengine.com pinned to 5.7.

ENGINE-SPECIFIC NOTES:
- Source available but massive. Primary research: source + official
  docs + GDC/SIGGRAPH presentations (heavily documented in talks)
- Focus on the default deferred path with Nanite/Lumen/VSM enabled
- State explicitly what "default high-fidelity desktop" means before
  proceeding
- Budget depth: prioritize Nanite, Lumen, Virtual Shadow Maps,
  temporal (TSR), and material systems
- Unreal's renderer is extremely large — trace the critical path,
  not every branch
- Many UE5 rendering details are well-documented in official GDC
  talks — these are [PAPER] rank sources when from Epic engineers
- Key talks to search for: "Nanite" (Brian Karis), "Lumen"
  (Daniel Wright), "Virtual Shadow Maps", "Temporal Super
  Resolution" — all from GDC/SIGGRAPH

REPORT HEADER:
Engine:           Unreal Engine
Release Tag:      5.7
Commit SHA:       [record if accessible]
Docs Version:     [record docs.unrealengine.com version/date]
Default Path:     Deferred shading with Nanite, Lumen, Virtual
                  Shadow Maps, TSR enabled (default "Cinematic"
                  scalability preset or equivalent)
```

The rest of the briefing (schema Sections A-S, evidence rules, DO NOT list, research order, depth rule, assumptions rule) is identical to Task 1.

Save report to: `docs/research/rendering-pipeline/phase1/unreal-5.7.md`

- [ ] **Step 2: Verify report completeness**

Same 8-point verification as Task 1 Step 2, applied to the Unreal report.

- [ ] **Step 3: Mark Task 3 complete**

---

### Task 4: O3DE 25.10.2 Deep Dive

**Files:**
- Create: `docs/research/rendering-pipeline/phase1/o3de-25.10.2.md`

- [ ] **Step 1: Dispatch research subagent**

Dispatch a subagent with the same common briefing as Task 1, but with these engine-specific overrides:

```
VERSION PIN: O3DE 25.10.2.
Source: https://github.com/o3de/o3de — pin to the 25.10.2
release tag.

ENGINE-SPECIFIC NOTES:
- Full source access. Primary research: source reading + official
  docs
- Start from the Atom renderer (Gems/Atom/)
- O3DE's Atom renderer uses a feature processor / pass system with
  an explicit frame graph — document this organizational model as
  it directly addresses the architecture track
- O3DE has a pass template system and an RPI (Rendering Pipeline
  Interface) — trace how these work

REPORT HEADER:
Engine:           O3DE
Release Tag:      25.10.2
Commit SHA:       [record from GitHub release]
Docs Version:     [record official docs URL and date]
Default Path:     [state what "default high-fidelity desktop path"
                   means for O3DE's Atom renderer]
```

The rest of the briefing (schema Sections A-S, evidence rules, DO NOT list, research order, depth rule, assumptions rule) is identical to Task 1.

Save report to: `docs/research/rendering-pipeline/phase1/o3de-25.10.2.md`

- [ ] **Step 2: Verify report completeness**

Same 8-point verification as Task 1 Step 2, applied to the O3DE report.

- [ ] **Step 3: Mark Task 4 complete**

---

### Task 5: Unity 6.3 LTS Deep Dive

**Files:**
- Create: `docs/research/rendering-pipeline/phase1/unity-6.3-lts.md`

- [ ] **Step 1: Dispatch research subagent**

Dispatch a subagent with the same common briefing as Task 1, but with these engine-specific overrides:

```
VERSION PIN: Unity 6.3 LTS with exact HDRP package version.
No full engine C++ source is available.

ENGINE-SPECIFIC NOTES:
- No full engine C++ source. Primary research: official docs +
  HDRP shader source (publicly inspectable in package sources) +
  official presentations + SRP architecture docs
- Package source and shader source may be inspected where publicly
  available (e.g., from Unity's package registry or GitHub mirrors)
- Engine internals beyond package/shader source must NOT be treated
  as source-verified
- Record the exact com.unity.render-pipelines.high-definition
  package version
- Most findings will be verified-in-docs or inferred — this is
  expected and acceptable if clearly marked
- Search for Unity HDRP documentation, SRP Batcher docs, and
  official Unity rendering talks (Unite conferences, GDC)
- Key documentation: "High Definition Render Pipeline overview",
  "HDRP Lighting", "HDRP Material", "Custom Pass", "Volume
  Framework"

EVIDENCE CONSTRAINTS:
- You CANNOT claim verified-in-source for Unity engine internals
- You CAN claim verified-in-source for publicly inspectable
  package shader code (HLSL files in the HDRP package)
- Everything else is verified-in-docs or inferred
- Be explicit about which claims come from which source type

REPORT HEADER:
Engine:           Unity
Release Tag:      6.3 LTS
Commit SHA:       N/A (no full source)
Docs Version:     [record docs.unity3d.com URL and date]
Package Version:  [record exact HDRP package version]
Default Path:     HDRP with highest quality tier settings
                  (deferred rendering, volumetric fog, SSR,
                  screen-space GI, contact shadows enabled)
```

The rest of the briefing (schema Sections A-S, evidence rules, DO NOT list, research order, depth rule, assumptions rule) is identical to Task 1, with the understanding that source-level tracing is limited to package/shader sources.

Save report to: `docs/research/rendering-pipeline/phase1/unity-6.3-lts.md`

- [ ] **Step 2: Verify report completeness**

Same 8-point verification as Task 1 Step 2, applied to the Unity report, with the additional check:
- No finding about engine internals (beyond package shaders) is marked `verified-in-source`

- [ ] **Step 3: Mark Task 5 complete**

---

### Task 6: Phase 1 Exit Gate

**Files:**
- Read: All five `phase1/*.md` reports

- [ ] **Step 1: Run exit gate checklist**

Read all five Phase 1 reports and verify each against the Phase 1 exit gate from the research plan:

1. Every engine report satisfies the full schema (all sections A through S present and populated)
2. Every pass has the complete dataflow artifact (inputs, outputs, coordinate spaces, temporal deps, resource formats, update frequency/lifetime, consumers, cost driver)
3. Evidence ranking applied to every finding (`[SOURCE]`/`[PAPER]`/`[TALK]`/`[3P]` + confidence + verification state)
4. Version pin cited in header with commit SHA, docs version, entry points examined
5. Unresolved questions section and assumptions-made block are populated (not left empty by default)
6. Empty sections are only allowed when explicitly marked "not applicable for this engine" (with reason) or "could not be determined from examined sources" (with description of what was searched)

- [ ] **Step 2: Cross-report consistency check**

Verify that the five reports are structurally comparable:
- Same section headings in same order
- Dataflow artifacts use consistent formatting
- Evidence tags use consistent syntax
- No report is dramatically thinner than the others (Unity may be thinner on source-level detail, but should be comparable on other dimensions)

- [ ] **Step 3: Fix any failures**

If any report fails the exit gate, send the responsible subagent back with specific corrections. Re-verify after corrections.

- [ ] **Step 4: Announce Phase 1 complete**

Report to user: "Phase 1 complete. Five engine reports produced and verified. Ready for Phase 2."

---

## Phase 2: Cross-Engine Synthesis

Task 7 is a prerequisite for Tasks 8-11: the glossary must exist before synthesis agents can adopt it. Task 8 (Agent 1) produces the glossary. Tasks 9-11 depend on Task 8.

---

### Task 7: Prepare Phase 2 inputs

**Files:**
- Read: All five `phase1/*.md` reports

- [ ] **Step 1: Compile Phase 1 report summaries**

Read all five Phase 1 reports. For each, note:
- Total sections completed
- Key passes identified
- Major techniques found
- Unresolved questions

This gives Phase 2 agents the full input set.

- [ ] **Step 2: Mark ready for Phase 2 dispatch**

---

### Task 8: Synthesis Agent 1 — Pipeline Architecture & Glossary

**Files:**
- Create: `docs/research/rendering-pipeline/glossary.md`
- Create: `docs/research/rendering-pipeline/phase2/synthesis-architecture.md`

- [ ] **Step 1: Dispatch synthesis subagent**

```
ROLE: You are a synthesis researcher. You consume Phase 1 engine
reports and produce cross-engine analysis of pipeline architecture.

INPUT: Five structured engine reports (Godot, Filament, Unreal,
O3DE, Unity) — all provided to you from docs/research/
rendering-pipeline/phase1/

YOUR TWO OUTPUTS:

OUTPUT 1: glossary.md
A terminology glossary normalizing engine-specific terms to common
concepts. For example:
- Godot "render list" = Unreal "mesh draw command" = O3DE
  "draw packet" → normalized term: "draw submission unit"
Cover every major concept where engines use different names for
the same thing. This glossary will be used by all other Phase 2
agents — it must be comprehensive.

OUTPUT 2: synthesis-architecture.md
Cross-engine pipeline architecture comparison covering:
- Normalized terminology applied throughout
- Frame graph / render graph approaches compared
- Pass ordering compared (why different orders?)
- Equivalent passes mapped across engines
- Structural patterns shared by all/most engines vs engine-specific
- CPU/GPU division strategies compared
- Renderer design intent compared (from Section A.5) — how does
  intent explain divergence?
- CROSS-ENGINE CANONICAL PIPELINE MAP: one synthesized pass graph
  (ASCII) showing common stages, optional stages, divergence
  points, ordering differences, annotated with which engines do
  what at each stage

TRACEABILITY: Every synthesized claim must trace back to a specific
Phase 1 report section + evidence tag. Format:
"[Godot:B:ShadowPass] [SOURCE] high verified-in-source"

DO NOT:
- Read source code or research engines directly
- Make implementation recommendations
- Flatten disagreements into false consensus
- Introduce new terminology not defined in the glossary

CONFLICTS: When reports disagree, preserve both sides with evidence.
State which has stronger support, but do not silently resolve.

Save glossary to:
docs/research/rendering-pipeline/glossary.md

Save synthesis to:
docs/research/rendering-pipeline/phase2/synthesis-architecture.md
```

- [ ] **Step 2: Verify glossary completeness**

Read `glossary.md` and verify:
- Covers all major rendering concepts where engines diverge on terminology
- Each entry maps engine-specific terms to a normalized term
- Organized by category (pipeline, resources, lighting, shadows, etc.)

- [ ] **Step 3: Verify synthesis report**

Read `synthesis-architecture.md` and verify:
- Canonical pipeline map is present (ASCII diagram)
- Every claim traces to a Phase 1 source
- Disagreements between engines are preserved, not flattened
- No implementation recommendations

- [ ] **Step 4: Mark Task 8 complete**

---

### Task 9: Synthesis Agent 2 — Realism Drivers & Image Quality

**Files:**
- Create: `docs/research/rendering-pipeline/phase2/synthesis-realism.md`

Depends on: Task 8 (needs glossary)

- [ ] **Step 1: Dispatch synthesis subagent**

```
ROLE: You are a synthesis researcher specializing in image quality
and visual realism.

INPUT: Five Phase 1 engine reports + glossary.md from Phase 2
Agent 1.

NORMALIZATION: Adopt the shared glossary from glossary.md. Use
normalized terms throughout.

OUTPUT: synthesis-realism.md covering:
- Cross-engine realism decomposition by bucket: geometry density,
  materials, direct lighting, shadows, GI, atmospherics,
  post/exposure, temporal stability
- For each bucket: which engines invest most, what techniques
- Separate three dimensions: feature presence vs quality
  contribution vs robustness under stressed scenes
- What is "doing the heavy lifting" across engines — same systems
  or different combinations?
- Compare failure modes: universal vs engine-specific
- Compare fallback ladders: how robust is each renderer?
- Quality cliffs: cross-engine comparison
- Stressed scene categories: which engines handle which edge
  cases well/poorly

TRACEABILITY: Every claim traces to Phase 1 report section +
evidence tag.

DO NOT: Read source, recommend implementations, flatten
disagreements.

Save to:
docs/research/rendering-pipeline/phase2/synthesis-realism.md
```

- [ ] **Step 2: Verify synthesis report**

Read the report and verify:
- All realism buckets covered
- Three dimensions (presence/contribution/robustness) kept separate
- Traceability to Phase 1 sources
- No implementation recommendations

- [ ] **Step 3: Mark Task 9 complete**

---

### Task 10: Synthesis Agent 3 — Temporal Stability & Accumulation

**Files:**
- Create: `docs/research/rendering-pipeline/phase2/synthesis-temporal.md`

Depends on: Task 8 (needs glossary)

- [ ] **Step 1: Dispatch synthesis subagent**

```
ROLE: You are a synthesis researcher specializing in temporal
rendering systems.

INPUT: Five Phase 1 engine reports + glossary.md.

NORMALIZATION: Adopt the shared glossary. Use normalized terms.

OUTPUT: synthesis-temporal.md covering:
- TAA/TSR/temporal approaches compared across all engines
- Motion vector strategies compared
- History buffer management compared
- Temporal denoising: which subsystems use it, how — compared
- Ghosting/shimmer mitigation strategies compared
- Consensus on temporal best practices vs divergent approaches
- Temporal failure cases: cross-engine comparison
- CRITICAL QUESTION: Which systems depend on temporal accumulation
  to look acceptable at all? Answer across all engines.

TRACEABILITY: Every claim traces to Phase 1 source.
DO NOT: Read source, recommend implementations, flatten
disagreements.

Save to:
docs/research/rendering-pipeline/phase2/synthesis-temporal.md
```

- [ ] **Step 2: Verify synthesis report**

Read and verify temporal-specific completeness + traceability.

- [ ] **Step 3: Mark Task 10 complete**

---

### Task 11: Synthesis Agent 4 — Essential vs Optional Classification

**Files:**
- Create: `docs/research/rendering-pipeline/phase2/synthesis-classification.md`

Depends on: Task 8 (needs glossary)

- [ ] **Step 1: Dispatch synthesis subagent**

```
ROLE: You are a synthesis researcher producing a technique
classification for rendering pipeline features.

INPUT: Five Phase 1 engine reports + glossary.md.

NORMALIZATION: Adopt the shared glossary. Use normalized terms.

OUTPUT: synthesis-classification.md classifying every technique
found across engines into:
- Essential — all/most use it, quality suffers without it
- Common but optional — most have it, some succeed without it
- Engine-specific bet — only one engine, deliberate divergence
- Emerging — newer, not widely adopted, promising
- Supporting infrastructure — prerequisite for visible results
  (motion vectors, HZB, probe management, etc.)

For each technique:
- Distinguish: necessary for realism in general vs necessary for
  the specific target of high-end visceral realism at RTS distance
- Prerequisites and hidden dependencies
- Cost characteristics (consensus or disagreement)
- Confidence rationale: number of engines supporting it, evidence
  rank quality, source-verified or not, contradicted elsewhere
- Open unknowns

TRACEABILITY: Every classification traces to Phase 1 sources.
DO NOT: Read source, recommend implementations, flatten
disagreements.

Save to:
docs/research/rendering-pipeline/phase2/synthesis-classification.md
```

- [ ] **Step 2: Verify classification report**

Read and verify:
- Every major technique from Phase 1 is classified
- General vs target-specific distinction is maintained
- Supporting infrastructure is separated from visible techniques
- Confidence rationale present for every classification

- [ ] **Step 3: Mark Task 11 complete**

---

### Task 12: Phase 2 Exit Gate

**Files:**
- Read: `glossary.md`, all `phase2/*.md` reports

- [ ] **Step 1: Run Phase 2 exit gate checklist**

1. Terminology glossary complete and applied consistently across all synthesis documents
2. Every synthesized claim traces back to a specific Phase 1 report section + evidence tag
3. Consensus patterns explicitly state how many engines agree and which diverge, with evidence
4. Disagreements preserved with evidence for each side, not silently resolved
5. Cross-engine canonical pipeline map produced and referenced by other synthesis documents
6. "Essential vs optional" classifications distinguish general realism from our specific quality target

- [ ] **Step 2: Fix any failures**

If any synthesis document fails the exit gate, send corrections. Re-verify.

- [ ] **Step 3: Announce Phase 2 complete**

Report to user: "Phase 2 complete. Glossary and four synthesis reports verified. Ready for Phase 3."

---

## Phase 3: Master Synthesis

Tasks 13-19 are sequential. Each produces one deliverable. No subagents — this is direct work.

---

### Task 13: Executive Summary (Deliverable 0)

**Files:**
- Create: `docs/research/rendering-pipeline/phase3/executive-summary.md`

- [ ] **Step 1: Read all Phase 2 outputs**

Read glossary.md, synthesis-architecture.md, synthesis-realism.md, synthesis-temporal.md, synthesis-classification.md.

- [ ] **Step 2: Write executive summary**

One concise document containing:
- Top 10 conclusions (confidence-ranked)
- Top 5 disagreements across engines (with evidence for each side)
- Top 5 open unknowns (with importance ranking)
- Top 5 likely foundational systems for our quality target (high-end visceral realism at RTS distance)
- Reading guide for the rest of the deliverables

Save to: `docs/research/rendering-pipeline/phase3/executive-summary.md`

- [ ] **Step 3: Mark Task 13 complete**

---

### Task 14: Canonical Pipeline Map (Deliverable 1)

**Files:**
- Create: `docs/research/rendering-pipeline/phase3/canonical-pipeline-map.md`

- [ ] **Step 1: Expand the canonical pipeline map from synthesis-architecture.md**

Take the cross-engine canonical pipeline map from Phase 2 Agent 1 and produce a full deliverable:
- Common stages with descriptions
- Optional stages with which engines include them and why
- Divergence points with analysis
- Ordering differences with rationale
- Full ASCII pass graph
- Annotated with engine names at every stage

Save to: `docs/research/rendering-pipeline/phase3/canonical-pipeline-map.md`

- [ ] **Step 2: Mark Task 14 complete**

---

### Task 15: Realism Decomposition (Deliverable 2)

**Files:**
- Create: `docs/research/rendering-pipeline/phase3/realism-decomposition.md`

- [ ] **Step 1: Write realism decomposition**

For each realism bucket (geometry, materials, direct lighting, shadows, GI, atmospherics, post/exposure, temporal stability, scene composition):
- What's doing the heavy lifting across engines
- Feature presence vs quality contribution vs robustness (kept separate)
- Necessary for realism in general vs necessary for our specific target
- Foundational pillars that other systems depend on

All conclusions confidence-ranked with evidence basis.

Save to: `docs/research/rendering-pipeline/phase3/realism-decomposition.md`

- [ ] **Step 2: Mark Task 15 complete**

---

### Task 16: Technique Classification (Deliverable 3)

**Files:**
- Create: `docs/research/rendering-pipeline/phase3/technique-classification.md`

- [ ] **Step 1: Write final technique classification**

Expand synthesis-classification.md into the final deliverable with:
- Full classification table (essential / common / optional / emerging / infrastructure)
- Confidence level + confidence rationale for each
- Prerequisites and hidden dependencies
- Cost characteristics
- Quality cliff conditions
- General vs our-target distinction

Save to: `docs/research/rendering-pipeline/phase3/technique-classification.md`

- [ ] **Step 2: Mark Task 16 complete**

---

### Task 17: Consensus & Disagreement Report (Deliverable 4)

**Files:**
- Create: `docs/research/rendering-pipeline/phase3/consensus-disagreement.md`

- [ ] **Step 1: Write consensus/disagreement report**

- Where engines converge: technique, evidence count, confidence
- Where engines diverge: what each chose, why, which approach appears associated with stronger visual results (where assessable)
- Open unknowns with suggested follow-up
- Contradictions with evidence for each side preserved

Save to: `docs/research/rendering-pipeline/phase3/consensus-disagreement.md`

- [ ] **Step 2: Mark Task 17 complete**

---

### Task 18: Failure Mode Atlas (Deliverable 5)

**Files:**
- Create: `docs/research/rendering-pipeline/phase3/failure-mode-atlas.md`

- [ ] **Step 1: Write failure mode atlas**

Cross-engine catalog:
- Every major rendering artifact
- How each engine prevents/mitigates it
- Consensus vs engine-specific mitigations
- Quality cliff conditions

Save to: `docs/research/rendering-pipeline/phase3/failure-mode-atlas.md`

- [ ] **Step 2: Mark Task 18 complete**

---

### Task 19: Research Debt (Deliverable 7)

**Files:**
- Create: `docs/research/rendering-pipeline/phase3/research-debt.md`

- [ ] **Step 1: Write research debt list**

Unknowns sorted by importance:
- **Blocking** — must resolve before architecture decisions
- **Important but non-blocking** — should resolve, won't stop progress
- **Nice-to-know** — deepens understanding, not decision-critical

Each entry: what is unknown, why it matters, where to look next.

Save to: `docs/research/rendering-pipeline/phase3/research-debt.md`

- [ ] **Step 2: Mark Task 19 complete**

---

### Task 20: Phase 3 Exit Gate

**Files:**
- Read: All `phase3/*.md` deliverables

- [ ] **Step 1: Run Phase 3 exit gate checklist**

1. Executive summary produced with top conclusions, disagreements, unknowns, foundational systems
2. All conclusions confidence-ranked with evidence basis and confidence rationale
3. Disagreements preserved and called out
4. "Essential vs optional" stated for both general realism AND our specific quality target
5. No implementation planning, no feature wishlisting, no references to our own engine
6. Research debt list produced, sorted by importance

- [ ] **Step 2: Provenance check**

Verify provenance tags are applied across deliverables:
- `[CONVERGENT]`, `[ORIGINATED: engine]`, `[UNIQUE: engine]`, `[ACADEMIC]`, `[UNCLEAR-ORIGIN]`

- [ ] **Step 3: Final announcement**

Report to user: "Rendering pipeline research complete. All deliverables produced and verified. Ready for review."

Present the user with:
- Link to executive summary
- Link to full deliverable set
- Top 3 most surprising findings
- Top 3 blocking unknowns that need follow-up
