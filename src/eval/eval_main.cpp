// MFD Evaluation Runner — Headless + Visual mode
//
// Usage:
//   mfd_eval                                        Visual mode (menu)
//   mfd_eval --all                                  Visual mode, run all
//   mfd_eval --headless --all                       Headless, run all
//   mfd_eval --headless --scenario pick_vs_sledge   Headless, one scenario
//   mfd_eval --headless --category tool_material    Headless, category
//   mfd_eval --headless --smoke                     Headless, CI smoke subset

#include "eval/scenario.h"
#include "eval/scenario_blocks.h"
#include "eval/session_log.h"
#include "eval/eval_tags.h"
#include "eval/scenarios/register.h"
#include "mfd/simulation.h"
#include "mfd/mesh_extract.h"
#include "log.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// ── Args ──

struct RunConfig {
    bool headless = false;
    bool run_all = false;
    bool smoke_only = false;
    const char* scenario_id = nullptr;
    const char* category_name = nullptr;
    int frame_override = 0;  // 0 = use scenario default, >0 = override frame count
    // Variant testing modes (docs/one-frame.md Section 12)
    const char* variant_name = nullptr;  // --variant=X: single variant, interactive
    bool compare_mode = false;           // --compare: multi-variant automated comparison
    const char* replay_dir = nullptr;    // --replay <dir>: open replay grid viewer
    bool blind = false;                  // --blind: randomize panel order in replay
};

static RunConfig parse_args(int argc, char** argv) {
    RunConfig cfg;
    for (int i = 1; i < argc; i++) {
        if (std::strcmp(argv[i], "--headless") == 0) cfg.headless = true;
        else if (std::strcmp(argv[i], "--all") == 0) cfg.run_all = true;
        else if (std::strcmp(argv[i], "--smoke") == 0) cfg.smoke_only = true;
        else if (std::strcmp(argv[i], "--scenario") == 0 && i + 1 < argc)
            cfg.scenario_id = argv[++i];
        else if (std::strcmp(argv[i], "--category") == 0 && i + 1 < argc)
            cfg.category_name = argv[++i];
        else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
            cfg.frame_override = std::atoi(argv[++i]);
        else if (std::strncmp(argv[i], "--variant=", 10) == 0)
            cfg.variant_name = argv[i] + 10;
        else if (std::strcmp(argv[i], "--variant") == 0 && i + 1 < argc)
            cfg.variant_name = argv[++i];
        else if (std::strcmp(argv[i], "--compare") == 0)
            cfg.compare_mode = true;
        else if (std::strcmp(argv[i], "--replay") == 0 && i + 1 < argc)
            cfg.replay_dir = argv[++i];
        else if (std::strcmp(argv[i], "--blind") == 0)
            cfg.blind = true;
    }
    return cfg;
}

static std::vector<const ScenarioDef*> select_scenarios(const RunConfig& cfg) {
    std::vector<const ScenarioDef*> selected;
    if (cfg.scenario_id) {
        const ScenarioDef* s = find_scenario(cfg.scenario_id);
        if (s) selected.push_back(s);
        else LOG_ERROR("scenario not found: {}", cfg.scenario_id);
    } else if (cfg.category_name) {
        ScenarioCategory cat = ScenarioCategory::TOOL_MATERIAL;
        if (std::strcmp(cfg.category_name, "tool_material") == 0)      cat = ScenarioCategory::TOOL_MATERIAL;
        else if (std::strcmp(cfg.category_name, "rigid_body") == 0)    cat = ScenarioCategory::RIGID_BODY;
        else if (std::strcmp(cfg.category_name, "end_to_end") == 0)    cat = ScenarioCategory::END_TO_END;
        else if (std::strcmp(cfg.category_name, "regression") == 0)    cat = ScenarioCategory::REGRESSION;
        else LOG_ERROR("unknown category: {}", cfg.category_name);
        selected = find_by_category(cat);
    } else if (cfg.smoke_only) {
        for (const auto& s : all_scenarios()) {
            if (s.ci_smoke) selected.push_back(&s);
        }
    } else {
        for (const auto& s : all_scenarios()) {
            selected.push_back(&s);
        }
    }
    return selected;
}

// ── Build EvalRecord from a completed scenario run ──

static EvalRecord build_record(const ScenarioDef& def, ScenarioContext& ctx,
                                float warmup_ms, float sim_ms,
                                const char* verdict = "unreviewed") {
    GateResult gate;
    if (def.auto_gate) gate = def.auto_gate(ctx.metrics);

    LOG_INFO("  status: {} | gate: {} | {}",
             runner_status_name(ctx.status),
             gate.pass ? "PASS" : "FAIL", gate.summary);

    EvalRecord record;
    record.scenario_id = def.id;
    record.scenario_version = def.version;
    record.scenario_hash = compute_scenario_hash(def);
    record.category = scenario_category_name(def.category);
    record.seed = def.seed;
    record.runner_status = ctx.status;
    record.abort_reason = ctx.abort_reason;
    record.verdict = verdict;
    record.gate = gate;
    record.metrics = ctx.metrics.values;
    record.capture_frame = (def.capture_frame == -1) ? def.frames : def.capture_frame;
    record.capture_reason = def.capture_reason;
    record.warmup_ms = warmup_ms;
    record.sim_ms = sim_ms;
    record.total_frames = def.frames;
    return record;
}

// ══════════════════════════════════════════════════════════════
// HEADLESS MODE
// ══════════════════════════════════════════════════════════════

static EvalRecord run_scenario_headless(const ScenarioDef& def) {
    LOG_INFO("────────────────────────────────────────");
    LOG_INFO("running: {} ({})", def.name, def.id);

    SimConfig sim_cfg;
    sim_cfg.grid_dim = 32;
    sim_cfg.cell_size = 0.05f;
    sim_cfg.num_substeps = 10;
    sim_cfg.num_iterations = 4;
    sim_cfg.num_solver_threads = 0;

    Simulation sim;
    sim.init(sim_cfg);

    ScenarioContext ctx;
    ctx.sim = &sim;
    ctx.total_frames = def.frames;

    auto t_start = std::chrono::steady_clock::now();
    if (def.setup) def.setup(ctx);
    if (def.warmup_frames > 0) blocks::step_frames(ctx, def.warmup_frames);

    auto t_sim_start = std::chrono::steady_clock::now();
    float warmup_ms = std::chrono::duration<float, std::milli>(t_sim_start - t_start).count();

    for (int frame = 0; frame < def.frames; frame++) {
        if (ctx.status != RunnerStatus::COMPLETED) break;
        if (def.tick) def.tick(ctx, frame);
        sim.step(1.0f / 60.0f);
        ctx.current_frame = frame + 1;
        if (blocks::any_nan(ctx)) { ctx.abort(RunnerStatus::ABORTED_NAN, "NaN at frame " + std::to_string(frame)); break; }
        if (sim.entities.size() > 500) { ctx.abort(RunnerStatus::ABORTED_BLOWUP, "Entity blowup"); break; }
        // Debug: log entity state around the action
        if (!sim.entities.empty() && (frame % 10 == 0 || frame == 11 || frame == 12)) {
            LOG_INFO("  frame {}: {} entities", frame, sim.entities.size());
            for (size_t ei = 0; ei < std::min(sim.entities.size(), (size_t)3); ei++) {
                const auto& e = sim.entities[ei];
                LOG_INFO("    ent{}: pos=({:.3f},{:.3f},{:.3f}) vel=({:.2f},{:.2f},{:.2f})",
                         e.entity_id, e.position.x, e.position.y, e.position.z,
                         e.velocity.x, e.velocity.y, e.velocity.z);
            }
        }
        sim.events.clear();
    }

    auto t_sim_end = std::chrono::steady_clock::now();
    float sim_ms = std::chrono::duration<float, std::milli>(t_sim_end - t_sim_start).count();

    if (def.evaluate && ctx.status == RunnerStatus::COMPLETED) def.evaluate(ctx);

    return build_record(def, ctx, warmup_ms, sim_ms);
}

