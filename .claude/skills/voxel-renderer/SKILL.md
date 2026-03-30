---
name: voxel-renderer
description: "Use when writing ANY rendering code, GPU pipeline code, shader code, or visual output code for the ultimate-flat engine. This includes: creating render passes, writing HLSL shaders, setting up instanced rendering, implementing ambient occlusion, building greedy meshers, shadow maps, or any code that puts pixels on screen. Also activate when the user mentions rendering, visuals, graphics, shaders, GPU, draw calls, or SDL3 GPU API. CRITICAL: Never use SDL_Renderer (2D API) — always use SDL3 GPU API (SDL_gpu.h) with Vulkan/D3D12/Metal backends."
---

# Voxel Renderer Skill

## Core Rule

**NEVER use SDL_Renderer** (SDL_RenderGeometry, SDL_RenderLine, SDL_RenderFillRect, etc.) for 3D visualization. These are 2D-only APIs with no depth buffer, no shaders, no GPU pipeline.

**ALWAYS use SDL3 GPU API** (`SDL_gpu.h`): SDL_CreateGPUDevice, SDL_CreateGPUGraphicsPipeline, SDL_BeginGPURenderPass, SDL_DrawGPUIndexedPrimitives, etc.

## Architecture

This engine renders voxels in three states with different strategies:

| State | Method | Draw Calls | When to Use |
|-------|--------|-----------|-------------|
| **Intact** | Greedy-meshed chunks + baked AO | 1 per chunk | Static voxel terrain/rocks |
| **Active fragments** | Instanced cubes (24B/instance) | 1 total | Moving debris after fracture |
| **Settled debris** | Merged into greedy chunk | 1 per chunk | Fragments that stopped moving |

## References (read these before writing rendering code)

1. `.claude/references/sdl3-gpu-api.md` — API overview, capabilities, what backends exist
2. `.claude/references/sdl3-gpu-patterns.md` — **Concrete code patterns**: init, buffer upload, instancing, compute→graphics, draw indirect, depth passes. Copy these.
3. `.claude/references/shader-workflow.md` — HLSL→SPIR-V compilation with DXC, CMake integration, binding conventions, example shaders
4. `.claude/references/voxel-meshing-algorithms.md` — Greedy meshing algorithm, per-vertex AO formula, packed vertex formats, fragment lifecycle
5. `.claude/references/voxel-rendering-research.md` — Teardown analysis, performance numbers, what matters at RTS distance

## Quick Decisions

**Shader language**: HLSL. Compile to SPIR-V with DXC (already installed on this machine).

**Per-frame instance update**: Use persistent transfer buffer with `cycle=true`. Map, write, unmap, upload. SDL handles double-buffering internally.

**Uniforms**: Push-based (`SDL_PushGPUVertexUniformData`) for MVP matrix and light params. NO UBO creation needed.

**Large data**: Storage buffers (`SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ`), not uniform buffers.

**Depth buffer**: `SDL_GPU_TEXTUREFORMAT_D32_FLOAT`. Created once at init, passed to `SDL_BeginGPURenderPass` as depth-stencil target.

## What Matters Visually at RTS Distance

At Anno/Cities Skylines zoom, 1 pixel = 5-10cm. Individual voxel edges are invisible.

**High impact**: Ambient occlusion, directional shadows, per-voxel color noise, silhouette variation.

**Zero impact**: Normal maps, PBR roughness detail, smooth mesh extraction (all sub-pixel).

## Performance Budget

- 10K-40K fragments at 60fps is trivially within GPU budget
- Modern GPU handles 500K+ instanced cubes at 60fps
- Sub-pixel fragments: render as colored points, not cubes (avoids 40-80x quad waste)
- Instance buffer: 24 bytes/fragment × 100K max = 2.4 MB (nothing)
