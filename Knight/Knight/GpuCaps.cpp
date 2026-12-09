#include "GpuCaps.h"

#include "raylib.h"

#include <algorithm>
#include <cstdlib>

#if defined(PLATFORM_ANDROID) || defined(PLATFORM_WEB)
#include <GLES3/gl3.h>
#else
// raylib already loads OpenGL through GLAD; this only declares its function pointers.
#include "external/glad.h"
#endif

int GpuCaps::MaxFragmentUniformVectors()
{
    int vectors = 0;
#if defined(PLATFORM_ANDROID) || defined(PLATFORM_WEB)
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS, &vectors);
#else
    // Core GL 3.3 counts single floats; four make one vec4 slot.
    int components = 0;
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS, &components);
    vectors = components/4;
#endif
    // Testing aid: pretend to be a GPU with a smaller limit.
    // getenv is only read here, so MSVC's "unsafe" warning (C4996) does not apply.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
    const char* forced = std::getenv("KNIGHT_MAX_FRAGMENT_UNIFORM_VECTORS");
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if (forced != nullptr)
    {
        const int limit = std::atoi(forced);
        if (limit > 0)
        {
            TraceLog(LOG_INFO, "GPU: KNIGHT_MAX_FRAGMENT_UNIFORM_VECTORS limits uniform vectors to %d (driver: %d)", limit, vectors);
            vectors = vectors > 0 ? std::min(vectors, limit) : limit;
        }
    }
    return vectors;
}

int GpuCaps::MaxTextureSize()
{
    int size = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
    return size;
}