static int run_headless(const RunConfig& cfg) {
    auto selected = select_scenarios(cfg);
    if (selected.empty()) { LOG_ERROR("no scenarios selected"); return 1; }

    LOG_INFO("mfd_eval: running {} scenarios (headless)", selected.size());
    EvalSession session = begin_session();

    int pass_count = 0, fail_count = 0;
    for (const ScenarioDef* def : selected) {
        EvalRecord record = run_scenario_headless(*def);
        if (record.gate.pass && record.runner_status == RunnerStatus::COMPLETED) pass_count++;
        else fail_count++;
        record_evaluation(session, record);
    }

    write_session(session);
    LOG_INFO("════════════════════════════════════════");
    LOG_INFO("EVAL SESSION COMPLETE: {} pass, {} fail", pass_count, fail_count);
    LOG_INFO("  output: {}/session.json", get_session_dir(session));
    return fail_count > 0 ? 1 : 0;
}

// ══════════════════════════════════════════════════════════════
// VISUAL MODE (SDL + ImGui)
// ══════════════════════════════════════════════════════════════

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "render/gpu_renderer.h"
#include "render/imgui_gpu_backend.h"

enum class EvalState {
    MENU,
    RUN,
    EVAL,
    SUMMARY,
};

// ── Verdict data being built during EVAL state ──
struct PendingVerdict {
    std::string verdict;         // "pass", "fail", "skip"
    bool tag_selected[eval_tags::ALL_COUNT] = {};
    char notes[1024] = {};
};

