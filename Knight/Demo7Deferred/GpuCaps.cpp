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
    if (const char* forced = std::getenv("KNIGHT_MAX_FRAGMENT_UNIFORM_VECTORS"))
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
