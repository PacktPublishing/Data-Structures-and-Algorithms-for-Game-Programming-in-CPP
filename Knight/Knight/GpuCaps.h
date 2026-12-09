#pragma once

// Limits of the current GPU, read from the driver. Call only after the window (and so the
// GL context) exists.
namespace GpuCaps
{
    // Uniform vec4 slots one fragment shader may use: GL_MAX_FRAGMENT_UNIFORM_VECTORS on
    // OpenGL ES and WebGL 2 (at least 224 on ES 3.0), GL_MAX_FRAGMENT_UNIFORM_COMPONENTS / 4
    // on desktop. Setting the environment variable KNIGHT_MAX_FRAGMENT_UNIFORM_VECTORS lowers
    // the value, to try a small GPU's limit on a large one (not on web, which has no
    // environment). Returns 0 if the driver cannot tell.
    int MaxFragmentUniformVectors();

    // Largest width or height of a 2D texture: GL_MAX_TEXTURE_SIZE (at least 2048 on OpenGL ES
    // 3.0 and WebGL 2). Returns 0 if the driver cannot tell.
    int MaxTextureSize();
}