static int run_visual(const RunConfig& cfg) {
    // SDL init
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR("SDL_Init failed: {}", SDL_GetError());
        return 1;
    }

    constexpr int WIN_W = 1920;
    constexpr int WIN_H = 1080;

    SDL_Window* window = SDL_CreateWindow("MFD Eval Runner", WIN_W, WIN_H, SDL_WINDOW_RESIZABLE);
    if (!window) { LOG_ERROR("SDL_CreateWindow: {}", SDL_GetError()); return 1; }

    // GPU renderer init
    GPURenderer gpu = {};
    if (!gpu_init(gpu, window, "shaders/compiled")) {
        LOG_ERROR("gpu_init failed");
        return 1;
    }

    // ImGui init
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.0f;
    style.FrameRounding = 3.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.08f, 0.10f, 0.95f);

    ImGui_ImplSDL3_InitForOther(window);
    ImGuiGPU_Init(gpu.device, window);

    // State
    auto scenarios = select_scenarios(cfg);
    if (scenarios.empty()) {
        for (const auto& s : all_scenarios()) scenarios.push_back(&s);
    }

    EvalState state = EvalState::MENU;
    EvalSession session = begin_session();
    int current_scenario_idx = -1;

    // Scenario runtime state
    Simulation sim;
    ScenarioContext ctx;
    SimpleMesh grid_mesh;
    OrbitCamera cam;
    int run_frame = 0;
    float warmup_ms = 0, sim_ms = 0;
    EvalRecord current_record;
    PendingVerdict pending;
    bool screenshot_taken = false;

    // Reset simulation without touching camera
    auto reset_scenario = [&](int idx) {
        current_scenario_idx = idx;
        const ScenarioDef& def = *scenarios[idx];

        SimConfig sim_cfg;
        sim_cfg.grid_dim = 32;
        sim_cfg.cell_size = 0.05f;
        sim_cfg.num_substeps = 10;
        sim_cfg.num_iterations = 4;
        sim_cfg.num_solver_threads = 0;
        sim.init(sim_cfg);

        ctx = ScenarioContext{};
        ctx.sim = &sim;
        ctx.total_frames = def.frames;

        auto t0 = std::chrono::steady_clock::now();
        if (def.setup) def.setup(ctx);
        if (def.warmup_frames > 0) blocks::step_frames(ctx, def.warmup_frames);
        warmup_ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();

        extract_surface_mesh(grid_mesh, sim.grid);
        gpu_upload_grid_mesh(gpu, grid_mesh);

        run_frame = 0;
        sim_ms = 0;
        screenshot_taken = false;
        state = EvalState::RUN;
        LOG_INFO("visual: running {} ({})", def.name, def.id);
    };

    // Start a new scenario (reset sim + position camera)
    auto start_scenario = [&](int idx) {
        reset_scenario(idx);
        const ScenarioDef& def = *scenarios[idx];

        // Position camera to frame the content
        float cs = sim.config.cell_size;
        int dim = sim.config.grid_dim;
        Vec3 content_min = {(float)dim * cs, (float)dim * cs, (float)dim * cs};
        Vec3 content_max = {0, 0, 0};
        bool found_solid = false;
        for (int z = 0; z < dim; z++)
            for (int y = 0; y < dim; y++)
                for (int x = 0; x < dim; x++) {
                    if (is_solid(static_cast<MaterialId>(sim.grid.get(x,y,z).material_id))) {
                        Vec3 p = {x * cs, y * cs, z * cs};
                        content_min.x = std::min(content_min.x, p.x);
                        content_min.y = std::min(content_min.y, p.y);
                        content_min.z = std::min(content_min.z, p.z);
                        content_max.x = std::max(content_max.x, p.x + cs);
                        content_max.y = std::max(content_max.y, p.y + cs);
                        content_max.z = std::max(content_max.z, p.z + cs);
                        found_solid = true;
                    }
                }
        if (found_solid) {
            cam.target = {
                (content_min.x + content_max.x) * 0.5f,
                (content_min.y + content_max.y) * 0.35f,
                (content_min.z + content_max.z) * 0.5f
            };
            float extent = std::max({content_max.x - content_min.x,
                                     content_max.y - content_min.y,
                                     content_max.z - content_min.z});
            cam.dist = extent * 2.5f;
        } else {
            float ge = cs * dim;
            cam.target = {ge * 0.5f, ge * 0.25f, ge * 0.5f};
            cam.dist = ge * 1.5f;
        }
        cam.yaw = 0.8f;
        cam.pitch = 0.5f;
    };

    auto finish_run = [&]() {
        const ScenarioDef& def = *scenarios[current_scenario_idx];

        // Record sim config into metrics so it shows in JSON + eval panel
        ctx.metrics.record("cell_size", sim.config.cell_size);
        ctx.metrics.record("grid_dim", static_cast<float>(sim.config.grid_dim));
        ctx.metrics.record("num_substeps", static_cast<float>(sim.config.num_substeps));
        ctx.metrics.record("num_iterations", static_cast<float>(sim.config.num_iterations));
        ctx.metrics.record("frames_run", static_cast<float>(run_frame));

        if (def.evaluate && ctx.status == RunnerStatus::COMPLETED)
            def.evaluate(ctx);

        current_record = build_record(def, ctx, warmup_ms, sim_ms);

        // Take screenshot
        std::string ss_name = std::string(def.id) + "_frame" + std::to_string(run_frame) + ".bmp";
        std::string ss_path = get_session_dir(session) + "/" + ss_name;
        if (gpu_capture_screenshot(gpu, ss_path.c_str())) {
            current_record.artifacts["screenshot"] = ss_name;
            LOG_INFO("  screenshot: {}", ss_name);
        }

        pending = PendingVerdict{};
        state = EvalState::EVAL;
    };

    auto submit_verdict = [&]() {
        current_record.verdict = pending.verdict;
        for (int i = 0; i < eval_tags::ALL_COUNT; i++) {
            if (pending.tag_selected[i])
                current_record.tags.push_back(eval_tags::ALL[i]);
        }
        current_record.notes = pending.notes;

        record_evaluation(session, current_record);
        LOG_INFO("  verdict: {} | notes: {}", current_record.verdict, current_record.notes);

        // Advance to next scenario or back to menu
        if (cfg.run_all && current_scenario_idx + 1 < static_cast<int>(scenarios.size())) {
            start_scenario(current_scenario_idx + 1);
        } else {
            state = (session.evaluations.size() >= scenarios.size()) ? EvalState::SUMMARY : EvalState::MENU;
        }
    };

    // ── Main loop ──
    bool running = true;
    while (running) {
        // Events
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) running = false;
            if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) {
                if (state == EvalState::RUN || state == EvalState::EVAL)
                    state = EvalState::MENU;
                else
                    running = false;
            }
            // E = stop simulation and go to evaluation
            // R = replay current scenario (keeps camera)
            // These work unless you're actively typing in a text field
            if (ev.type == SDL_EVENT_KEY_DOWN && !io.WantTextInput) {
                if (ev.key.key == SDLK_E && state == EvalState::RUN) {
                    finish_run();
                }
                if (ev.key.key == SDLK_R && (state == EvalState::RUN || state == EvalState::EVAL) && current_scenario_idx >= 0) {
                    reset_scenario(current_scenario_idx);
                }
            }
            // Camera controls during RUN and EVAL (when not interacting with ImGui)
            if ((state == EvalState::RUN || state == EvalState::EVAL) && !io.WantCaptureMouse) {
                // Right-click drag: orbit
                if (ev.type == SDL_EVENT_MOUSE_MOTION && (ev.motion.state & SDL_BUTTON_RMASK)) {
                    cam.rotate(ev.motion.xrel * 0.005f, -ev.motion.yrel * 0.005f);
                }
                // Middle-click drag: pan target
                if (ev.type == SDL_EVENT_MOUSE_MOTION && (ev.motion.state & SDL_BUTTON_MMASK)) {
                    Vec3 eye_pos = cam.eye();
                    Vec3 fwd = norm(cam.target - eye_pos);
                    Vec3 right = norm(cross(fwd, Vec3{0, 1, 0}));
                    Vec3 up = cross(right, fwd);
                    float pan_speed = cam.dist * 0.002f;
                    cam.target = cam.target - right * (ev.motion.xrel * pan_speed)
                                            + up * (ev.motion.yrel * pan_speed);
                }
                // Scroll: zoom
                if (ev.type == SDL_EVENT_MOUSE_WHEEL) cam.zoom(-ev.wheel.y * 0.3f);
            }
            // Keyboard camera (always available in RUN/EVAL)
            if ((state == EvalState::RUN || state == EvalState::EVAL) && !io.WantCaptureKeyboard) {
                if (ev.type == SDL_EVENT_KEY_DOWN) {
                    float rot = 0.08f;
                    if (ev.key.key == SDLK_LEFT)  cam.rotate(-rot, 0);
                    if (ev.key.key == SDLK_RIGHT) cam.rotate( rot, 0);
                    if (ev.key.key == SDLK_UP)    cam.rotate(0,  rot);
                    if (ev.key.key == SDLK_DOWN)  cam.rotate(0, -rot);
                    // WASD pan
                    Vec3 eye_pos = cam.eye();
                    Vec3 fwd = norm(cam.target - eye_pos);
                    Vec3 right = norm(cross(fwd, Vec3{0, 1, 0}));
                    float pan = cam.dist * 0.05f;
                    if (ev.key.key == SDLK_W) cam.target = cam.target + fwd * pan;
                    if (ev.key.key == SDLK_S) cam.target = cam.target - fwd * pan;
                    if (ev.key.key == SDLK_A) cam.target = cam.target - right * pan;
                    if (ev.key.key == SDLK_D) cam.target = cam.target + right * pan;
                }
            }
        }

        // ImGui new frame
        ImGuiGPU_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        int win_w, win_h;
        SDL_GetWindowSize(window, &win_w, &win_h);

        switch (state) {

        // ════════════════════════════════════════════════════
        // MENU
        // ════════════════════════════════════════════════════
        case EvalState::MENU: {

            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(win_w), static_cast<float>(win_h)));
            ImGui::Begin("MFD Evaluation Lab", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar);

            ImVec4 col_title = {0.91f, 0.27f, 0.37f, 1.0f};
            ImVec4 col_mat   = {0.85f, 0.65f, 0.35f, 1.0f};
            ImVec4 col_tool  = {0.40f, 0.70f, 0.95f, 1.0f};
            ImVec4 col_env   = {0.40f, 0.80f, 0.50f, 1.0f};
            ImVec4 col_q     = {0.65f, 0.60f, 0.80f, 1.0f};
            ImVec4 col_dim   = {0.45f, 0.45f, 0.50f, 1.0f};
            ImVec4 col_val   = {0.78f, 0.78f, 0.82f, 1.0f};
            ImVec4 col_pass  = {0.20f, 0.85f, 0.45f, 1.0f};
            ImVec4 col_fail  = {1.00f, 0.35f, 0.35f, 1.0f};

            float col2 = 80.0f;   // label → value offset
            float mid  = static_cast<float>(win_w) * 0.48f; // midpoint for two-column rows

            ImGui::TextColored(col_title, "MFD EVALUATION LAB");
            ImGui::SameLine();
            ImGui::TextColored(col_dim, "  %d scenarios", static_cast<int>(scenarios.size()));
            ImGui::Spacing();

            auto find_prev = [&](const char* id) -> const EvalRecord* {
                for (const auto& e : session.evaluations)
                    if (e.scenario_id == id) return &e;
                return nullptr;
            };

            for (int i = 0; i < static_cast<int>(scenarios.size()); i++) {
                const ScenarioDef& s = *scenarios[i];
                const EvalRecord* prev = find_prev(s.id);

                ImGui::PushID(i);

                // Hover highlight
                bool hovered = false;
                ImVec4 card_bg = {0.10f, 0.10f, 0.13f, 1.0f};
                ImVec4 card_hover = {0.14f, 0.14f, 0.18f, 1.0f};
                ImGui::PushStyleColor(ImGuiCol_ChildBg, card_bg);
                ImGui::BeginChild("card", ImVec2(-1, 0), ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);

                // Row 1: Name + status badge (right-aligned)
                ImGui::TextColored({0.92f, 0.92f, 0.95f, 1.0f}, "%s", s.name);
                if (prev) {
                    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 40);
                    if (prev->verdict == "pass")
                        ImGui::TextColored(col_pass, "PASS");
                    else if (prev->verdict == "fail")
                        ImGui::TextColored(col_fail, "FAIL");
                    else
                        ImGui::TextColored(col_dim, "DONE");
                }

                // Row 2: Material + Env (two-column)
                if (s.material[0] || s.environment[0]) {
                    if (s.material[0]) {
                        ImGui::TextColored(col_mat, "Material");
                        ImGui::SameLine(col2); ImGui::TextColored(col_val, "%s", s.material);
                    }
                    if (s.environment[0]) {
                        ImGui::SameLine(mid);
                        ImGui::TextColored(col_env, "Env");
                        ImGui::SameLine(mid + col2); ImGui::TextColored(col_val, "%s", s.environment);
                    }
                }

                // Row 3: Tool + Question (two-column)
                if (s.tool[0] || s.test_question[0]) {
                    if (s.tool[0]) {
                        ImGui::TextColored(col_tool, "Tool");
                        ImGui::SameLine(col2); ImGui::TextColored(col_val, "%s", s.tool);
                    }
                }
                if (s.test_question[0]) {
                    ImGui::TextColored(col_q, "?"); ImGui::SameLine();
                    ImGui::TextColored(col_dim, "%s", s.test_question);
                }

                hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
                ImGui::EndChild();
                ImGui::PopStyleColor();

                // Whole card clickable
                if (ImGui::IsItemHovered()) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (ImGui::IsMouseClicked(0)) start_scenario(i);
                }

                ImGui::Spacing();
                ImGui::PopID();
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            if (ImGui::Button("Run All", ImVec2(100, 28))) start_scenario(0);
            ImGui::SameLine();
            if (!session.evaluations.empty() && ImGui::Button("Summary", ImVec2(100, 28)))
                state = EvalState::SUMMARY;
            ImGui::SameLine();
            if (ImGui::Button("Quit", ImVec2(70, 28))) running = false;

            ImGui::End();
            break;
        }

        // ════════════════════════════════════════════════════
        // RUN — simulate + render
        // ════════════════════════════════════════════════════
        case EvalState::RUN: {
            const ScenarioDef& def = *scenarios[current_scenario_idx];

            // Simulation runs continuously — no frame limit in visual mode.
            // Scripted actions (tick) only fire during the scenario's defined frame window.
            {
                if (def.tick && run_frame < def.frames) def.tick(ctx, run_frame);
                auto t0 = std::chrono::steady_clock::now();
                sim.step(1.0f / 60.0f);
                sim_ms += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
                ctx.current_frame = run_frame + 1;

                if (blocks::any_nan(ctx)) { ctx.abort(RunnerStatus::ABORTED_NAN, "NaN"); finish_run(); break; }
                if (sim.entities.size() > 500) { ctx.abort(RunnerStatus::ABORTED_BLOWUP, "Blowup"); finish_run(); break; }

                // Only re-extract mesh when grid topology changed
                bool grid_changed = false;
                for (int ei = 0; ei < sim.events.count; ei++) {
                    if (sim.events.events[ei].type == EventType::BOND_FRACTURE ||
                        sim.events.events[ei].type == EventType::CELL_CARVED) {
                        grid_changed = true;
                        break;
                    }
                }
                sim.events.clear();

                if (grid_changed) {
                    extract_surface_mesh(grid_mesh, sim.grid);
                    gpu_upload_grid_mesh(gpu, grid_mesh);
                }

                run_frame++;
            }

            // 3D rendering handled in the GPU frame block below

            // HUD overlay
            ImGui::SetNextWindowPos(ImVec2(10, 10));
            ImGui::SetNextWindowSize(ImVec2(280, 0));
            ImGui::Begin("##hud", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_AlwaysAutoResize);
            ImVec4 hud_mat  = {0.85f, 0.65f, 0.35f, 1.0f};
            ImVec4 hud_tool = {0.40f, 0.70f, 0.95f, 1.0f};
            ImVec4 hud_env  = {0.40f, 0.80f, 0.50f, 1.0f};
            ImVec4 hud_q    = {0.65f, 0.60f, 0.80f, 1.0f};
            ImVec4 hud_dim  = {0.50f, 0.50f, 0.55f, 1.0f};
            ImVec4 hud_val  = {0.85f, 0.85f, 0.90f, 1.0f};

            ImGui::TextColored(ImVec4(0.91f, 0.27f, 0.37f, 1), "%s", def.name);
            if (def.material[0]) { ImGui::TextColored(hud_mat, "Material"); ImGui::SameLine(80); ImGui::TextColored(hud_val, "%s", def.material); }
            if (def.tool[0])     { ImGui::TextColored(hud_tool, "Tool");    ImGui::SameLine(80); ImGui::TextColored(hud_val, "%s", def.tool); }
            if (def.environment[0]) { ImGui::TextColored(hud_env, "Env");   ImGui::SameLine(80); ImGui::TextColored(hud_val, "%s", def.environment); }
            ImGui::Separator();

            // Live stats with FPS
            static float frame_times[60] = {};
            static int ft_idx = 0;
            auto now_ft = std::chrono::steady_clock::now();
            static auto last_ft = now_ft;
            float dt_ms = std::chrono::duration<float, std::milli>(now_ft - last_ft).count();
            last_ft = now_ft;
            frame_times[ft_idx % 60] = dt_ms;
            ft_idx++;
            float avg_ms = 0; for (int fi = 0; fi < 60; fi++) avg_ms += frame_times[fi]; avg_ms /= 60.0f;
            float fps = (avg_ms > 0.001f) ? 1000.0f / avg_ms : 0.0f;

            ImGui::TextColored(hud_val, "Frame %d", run_frame);
            ImGui::SameLine(100);
            ImGui::TextColored(hud_dim, "%.1f sec", run_frame / 60.0f);
            if (run_frame % 60 == 0 && run_frame > 0) {
                LOG_INFO("  perf: {:.0f} FPS ({:.1f} ms) | {} entities | frame {}",
                         fps, avg_ms, sim.entities.size(), run_frame);
            }
            ImGui::TextColored(ImVec4(fps > 55 ? 0.2f : fps > 30 ? 0.85f : 1.0f,
                                       fps > 55 ? 0.85f : fps > 30 ? 0.65f : 0.3f,
                                       fps > 55 ? 0.45f : 0.35f, 1.0f),
                               "%.0f FPS (%.1f ms)", fps, avg_ms);
            ImGui::TextColored(hud_val, "Entities: %d", static_cast<int>(sim.entities.size()));
            ImGui::SameLine(160);
            ImGui::TextColored(hud_dim, "Bonds: %d", sim.bonds.count);

            if (def.test_question[0]) {
                ImGui::Separator();
                ImGui::TextColored(hud_q, "? %s", def.test_question);
            }
            ImGui::Separator();
            if (ImGui::Button("Stop & Evaluate [E]")) {
                finish_run();
            }
            ImGui::SameLine();
            if (ImGui::Button("Replay [R]")) {
                reset_scenario(current_scenario_idx);
            }
            ImGui::End();
            break;
        }

        // ════════════════════════════════════════════════════
        // EVAL — frozen frame + verdict panel
        // ════════════════════════════════════════════════════
        case EvalState::EVAL: {
            const ScenarioDef& def = *scenarios[current_scenario_idx];

            // Left: render frozen sim
            // 3D rendering handled in the GPU frame block below

            // Right panel: evaluation UI
            float panel_w = 380.0f;
            ImGui::SetNextWindowPos(ImVec2(static_cast<float>(win_w) - panel_w, 0));
            ImGui::SetNextWindowSize(ImVec2(panel_w, static_cast<float>(win_h)));
            ImGui::Begin("Evaluation", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoCollapse);

            // Color palette (same as menu)
            ImVec4 ev_mat  = {0.85f, 0.65f, 0.35f, 1.0f};
            ImVec4 ev_tool = {0.40f, 0.70f, 0.95f, 1.0f};
            ImVec4 ev_env  = {0.40f, 0.80f, 0.50f, 1.0f};
            ImVec4 ev_q    = {0.65f, 0.60f, 0.80f, 1.0f};
            ImVec4 ev_dim  = {0.50f, 0.50f, 0.55f, 1.0f};
            ImVec4 ev_val  = {0.85f, 0.85f, 0.90f, 1.0f};

            ImGui::TextColored(ImVec4(0.91f, 0.27f, 0.37f, 1), "%s", def.name);
            if (def.material[0]) { ImGui::TextColored(ev_mat, "Material"); ImGui::SameLine(90); ImGui::TextColored(ev_val, "%s", def.material); }
            if (def.tool[0])     { ImGui::TextColored(ev_tool, "Tool");    ImGui::SameLine(90); ImGui::TextColored(ev_val, "%s", def.tool); }
            if (def.environment[0]) { ImGui::TextColored(ev_env, "Env");   ImGui::SameLine(90); ImGui::TextColored(ev_val, "%s", def.environment); }
            ImGui::Separator();

            if (def.test_question[0]) {
                ImGui::TextColored(ev_q, "? %s", def.test_question);
            }
            if (def.eval_prompt[0]) {
                ImGui::TextColored(ev_dim, "Look for: %s", def.eval_prompt);
            }
            ImGui::Separator();

            // Gate result
            if (current_record.gate.pass)
                ImGui::TextColored(ImVec4(0, 0.8f, 0.4f, 1), "Gate: PASS");
            else
                ImGui::TextColored(ImVec4(1, 0.3f, 0.3f, 1), "Gate: FAIL");
            ImGui::TextWrapped("%s", current_record.gate.summary.c_str());
            for (const auto& fc : current_record.gate.failed_checks)
                ImGui::BulletText("%s", fc.c_str());
            ImGui::Separator();

            // Metrics
            if (ImGui::CollapsingHeader("Metrics", ImGuiTreeNodeFlags_DefaultOpen)) {
                for (const auto& [name, val] : current_record.metrics) {
                    ImGui::Text("  %s: %.3f", name.c_str(), val);
                }
            }
            ImGui::Separator();

            // Verdict buttons
            ImGui::Text("Your Verdict:");
            ImVec4 green(0, 0.8f, 0.4f, 1), red(1, 0.3f, 0.3f, 1), gray(0.5f, 0.5f, 0.5f, 1);

            bool is_pass = (pending.verdict == "pass");
            bool is_fail = (pending.verdict == "fail");
            bool is_skip = (pending.verdict == "skip");

            if (is_pass) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0.4f, 0.2f, 1));
            if (ImGui::Button("LOOKS GOOD", ImVec2(110, 40))) pending.verdict = "pass";
            if (is_pass) ImGui::PopStyleColor();

            ImGui::SameLine();
            if (is_fail) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.5f, 0.1f, 0.1f, 1));
            if (ImGui::Button("LOOKS WRONG", ImVec2(110, 40))) pending.verdict = "fail";
            if (is_fail) ImGui::PopStyleColor();

            ImGui::SameLine();
            if (is_skip) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.3f, 0.3f, 0.3f, 1));
            if (ImGui::Button("SKIP", ImVec2(60, 40))) pending.verdict = "skip";
            if (is_skip) ImGui::PopStyleColor();

            ImGui::Separator();

            // Quick tags
            ImGui::Text("Quick Tags:");
            for (int t = 0; t < eval_tags::ALL_COUNT; t++) {
                if (t > 0 && t % 3 != 0) ImGui::SameLine();
                if (pending.tag_selected[t]) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.15f, 0.2f, 1));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.8f, 0.8f, 1));
                }
                if (ImGui::SmallButton(eval_tags::ALL[t]))
                    pending.tag_selected[t] = !pending.tag_selected[t];
                if (pending.tag_selected[t])
                    ImGui::PopStyleColor(2);
            }
            ImGui::Separator();

            // Notes
            ImGui::Text("Notes:");
            ImGui::InputTextMultiline("##notes", pending.notes, sizeof(pending.notes),
                                       ImVec2(-1, 80));
            ImGui::Separator();

            // Actions
            bool can_submit = !pending.verdict.empty();
            if (!can_submit) ImGui::BeginDisabled();
            if (ImGui::Button("Submit & Next", ImVec2(-1, 35))) {
                submit_verdict();
            }
            if (!can_submit) ImGui::EndDisabled();

            if (ImGui::Button("Replay [R]", ImVec2(-1, 25))) {
                reset_scenario(current_scenario_idx);
            }
            if (ImGui::Button("Back to Menu", ImVec2(-1, 25))) {
                state = EvalState::MENU;
            }

            ImGui::End();
            break;
        }

        // ════════════════════════════════════════════════════
        // SUMMARY
        // ════════════════════════════════════════════════════
        case EvalState::SUMMARY: {

            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(win_w), static_cast<float>(win_h)));
            ImGui::Begin("Session Summary", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar);

            ImGui::TextColored(ImVec4(0.91f, 0.27f, 0.37f, 1), "SESSION SUMMARY");
            ImGui::Separator();

            // Count verdicts
            int n_pass = 0, n_fail = 0, n_skip = 0, n_unrev = 0;
            for (const auto& e : session.evaluations) {
                if (e.verdict == "pass") n_pass++;
                else if (e.verdict == "fail") n_fail++;
                else if (e.verdict == "skip") n_skip++;
                else n_unrev++;
            }
            ImGui::TextColored(ImVec4(0, 0.8f, 0.4f, 1), "PASS: %d", n_pass);
            ImGui::SameLine(120);
            ImGui::TextColored(ImVec4(1, 0.3f, 0.3f, 1), "FAIL: %d", n_fail);
            ImGui::SameLine(240);
            ImGui::TextDisabled("SKIP: %d  UNREVIEWED: %d", n_skip, n_unrev);
            ImGui::Separator();

            // Table
            if (ImGui::BeginTable("results", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("Scenario");
                ImGui::TableSetupColumn("Verdict");
                ImGui::TableSetupColumn("Gate");
                ImGui::TableSetupColumn("Tags");
                ImGui::TableSetupColumn("Notes");
                ImGui::TableHeadersRow();

                for (const auto& e : session.evaluations) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn(); ImGui::TextUnformatted(e.scenario_id.c_str());
                    ImGui::TableNextColumn();
                    if (e.verdict == "pass") ImGui::TextColored(ImVec4(0,0.8f,0.4f,1), "PASS");
                    else if (e.verdict == "fail") ImGui::TextColored(ImVec4(1,0.3f,0.3f,1), "FAIL");
                    else ImGui::TextDisabled("%s", e.verdict.c_str());
                    ImGui::TableNextColumn();
                    if (e.gate.pass) ImGui::TextColored(ImVec4(0,0.8f,0.4f,1), "PASS");
                    else ImGui::TextColored(ImVec4(1,0.3f,0.3f,1), "FAIL");
                    ImGui::TableNextColumn();
                    for (const auto& tag : e.tags) { ImGui::TextDisabled("%s", tag.c_str()); ImGui::SameLine(); }
                    ImGui::TableNextColumn(); ImGui::TextWrapped("%s", e.notes.c_str());
                }
                ImGui::EndTable();
            }

            ImGui::Separator();
            ImGui::TextDisabled("Session: %s", get_session_dir(session).c_str());

            if (ImGui::Button("Save & Close")) {
                write_session(session);
                running = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Back to Menu")) {
                state = EvalState::MENU;
            }

            ImGui::End();
            break;
        }
        } // switch

        // GPU rendering: acquire → upload → 3D pass → ImGui pass → submit
        ImGui::Render();
        bool need_3d = (state == EvalState::RUN || state == EvalState::EVAL);
        GPUFrame gpu_frame = gpu_acquire_frame(gpu);
        if (gpu_frame.cmd) {
            // Upload instance data on the FRAME's command buffer (copy pass first)
            if (need_3d && !sim.entities.empty()) {
                std::vector<VoxelInstance> instances(sim.entities.size());
                for (size_t ei = 0; ei < sim.entities.size(); ei++) {
                    const auto& ent = sim.entities[ei];
                    instances[ei].px = ent.position.x;
                    instances[ei].py = ent.position.y;
                    instances[ei].pz = ent.position.z;
                    instances[ei].scale = sim.config.cell_size;
                    instances[ei].color = pack_rgba(160, 160, 170);
                }
                gpu_upload_frame_data(gpu, gpu_frame, instances.data(),
                                      static_cast<uint32_t>(instances.size()));
            } else {
                gpu_upload_frame_data(gpu, gpu_frame, nullptr, 0);
            }

            // 3D render pass
            gpu_begin_3d_pass(gpu, gpu_frame, need_3d);
            if (need_3d) {
                SceneUniforms uniforms = {};
                int ww, wh; SDL_GetWindowSize(window, &ww, &wh);
                float aspect = static_cast<float>(ww) / static_cast<float>(wh);
                uniforms.view_projection = cam.view_projection(aspect);
                uniforms.light_dir[0] = 0.4f; uniforms.light_dir[1] = -0.8f; uniforms.light_dir[2] = 0.3f;

                gpu_draw_static_mesh(gpu, gpu_frame, uniforms);
                gpu_draw_instances(gpu, gpu_frame, uniforms,
                                    static_cast<uint32_t>(sim.entities.size()));
            }
            gpu_end_3d_pass(gpu, gpu_frame);

            // ImGui pass (LOADOP_LOAD preserves 3D underneath)
            ImGuiGPU_RenderDrawData(ImGui::GetDrawData(), gpu_frame.cmd, gpu_frame.swapchain_tex);

            gpu_submit_frame(gpu, gpu_frame);
        }
    }

    // Save session if any evaluations were recorded
    if (!session.evaluations.empty()) {
        write_session(session);
        LOG_INFO("session saved: {}/session.json", get_session_dir(session));
    }

    // Cleanup
    ImGuiGPU_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    gpu_shutdown(gpu);
    SDL_DestroyWindow(window);
    SDL_Quit();

    return 0;
}

