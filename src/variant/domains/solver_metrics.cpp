// Solver domain metrics -- collects bonds, fragments, constraint_rms, substep_us.
#include "variant/domains/solver_metrics.h"
#include <cmath>

float compute_bond_constraint_rms(const BondSystem& bonds) {
    if (bonds.count == 0) return 0.0f;
    double sum_sq = 0.0;
    uint32_t active = 0;
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        float f = bonds.force[b];
        sum_sq += static_cast<double>(f) * f;
        active++;
    }
    if (active == 0) return 0.0f;
    return static_cast<float>(std::sqrt(sum_sq / active));
}

float compute_constraint_violation_rms(const SolverState& state, const BondSystem& bonds) {
    if (bonds.count == 0) return 0.0f;
    double sum_sq = 0.0;
    uint32_t active = 0;
    for (uint32_t b = 0; b < bonds.count; b++) {
        if (bonds.broken[b]) continue;
        float dx = state.px[bonds.cell_a[b]] - state.px[bonds.cell_b[b]];
        float dy = state.py[bonds.cell_a[b]] - state.py[bonds.cell_b[b]];
        float dz = state.pz[bonds.cell_a[b]] - state.pz[bonds.cell_b[b]];
        float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        float C = dist - bonds.rest_distance[b];
        sum_sq += static_cast<double>(C) * C;
        active++;
    }
    if (active == 0) return 0.0f;
    return static_cast<float>(std::sqrt(sum_sq / active));
}

DomainMetrics collect_solver_metrics(const Simulation& sim, float total_ms,
                                     int num_frames, int num_substeps) {
    DomainMetrics m;
    m.bonds = sim.bonds.count;
    m.fragment_count = static_cast<uint32_t>(sim.entities.size());
    m.constraint_rms = compute_bond_constraint_rms(sim.bonds);
    float total_substeps = static_cast<float>(num_frames * num_substeps);
    if (total_substeps > 0.0f) {
        m.substep_us = (total_ms * 1000.0f) / total_substeps;
    }
    return m;
}
