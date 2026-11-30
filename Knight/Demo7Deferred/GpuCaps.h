#pragma once

// Limits of the current GPU, read from the driver. Call only after the window (and so the
// GL context) exists.
namespace GpuCaps
{
    // Uniform vec4 slots one fragment shader may use: GL_MAX_FRAGMENT_UNIFORM_VECTORS on
    // OpenGL ES (at least 224 on ES 3.0), GL_MAX_FRAGMENT_UNIFORM_COMPONENTS / 4 on desktop.
    // Setting the environment variable KNIGHT_MAX_FRAGMENT_UNIFORM_VECTORS lowers the value,
    // to try a small GPU's limit on a large one. Returns 0 if the platform cannot tell.
    int MaxFragmentUniformVectors();
}