// ══════════════════════════════════════════════════════════════
// VARIANT COMPARE MODE (--compare)
// ══════════════════════════════════════════════════════════════

#include "variant/variant.h"
#include "variant/variant_runner.h"
#include "variant/variant_compare.h"
#include "variant/viewer/replay_grid.h"
#include "variant/domains/solver_variants.h"

static int run_compare(const RunConfig& cfg) {
    register_solver_variants();

    auto scenarios = select_scenarios(cfg);
    if (scenarios.empty()) {
        // Default: use sledge_strike
        const ScenarioDef* sledge = find_scenario("sledge_strike");
        if (sledge) scenarios.push_back(sledge);
    }

    int variant_count = get_variant_count();
    const VariantDef* variants = get_variants();

    LOG_INFO("variant compare: {} variants x {} scenarios", variant_count, scenarios.size());

    std::vector<RunRecord> all_records;

    // If a specific variant was requested via --variant, only run that one
    for (int v = 0; v < variant_count; v++) {
        if (cfg.variant_name && std::strcmp(variants[v].name, cfg.variant_name) != 0)
            continue;

        for (const ScenarioDef* def : scenarios) {
            VariantScenario vs;
            vs.name = def->id;
            vs.source = def;
            vs.seed = def->seed;
            vs.frames = (cfg.frame_override > 0) ? cfg.frame_override : def->frames;

            VariantRunConfig run_cfg;
            run_cfg.capture_frames = true;
            run_cfg.capture_dir = "captures";
            RunRecord rec = run_variant(variants[v], vs, run_cfg);
            all_records.push_back(std::move(rec));
        }
    }

    // Apply baseline-relative gates (mandatory in compare mode)
    // Production variants exceeding thresholds auto-fail as DRIFT.
    apply_baseline_gates(all_records);

    // Print comparison table
    print_comparison_table(all_records);

    // Write individual run records (timestamped to avoid overwriting)
    for (const auto& rec : all_records) {
        std::string path = "test_results/variant_records/" +
                           rec.variant + "_" + rec.scenario + "_" + rec.timestamp + ".json";
        // Replace colons in timestamp for filesystem safety
        for (char& c : path) { if (c == ':') c = '-'; }
        if (!write_run_record_json(rec, path.c_str())) {
            LOG_WARN("failed to write run record: {}", path);
        }
    }

    return 0;
}

