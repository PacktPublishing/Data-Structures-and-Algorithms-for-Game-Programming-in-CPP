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
#include <GLES3/gl3.h>
// WebGL's finish() does not wait for the GPU in Chrome (it acts as a flush), but reading back a
// pixel must. Read from the default framebuffer: the bound one may have no color attachment (the
// shadow pass), and the GPU runs commands in order, so this still waits for all earlier work.
static void WaitForGpu()
{
    GLint readFramebuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    unsigned char pixel[4];
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)readFramebuffer);
}
#endif

void GpuTimer::Begin(int phase)
{
    if (!enabled || openPhase >= 0 || !IsValid(phase)) return;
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
    last[openPhase] = ms;
    // Exponential smoothing keeps the readout steady enough to read.
    smoothed[openPhase] = active[openPhase] ? smoothed[openPhase] + (ms - smoothed[openPhase])*0.05f : ms;
    active[openPhase] = true;
    ranThisFrame[openPhase] = true;
    openPhase = -1;
}

void GpuTimer::EndFrame()
{
    for (int phase = 0; phase < MaxPhases; ++phase)
    {
        if (!ranThisFrame[phase]) active[phase] = false;
        ranThisFrame[phase] = false;
    }
}
