#include "GpuTimer.h"

#include "raylib.h"
#include "rlgl.h"

#if defined(PLATFORM_ANDROID)
#include <GLES3/gl3.h>
static void WaitForGpu() { glFinish(); }
#elif !defined(PLATFORM_WEB)
// raylib already loads OpenGL through GLAD; this only declares its function pointers.
#include "external/glad.h"
static void WaitForGpu() { glFinish(); }
#else
static void WaitForGpu() {}
#endif

void GpuTimer::Begin(Phase phase)
{
    if (!enabled || openPhase >= 0) return;
    rlDrawRenderBatchActive();   // Submit queued raylib draws so they count toward the previous phase
    WaitForGpu();                // Start this phase with an idle GPU
    startTime = GetTime();
    openPhase = phase;
}

void GpuTimer::End()
{
    if (openPhase < 0) return;
    rlDrawRenderBatchActive();
    WaitForGpu();                // Wait until the GPU has executed everything this phase issued
    const float ms = (float)((GetTime() - startTime)*1000.0);
    // Exponential smoothing keeps the readout steady enough to read.
    smoothed[openPhase] = active[openPhase] ? smoothed[openPhase] + (ms - smoothed[openPhase])*0.05f : ms;
    active[openPhase] = true;
    ranThisFrame[openPhase] = true;
    openPhase = -1;
}

void GpuTimer::EndFrame()
{
    for (int phase = 0; phase < PhaseCount; ++phase)
    {
        if (!ranThisFrame[phase]) active[phase] = false;
        ranThisFrame[phase] = false;
    }
}