// ══════════════════════════════════════════════════════════════
// REPLAY VIEWER MODE (--replay <dir> [--blind])
// TODO: Needs proper design as a separate module using GPURenderer
//       with mesh extraction (not inline cube rendering).
//       See: memory/project_replay_viewer_status.md
// ══════════════════════════════════════════════════════════════

static int run_replay_stub(const RunConfig& cfg) {
    LOG_INFO("--replay: not yet implemented");
    LOG_INFO("The replay viewer needs a proper design as a separate module using");
    LOG_INFO("GPURenderer with mesh extraction (greedy meshing + entity fragments).");
    LOG_INFO("Use --compare for CLI variant comparison with metrics table.");
    LOG_INFO("");
    LOG_INFO("Captures exist in: {}", cfg.replay_dir);

    // Load and report what's available
    ReplayGrid grid;
    if (!grid.load_from_directory(cfg.replay_dir)) {
        LOG_ERROR("replay: failed to load captures from '{}'", cfg.replay_dir);
        return 1;
    }

    LOG_INFO("replay: {} captures loaded:", grid.panels.size());
    for (const auto& p : grid.panels) {
        int frame_count = static_cast<int>(p.capture.frames.size());
        LOG_INFO("  {} ({} frames)", p.capture.variant_name, frame_count);
    }
    LOG_INFO("");
    LOG_INFO("To compare variants, use: mfd_eval --compare --scenario sledge_strike");
    return 0;

    // === DISABLED: broken inline replay viewer ===
    // The code below rendered voxels as individual cubes which is wrong.
    // Proper implementation needs mesh extraction per frame.
    // See: memory/project_replay_viewer_status.md
    (void)cfg; // suppress unused warning
    if (false) {

    // SDL + GPU init
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR("SDL_Init failed: {}", SDL_GetError());
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow("MFD Replay Grid",
                                          1400, 900, SDL_WINDOW_RESIZABLE);
    if (!window) {
        LOG_ERROR("SDL_CreateWindow failed: {}", SDL_GetError());
        return 1;
    }

    GPURenderer renderer;
    if (!gpu_init(renderer, window)) {
        LOG_ERROR("GPU renderer init failed");
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    // ImGui init
    ImGui::CreateContext();
    ImGui_ImplSDL3_InitForOther(window);
    ImGuiGPU_Init(renderer.device, window);

    // Layout
    int panel_count = static_cast<int>(grid.panels.size());
    int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<float>(panel_count))));
    if (cols < 1) cols = 1;
    int rows_count = (panel_count + cols - 1) / cols;
    float cell_size = 0.025f; // sledge_strike uses 0.025m cells
    float spacing = 2.0f;    // world-space gap between panels

    // Shared camera centered on the grid of panels
    OrbitCamera camera;
    camera.target = {cols * spacing * 0.5f, 0.5f, rows_count * spacing * 0.5f};
    camera.dist = static_cast<float>(std::max(cols, rows_count)) * spacing * 1.0f;
    camera.pitch = 0.5f;

    // Sort panels by display order (for blind mode)
    std::vector<size_t> display_order(grid.panels.size());
    for (size_t i = 0; i < grid.panels.size(); i++) display_order[i] = i;
    std::sort(display_order.begin(), display_order.end(),
              [&](size_t a, size_t b) {
                  return grid.panels[a].display_order < grid.panels[b].display_order;
              });

    // Per-panel instance data: start offset + count in the shared buffer
    struct PanelDraw {
        uint32_t first_instance;
        uint32_t instance_count;
    };

    // Main loop
    bool running = true;
    Uint64 last_time = SDL_GetTicks();
    bool mouse_dragging = false;

    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) running = false;
            if (event.type == SDL_EVENT_KEY_DOWN) {
                if (event.key.key == SDLK_ESCAPE) running = false;
                if (event.key.key == SDLK_SPACE) grid.playing = !grid.playing;
                if (event.key.key == SDLK_LEFT) grid.set_frame(grid.current_frame - 1);
                if (event.key.key == SDLK_RIGHT) grid.set_frame(grid.current_frame + 1);
                if (event.key.key == SDLK_HOME) grid.set_frame(0);
                if (event.key.key == SDLK_END) grid.set_frame(grid.max_frames - 1);
            }
            if (!ImGui::GetIO().WantCaptureMouse) {
                if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT)
                    mouse_dragging = true;
                if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT)
                    mouse_dragging = false;
                if (event.type == SDL_EVENT_MOUSE_MOTION && mouse_dragging)
                    camera.rotate(event.motion.xrel * 0.005f, -event.motion.yrel * 0.005f);
                if (event.type == SDL_EVENT_MOUSE_WHEEL)
                    camera.zoom(-event.wheel.y * 0.5f);
            }
        }

        Uint64 now = SDL_GetTicks();
        float dt = static_cast<float>(now - last_time) / 1000.0f;
        last_time = now;
        grid.advance(dt);

        // Build combined surface mesh for all panels (offset in world space)
        // + entity instances per panel for flying debris
        SimpleMesh combined_mesh;
        combined_mesh.clear();
        std::vector<VoxelInstance> all_instances;
        std::vector<PanelDraw> panel_draws(panel_count);
        all_instances.reserve(panel_count * 500);

        for (size_t di = 0; di < display_order.size(); di++) {
            size_t idx = display_order[di];
            auto& panel = grid.panels[idx];
            int col = static_cast<int>(di) % cols;
            int row = static_cast<int>(di) / cols;
            float offset_x = col * spacing;
            float offset_z = row * spacing;

            uint32_t inst_start = static_cast<uint32_t>(all_instances.size());

            int f = grid.current_frame;
            if (f >= 0 && f < static_cast<int>(panel.capture.frames.size())) {
                float cs = panel.capture.cell_size > 0.0f ? panel.capture.cell_size : cell_size;
                int gdim = panel.capture.grid_dim > 0 ? panel.capture.grid_dim : 48;

                // Extract surface mesh for this panel's grid state
                SimpleMesh panel_mesh;
                build_frame_mesh(panel.capture.frames[f], gdim, cs, panel_mesh);

                // Merge into combined mesh with world-space offset
                uint32_t vert_offset = combined_mesh.vertex_count;
                for (uint32_t v = 0; v < panel_mesh.vertex_count; v++) {
                    combined_mesh.positions.push_back(panel_mesh.positions[v*3 + 0] + offset_x);
                    combined_mesh.positions.push_back(panel_mesh.positions[v*3 + 1]);
                    combined_mesh.positions.push_back(panel_mesh.positions[v*3 + 2] + offset_z);
                    combined_mesh.normals.push_back(panel_mesh.normals[v*3 + 0]);
                    combined_mesh.normals.push_back(panel_mesh.normals[v*3 + 1]);
                    combined_mesh.normals.push_back(panel_mesh.normals[v*3 + 2]);
                    combined_mesh.colors.push_back(panel_mesh.colors[v*3 + 0]);
                    combined_mesh.colors.push_back(panel_mesh.colors[v*3 + 1]);
                    combined_mesh.colors.push_back(panel_mesh.colors[v*3 + 2]);
                    combined_mesh.ao.push_back(panel_mesh.ao[v]);
                }
                combined_mesh.vertex_count += panel_mesh.vertex_count;
                for (uint32_t idx_val : panel_mesh.indices) {
                    combined_mesh.indices.push_back(idx_val + vert_offset);
                }
                combined_mesh.index_count += panel_mesh.index_count;

                // Build entity instances with offset
                std::vector<VoxelInstance> ent_instances;
                build_entity_instances(panel.capture.frames[f], cs, ent_instances);
                for (auto& inst : ent_instances) {
                    inst.px += offset_x;
                    inst.pz += offset_z;
                    all_instances.push_back(inst);
                }
            }

            panel_draws[di].first_instance = inst_start;
            panel_draws[di].instance_count = static_cast<uint32_t>(all_instances.size()) - inst_start;
        }

        // ImGui frame
        ImGuiGPU_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        // Transport controls as a compact top bar
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(-1, 0));
        ImGui::Begin("##transport", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoMove);
        if (ImGui::Button(grid.playing ? "Pause" : "Play")) grid.playing = !grid.playing;
        ImGui::SameLine();
        if (ImGui::Button("Reset")) { grid.current_frame = 0; grid.playing = false; }
        ImGui::SameLine();
        ImGui::Text("Frame %d/%d", grid.current_frame, grid.max_frames - 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(300);
        int scrub = grid.current_frame;
        if (ImGui::SliderInt("##scrub", &scrub, 0, grid.max_frames > 0 ? grid.max_frames - 1 : 0))
            grid.set_frame(scrub);
        ImGui::SameLine();
        if (ImGui::Button(grid.blind_mode ? "Reveal" : "Blind")) {
            if (grid.blind_mode && !grid.revealed) grid.reveal();
            else if (!grid.blind_mode) grid.enable_blind_mode();
        }
        ImGui::End();

        // Per-panel labels + verdict buttons at the bottom of each viewport
        int win_w, win_h;
        SDL_GetWindowSizeInPixels(window, &win_w, &win_h);
        float vp_w = static_cast<float>(win_w) / cols;
        float vp_h = static_cast<float>(win_h) / rows_count;

        for (size_t di = 0; di < display_order.size(); di++) {
            size_t idx = display_order[di];
            auto& panel = grid.panels[idx];
            int col = static_cast<int>(di) % cols;
            int row = static_cast<int>(di) / cols;

            const char* label = (panel.name_hidden && !grid.revealed)
                ? "???" : panel.capture.variant_name.c_str();

            // Label at top-left of viewport
            float lx = col * vp_w + 4;
            float ly = row * vp_h + 28; // below transport bar
            ImGui::SetNextWindowPos(ImVec2(lx, ly));
            ImGui::SetNextWindowBgAlpha(0.5f);
            char id[32]; std::snprintf(id, sizeof(id), "##lbl%zu", di);
            ImGui::Begin(id, nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoFocusOnAppearing);
            ImGui::TextColored({1, 1, 1, 1}, "%s", label);

            // Verdict buttons inline
            ImGui::SameLine(0, 16);
            bool g = panel.verdict == HumanEval::GOOD;
            bool w = panel.verdict == HumanEval::WRONG;
            bool s = panel.verdict == HumanEval::SKIP;
            if (g) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.1f,0.7f,0.1f,1));
            if (ImGui::SmallButton("GOOD")) panel.verdict = HumanEval::GOOD;
            if (g) ImGui::PopStyleColor();
            ImGui::SameLine();
            if (w) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f,0.1f,0.1f,1));
            if (ImGui::SmallButton("WRONG")) panel.verdict = HumanEval::WRONG;
            if (w) ImGui::PopStyleColor();
            ImGui::SameLine();
            if (s) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.4f,0.4f,0.4f,1));
            if (ImGui::SmallButton("SKIP")) panel.verdict = HumanEval::SKIP;
            if (s) ImGui::PopStyleColor();

            // Frame info
            int f = grid.current_frame;
            if (f >= 0 && f < static_cast<int>(panel.capture.frames.size())) {
                const auto& cf = panel.capture.frames[f];
                ImGui::SameLine(0, 16);
                ImGui::TextColored({0.6f,0.6f,0.6f,1}, "%zu entities",
                                   cf.entities.size());
            }
            ImGui::End();
        }

        ImGui::Render();

        // GPU render: combined mesh (rock surfaces) + instances (debris)
        GPUFrame frame = gpu_acquire_frame(renderer);
        if (frame.cmd) {
            // Upload combined surface mesh
            if (combined_mesh.index_count > 0) {
                gpu_upload_grid_mesh(renderer, combined_mesh);
            }

            // Upload entity instances
            uint32_t total_inst = static_cast<uint32_t>(all_instances.size());
            if (total_inst > 0) {
                gpu_upload_frame_data(renderer, frame, all_instances.data(), total_inst);
            }

            // 3D render pass
            gpu_resize(renderer, win_w, win_h);
            float aspect = (win_h > 0) ? static_cast<float>(win_w) / static_cast<float>(win_h) : 1.0f;

            SceneUniforms uniforms;
            uniforms.view_projection = camera.view_projection(aspect);
            uniforms.light_dir[0] = 0.3f;
            uniforms.light_dir[1] = 0.8f;
            uniforms.light_dir[2] = 0.5f;
            uniforms._pad = 0.0f;

            gpu_begin_3d_pass(renderer, frame, true);
            // Draw rock surface mesh (greedy-meshed, with AO + normals)
            if (combined_mesh.index_count > 0) {
                gpu_draw_static_mesh(renderer, frame, uniforms);
            }
            // Draw flying debris (instanced cubes — only for fragments in motion)
            if (total_inst > 0) {
                gpu_draw_instances(renderer, frame, uniforms, total_inst);
            }
            gpu_end_3d_pass(renderer, frame);

            ImGuiGPU_RenderDrawData(ImGui::GetDrawData(), frame.cmd, frame.swapchain_tex);
            gpu_submit_frame(renderer, frame);
        }
    }

    // Cleanup
    ImGuiGPU_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    gpu_shutdown(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    // Print final verdicts
    LOG_INFO("replay session complete:");
    for (const auto& p : grid.panels) {
        const char* verdict_str =
            p.verdict == HumanEval::GOOD ? "GOOD" :
            p.verdict == HumanEval::WRONG ? "WRONG" :
            p.verdict == HumanEval::SKIP ? "SKIP" : "UNREVIEWED";
        LOG_INFO("  {}: {}", p.capture.variant_name, verdict_str);
    }

    return 0;
    } // end if(false) — disabled replay viewer
    return 0;
}

// ══════════════════════════════════════════════════════════════
// ENTRY POINT
// ══════════════════════════════════════════════════════════════

int main(int argc, char** argv) {
    register_all_scenarios();
    RunConfig cfg = parse_args(argc, argv);

    if (cfg.replay_dir) return run_replay_stub(cfg);
    if (cfg.compare_mode) return run_compare(cfg);
    if (cfg.headless) return run_headless(cfg);
    return run_visual(cfg);
}
