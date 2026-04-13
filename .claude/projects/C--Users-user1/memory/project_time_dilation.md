---
name: project_time_dilation
description: Adaptive time dilation design — slow game time during physics overload instead of dropping frames. "The world groans under the great force."
type: project
---

Adaptive time dilation: when physics solver is overloaded (multiple explosions, massive fracture events), shrink dt instead of dropping frames. Game runs at constant 60fps but game-time slows. Player watches the explosion unfold in cinematic slow-motion.

**Why:** No player limitations. 10 dynamites on a cliff? Go ahead. The world slows down to process the destruction. Presented as atmosphere, not a bug.

**How to apply:** `sim.step(dt)` already takes variable dt. Measure solver time post-frame. If over budget, reduce dt for next frame. Optionally reduce num_substeps/num_iterations during dilation for extra headroom (nobody notices softer constraints in slow-mo). UI shows a time dilation indicator — clock graphic, screen effect, flavor text: "The world groans under the great force."

**Design intent:** Turn a technical constraint into a feature. The player caused something enormous — let them take it all in. Not a cooldown, not a limitation, not a frame drop. A moment.

**Graceful degradation cascade (prevents permanent slow-mo):**

If the player chains 50 dynamites and the physics is ALWAYS overloaded, permanent slow-mo is broken, not a feature. Track dilation debt (how long real-time has been dilated) and escalate through stages:

1. **Normal** — dt = 1/60, full accuracy
2. **Slow-mo (cinematic)** — shrink dt, full accuracy, clock UI appears. "The world groans under the great force." Max ~3 seconds real-time.
3. **Catch-up (softer)** — reduce num_iterations and cascade steps to let game-time recover. Player won't notice softer constraints during chaos.
4. **Hard shatter (emergency)** — if dilation debt exceeds threshold, skip remaining cascade, promote everything as fragments. "The rock shatters" — done. Instant resolution.

Each stage is a graceful degradation, not a cliff. The player never hits a wall — the game always responds, just with decreasing fidelity under extreme sustained load.
