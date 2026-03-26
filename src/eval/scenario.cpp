#include "eval/scenario.h"
#include <cstring>

// ── Name helpers ──

const char* scenario_category_name(ScenarioCategory cat) {
    switch (cat) {
        case ScenarioCategory::TOOL_MATERIAL: return "tool_material";
        case ScenarioCategory::RIGID_BODY:    return "rigid_body";
        case ScenarioCategory::END_TO_END:    return "end_to_end";
        case ScenarioCategory::REGRESSION:    return "regression";
    }
    return "unknown";
}

const char* runner_status_name(RunnerStatus s) {
    switch (s) {
        case RunnerStatus::COMPLETED:       return "completed";
        case RunnerStatus::ABORTED_NAN:     return "aborted_nan";
        case RunnerStatus::ABORTED_TIMEOUT: return "aborted_timeout";
        case RunnerStatus::ABORTED_BLOWUP:  return "aborted_blowup";
        case RunnerStatus::HEADLESS_ONLY:   return "headless_only";
    }
    return "unknown";
}

// ── Registry ──

static std::vector<ScenarioDef>& registry() {
    static std::vector<ScenarioDef> s_registry;
    return s_registry;
}

void register_scenario(const ScenarioDef& def) {
    registry().push_back(def);
}

const std::vector<ScenarioDef>& all_scenarios() {
    return registry();
}

const ScenarioDef* find_scenario(const char* id) {
    for (const auto& s : registry()) {
        if (std::strcmp(s.id, id) == 0) return &s;
    }
    return nullptr;
}

std::vector<const ScenarioDef*> find_by_category(ScenarioCategory cat) {
    std::vector<const ScenarioDef*> result;
    for (const auto& s : registry()) {
        if (s.category == cat) result.push_back(&s);
    }
    return result;
}

std::vector<const ScenarioDef*> find_by_tag(const char* tag) {
    std::vector<const ScenarioDef*> result;
    for (const auto& s : registry()) {
        for (const char* t : s.tags) {
            if (std::strcmp(t, tag) == 0) {
                result.push_back(&s);
                break;
            }
        }
    }
    return result;
}

// ── Stable hash (FNV-1a) ──

static uint32_t fnv1a(const void* data, size_t len, uint32_t hash = 2166136261u) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; i++) {
        hash ^= p[i];
        hash *= 16777619u;
    }
    return hash;
}

uint32_t compute_scenario_hash(const ScenarioDef& def) {
    uint32_t h = 2166136261u;
    h = fnv1a(def.id, std::strlen(def.id), h);
    h = fnv1a(&def.version, sizeof(def.version), h);
    h = fnv1a(&def.seed, sizeof(def.seed), h);
    h = fnv1a(&def.frames, sizeof(def.frames), h);
    h = fnv1a(&def.category, sizeof(def.category), h);
    return h;
}
