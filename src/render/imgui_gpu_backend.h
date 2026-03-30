#pragma once
// Minimal ImGui backend for SDL3 GPU API.
// Handles font texture, vertex/index upload, and draw commands.
// Replaces imgui_impl_sdlrenderer3.

#include <SDL3/SDL.h>

struct ImDrawData;

void ImGuiGPU_Init(SDL_GPUDevice* device, SDL_Window* window);
void ImGuiGPU_Shutdown();
void ImGuiGPU_NewFrame();

// Call between SDL_BeginGPURenderPass and SDL_EndGPURenderPass.
// The render pass must have alpha blending enabled for ImGui.
// If pass is nullptr, creates its own pass targeting the swapchain texture.
void ImGuiGPU_RenderDrawData(ImDrawData* draw_data,
                              SDL_GPUCommandBuffer* cmd,
                              SDL_GPUTexture* render_target);
