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
#include "imgui_impl_sdlrenderer3.h"
#include "render/sim_render.h"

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

    constexpr int WIN_W = 1280;
    constexpr int WIN_H = 800;

    SDL_Window* window = SDL_CreateWindow("MFD Eval Runner", WIN_W, WIN_H, SDL_WINDOW_RESIZABLE);
    if (!window) { LOG_ERROR("SDL_CreateWindow: {}", SDL_GetError()); return 1; }

    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) { LOG_ERROR("SDL_CreateRenderer: {}", SDL_GetError()); return 1; }

    // ImGui init
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();

    // Darken the style to match our aesthetic
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.0f;
    style.FrameRounding = 3.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.08f, 0.10f, 0.95f);

    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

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

    auto start_scenario = [&](int idx) {
        current_scenario_idx = idx;
        const ScenarioDef& def = *scenarios[idx];

        // Init simulation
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

        // Extract initial mesh
        extract_surface_mesh(grid_mesh, sim.grid);

        // Position camera to view the scene
        float ge = sim.config.cell_size * sim.config.grid_dim;
        cam.target = {ge * 0.5f, ge * 0.25f, ge * 0.5f};
        cam.dist = ge * 1.5f;
        cam.yaw = 0.8f;
        cam.pitch = 0.5f;

        run_frame = 0;
        sim_ms = 0;
        screenshot_taken = false;
        state = EvalState::RUN;
        LOG_INFO("visual: running {} ({})", def.name, def.id);
    };

    auto finish_run = [&]() {
        const ScenarioDef& def = *scenarios[current_scenario_idx];
        if (def.evaluate && ctx.status == RunnerStatus::COMPLETED)
            def.evaluate(ctx);

        current_record = build_record(def, ctx, warmup_ms, sim_ms);

        // Take screenshot
        std::string ss_name = std::string(def.id) + "_frame" + std::to_string(run_frame) + ".bmp";
        std::string ss_path = get_session_dir(session) + "/" + ss_name;
        if (capture_screenshot(renderer, ss_path.c_str())) {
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
            // Camera controls during RUN
            if (state == EvalState::RUN && !io.WantCaptureKeyboard) {
                if (ev.type == SDL_EVENT_KEY_DOWN) {
                    float rot = 0.08f;
                    if (ev.key.key == SDLK_LEFT)  cam.rotate(-rot, 0);
                    if (ev.key.key == SDLK_RIGHT) cam.rotate( rot, 0);
                    if (ev.key.key == SDLK_UP)    cam.rotate(0,  rot);
                    if (ev.key.key == SDLK_DOWN)  cam.rotate(0, -rot);
                }
                if (ev.type == SDL_EVENT_MOUSE_WHEEL) cam.zoom(-ev.wheel.y * 0.3f);
            }
        }

        // ImGui new frame
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        int win_w, win_h;
        SDL_GetWindowSize(window, &win_w, &win_h);

        switch (state) {

        // ════════════════════════════════════════════════════
        // MENU
        // ════════════════════════════════════════════════════
        case EvalState::MENU: {
            SDL_SetRenderDrawColor(renderer, 20, 20, 25, 255);
            SDL_RenderClear(renderer);

            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(win_w), static_cast<float>(win_h)));
            ImGui::Begin("MFD Evaluation Lab", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar);

            ImGui::TextColored(ImVec4(0.91f, 0.27f, 0.37f, 1.0f), "MFD EVALUATION LAB");
            ImGui::SameLine();
            ImGui::TextDisabled("(%d scenarios)", static_cast<int>(scenarios.size()));
            ImGui::Separator();

            // Previous session results for status display
            auto find_prev = [&](const char* id) -> const EvalRecord* {
                for (const auto& e : session.evaluations) {
                    if (e.scenario_id == id) return &e;
                }
                return nullptr;
            };

            for (int i = 0; i < static_cast<int>(scenarios.size()); i++) {
                const ScenarioDef& s = *scenarios[i];
                const EvalRecord* prev = find_prev(s.id);

                ImGui::PushID(i);

                // Status badge
                if (prev) {
                    if (prev->verdict == "pass")
                        ImGui::TextColored(ImVec4(0, 0.8f, 0.4f, 1), "[PASS]");
                    else if (prev->verdict == "fail")
                        ImGui::TextColored(ImVec4(1, 0.3f, 0.3f, 1), "[FAIL]");
                    else
                        ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.5f, 1), "[DONE]");
                } else {
                    ImGui::TextColored(ImVec4(0.4f, 0.6f, 1, 1), "[NEW] ");
                }
                ImGui::SameLine();

                // Clickable scenario name
                if (ImGui::Selectable(s.name, false)) {
                    start_scenario(i);
                }

                // Tooltip with description
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    ImGui::TextUnformatted(s.description);
                    ImGui::TextDisabled("Category: %s | %d frames", scenario_category_name(s.category), s.frames);
                    ImGui::EndTooltip();
                }

                ImGui::PopID();
            }

            ImGui::Separator();
            if (ImGui::Button("Run All")) {
                start_scenario(0);
            }
            ImGui::SameLine();
            if (session.evaluations.size() > 0 && ImGui::Button("View Summary")) {
                state = EvalState::SUMMARY;
            }
            ImGui::SameLine();
            if (ImGui::Button("Quit")) running = false;

            ImGui::End();
            break;
        }

        // ════════════════════════════════════════════════════
        // RUN — simulate + render
        // ════════════════════════════════════════════════════
        case EvalState::RUN: {
            const ScenarioDef& def = *scenarios[current_scenario_idx];

            if (run_frame < def.frames && ctx.status == RunnerStatus::COMPLETED) {
                if (def.tick) def.tick(ctx, run_frame);
                auto t0 = std::chrono::steady_clock::now();
                sim.step(1.0f / 60.0f);
                sim_ms += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
                ctx.current_frame = run_frame + 1;

                if (blocks::any_nan(ctx)) ctx.abort(RunnerStatus::ABORTED_NAN, "NaN");
                if (sim.entities.size() > 500) ctx.abort(RunnerStatus::ABORTED_BLOWUP, "Blowup");
                sim.events.clear();

                // Re-extract mesh if topology changed
                extract_surface_mesh(grid_mesh, sim.grid);
                run_frame++;
            } else {
                finish_run();
                break;
            }

            // Render sim
            render_sim_frame(renderer, cam, sim, grid_mesh, win_w, win_h);

            // HUD overlay
            ImGui::SetNextWindowPos(ImVec2(10, 10));
            ImGui::SetNextWindowSize(ImVec2(280, 0));
            ImGui::Begin("##hud", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_AlwaysAutoResize);
            ImGui::TextColored(ImVec4(0.91f, 0.27f, 0.37f, 1), "%s", def.name);
            ImGui::Text("Frame %d / %d", run_frame, def.frames);
            ImGui::ProgressBar(static_cast<float>(run_frame) / def.frames);
            ImGui::Text("Entities: %d  Bonds: %d", static_cast<int>(sim.entities.size()), sim.bonds.count);
            ImGui::End();
            break;
        }

        // ════════════════════════════════════════════════════
        // EVAL — frozen frame + verdict panel
        // ════════════════════════════════════════════════════
        case EvalState::EVAL: {
            const ScenarioDef& def = *scenarios[current_scenario_idx];

            // Left: render frozen sim
            render_sim_frame(renderer, cam, sim, grid_mesh, win_w, win_h);

            // Right panel: evaluation UI
            float panel_w = 380.0f;
            ImGui::SetNextWindowPos(ImVec2(static_cast<float>(win_w) - panel_w, 0));
            ImGui::SetNextWindowSize(ImVec2(panel_w, static_cast<float>(win_h)));
            ImGui::Begin("Evaluation", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoCollapse);

            // Scenario info
            ImGui::TextColored(ImVec4(0.91f, 0.27f, 0.37f, 1), "%s", def.name);
            ImGui::TextWrapped("%s", def.description);
            ImGui::Separator();

            // Eval prompt
            if (def.eval_prompt[0]) {
                ImGui::TextColored(ImVec4(0.6f, 0.6f, 0.8f, 1), "Look for:");
                ImGui::TextWrapped("%s", def.eval_prompt);
                ImGui::Separator();
            }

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

            if (ImGui::Button("Replay", ImVec2(-1, 25))) {
                start_scenario(current_scenario_idx);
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
            SDL_SetRenderDrawColor(renderer, 20, 20, 25, 255);
            SDL_RenderClear(renderer);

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

        // Render ImGui
        ImGui::Render();
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    }

    // Save session if any evaluations were recorded
    if (!session.evaluations.empty()) {
        write_session(session);
        LOG_INFO("session saved: {}/session.json", get_session_dir(session));
    }

    // Cleanup
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    return 0;
}

// ══════════════════════════════════════════════════════════════
// ENTRY POINT
// ══════════════════════════════════════════════════════════════

int main(int argc, char** argv) {
    register_all_scenarios();
    RunConfig cfg = parse_args(argc, argv);

    if (cfg.headless) return run_headless(cfg);
    return run_visual(cfg);
}
