#pragma once

// Measures how long each render pass takes, for comparing deferred and forward.
//
// While enabled, Begin/End drain the GPU (glFinish) around the pass, so the
// reading is exactly that pass's CPU submission plus GPU execution time.
// Asynchronous GL timer queries were tried first, but on Windows drivers the
// first query of a frame also absorbed unrelated GPU work (a 0.5 ms shadow pass
// read 3.3 ms). Draining costs some frame rate, so profiling can be toggled.
// On web, a 1-pixel read-back does the draining, since WebGL's finish() does not wait;
// readings there also include the browser's own command forwarding.
class GpuTimer
{
public:
    enum Phase { Shadow, Geometry, Lighting, Forward, PhaseCount };

    void SetEnabled(bool value) { enabled = value; }
    bool IsEnabled() const { return enabled; }

    void Begin(Phase phase);
    void End();

    // Call once per frame after all passes; phases not run this frame go inactive.
    void EndFrame();

    // Smoothed time of a phase in milliseconds.
    float Milliseconds(Phase phase) const { return smoothed[phase]; }
    bool IsActive(Phase phase) const { return active[phase]; }

private:
    bool enabled = true;
    int openPhase = -1;
    double startTime = 0.0;
    float smoothed[PhaseCount] = {};
    bool active[PhaseCount] = {};
    bool ranThisFrame[PhaseCount] = {};
};
