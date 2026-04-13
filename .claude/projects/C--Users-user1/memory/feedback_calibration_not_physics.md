---
name: feedback_calibration_not_physics
description: "Different fracture counts between solvers is a calibration problem (tune G0), not 'different physics' — never dismiss a solver variant without testing recalibration first"
type: feedback
---

When solver variants produce different fracture counts (e.g., chebyshev breaks 25-50% more bonds than baseline), this is a calibration difference, not a fundamental incompatibility. G0 (fracture energy threshold) is a free parameter that was tuned for baseline's convergence behavior. Switching solvers means recalibrating G0.

**Why:** User correctly pointed out that if a solver breaks more bonds, you increase bond strength or G0 to compensate. The engineer was treating calibration differences as "different physics" and dismissing variants prematurely. This led to wrong conclusions about chebyshev and ABD being unusable.

**How to apply:** Before concluding a solver variant is "not production-viable" due to fracture differences, ALWAYS test whether recalibrating material parameters (G0, bond strength, dissolution threshold) can bring it in line with baseline. Sweep parameters, compare results, then judge. Never dismiss based on default-calibration differences alone.
