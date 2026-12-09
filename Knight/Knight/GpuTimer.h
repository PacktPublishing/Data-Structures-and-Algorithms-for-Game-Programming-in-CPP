#pragma once

// Measures how long each render pass (or any other block of GPU work) takes.
//
// Phases are small integer ids the caller picks, 0 to MaxPhases-1; a sample usually
// names them with its own enum, e.g. enum { ShadowPhase, LightingPhase }.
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
    static constexpr int MaxPhases = 16;

    void SetEnabled(bool value) { enabled = value; }
    bool IsEnabled() const { return enabled; }

    void Begin(int phase);
    void End();

    // Call once per frame after all passes; phases not run this frame go inactive.
    void EndFrame();

    // Smoothed time of a phase in milliseconds.
    float Milliseconds(int phase) const { return IsValid(phase) ? smoothed[phase] : 0.0f; }
    // Unsmoothed time of the phase's most recent run, for averaging over a fixed window.
    float LastMilliseconds(int phase) const { return IsValid(phase) ? last[phase] : 0.0f; }
    bool IsActive(int phase) const { return IsValid(phase) && active[phase]; }

private:
    static bool IsValid(int phase) { return phase >= 0 && phase < MaxPhases; }

    bool enabled = true;
    int openPhase = -1;
    double startTime = 0.0;
    float smoothed[MaxPhases] = {};
    float last[MaxPhases] = {};
    bool active[MaxPhases] = {};
    bool ranThisFrame[MaxPhases] = {};
};
