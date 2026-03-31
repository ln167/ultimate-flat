#pragma once
// Solver domain metric pack -- collects solver-specific metrics during variant runs.
// See: docs/variant-framework-spec.md, Section 5 (C5 Metric Packs)

#include "variant/variant.h"
#include "mfd/simulation.h"

// Collect solver domain metrics from a completed simulation run.
DomainMetrics collect_solver_metrics(const Simulation& sim, float total_ms, int num_frames, int num_substeps);

// Compute constraint RMS from current bond state.
float compute_bond_constraint_rms(const BondSystem& bonds);

// Constraint violation RMS: sqrt(mean((|x_a - x_b| - d_0)^2)) for active bonds.
// Measures how well the solver satisfied constraints, independent of stiffness.
// Lower = better converged. All solvers on the same problem should be compared on this.
float compute_constraint_violation_rms(const SolverState& state, const BondSystem& bonds);
