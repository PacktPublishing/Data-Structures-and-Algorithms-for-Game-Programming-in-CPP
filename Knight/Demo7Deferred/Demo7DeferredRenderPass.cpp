#include "Demo7DeferredRenderPass.h"
#include "GpuTimer.h"

#include "rlgl.h"

#include <cmath>
#include <random>

void Demo7DeferredRenderPass::SetFireflyCount(int count)
{
    count = std::max(2, count) & ~1;
    Lights.assign(count, DeferredPointLight{});
    fireflies.assign(count, Firefly{});

    std::mt19937 random(7);
    std::uniform_real_distribution<float> phase(0.0f, 2.0f*PI);
    std::uniform_real_distribution<float> speed(0.25f, 0.85f);
    std::uniform_real_distribution<float> hue(0.0f, 360.0f);
    // Lights start anywhere on the floor and travel across it in straight lines.
    std::uniform_real_distribution<float> home(-LightAreaHalfExtent, LightAreaHalfExtent);
    std::uniform_real_distribution<float> travelSpeed(LightMinSpeed, LightMaxSpeed);
    for (int i = 0; i < count; ++i)
    {
        Firefly& firefly = fireflies[i];
        firefly.home = { home(random), LightLowHeight, home(random) };
        if (i % 3 == 0)  // High flyers light the well roofs
            firefly.home.y = LightHighMinHeight + (LightHighMaxHeight - LightHighMinHeight)*(phase(random)/(2.0f*PI));
        if (i >= count - CameraLightCount())
        {
            // Camera fireflies start anywhere inside their smaller area (relative to its centre).
            firefly.home.x *= CameraLightHalfExtent/LightAreaHalfExtent;
            firefly.home.z *= CameraLightHalfExtent/LightAreaHalfExtent;
        }
        const float heading = phase(random);
        firefly.velocity = Vector2Scale(Vector2{ cosf(heading), sinf(heading) }, travelSpeed(random));
        firefly.phase = { phase(random), phase(random), phase(random) };
        firefly.speed = { speed(random), speed(random), speed(random) };
        const Color color = ColorFromHSV(hue(random), 0.85f, 1.0f);
        Lights[i].color = { color.r/255.0f, color.g/255.0f, color.b/255.0f };
    }
    ApplyLightSizes();
}

void Demo7DeferredRenderPass::SetVariedLightSizes(bool value)
{
    variedLightSizes = value;
    ApplyLightSizes();
}

// Radii come from their own random sequence, so turning varied sizes on or off leaves every
// light's color and flight path as it was.
void Demo7DeferredRenderPass::ApplyLightSizes()
{
    std::mt19937 random(11);
    std::uniform_real_distribution<float> radius(LightMinRadius, LightMaxRadius);
    for (DeferredPointLight& light : Lights)
        light.radius = variedLightSizes ? radius(random) : LightRadius;
}

void Demo7DeferredRenderPass::SetMode(Mode value)
{
    mode = value;
    if (value != Forward) SetView((View)value);  // The other modes share DeferredRenderPass's values
}

const char* Demo7DeferredRenderPass::ViewName() const
{
    if (mode != Forward) return DeferredRenderPass::ViewName();
    return IsForwardAvailable() ? "FORWARD LIGHTING" : "FORWARD LIGHTING UNAVAILABLE (shader failed to build)";
}

// The forward comparison shader: the same lighting code as the deferred pass, run per fragment
// while the geometry is drawn.
bool Demo7DeferredRenderPass::LoadExtraShaders()
{
    const std::string forwardSource = InsertAfterVersion(LightingFragmentSource(), "#define FORWARD_PASS\n");
    forwardShader = LoadShaderFromMemory(GeometryVertexSource().c_str(), forwardSource.c_str());
    if (forwardShader.id == 0 || forwardShader.id == rlGetShaderIdDefault())
    {
        forwardShader = {};  // UnloadShader must not touch raylib's default shader
        return false;
    }
    ConfigureLightingShader(forwardShader);
    return true;
}

void Demo7DeferredRenderPass::UnloadExtraShaders()
{
    if (forwardShader.id != 0) UnloadShader(forwardShader);
    forwardShader = {};
}

bool Demo7DeferredRenderPass::RenderAlternatePath()
{
    if (mode != Forward || !IsForwardAvailable()) return false;

    GpuTimer* timer = Timer();
    if (timer != nullptr) timer->Begin(forwardPhase);
    ClearBackground(Color{ 13, 15, 20, 255 });
    SetLightUniforms(forwardShader);
    UploadSun(forwardShader);
    BindShadowMap();
    BindLightData();
    DrawSceneWith(forwardShader);
    UnbindLightData();
    UnbindShadowMap();
    DrawLightMarkers();
    if (timer != nullptr) timer->End();
    return true;
}

// Folds an unbounded coordinate back into [-limit, limit] as if it bounced off both ends,
// so a light moving at constant speed travels back and forth across the floor.
static float BounceInRange(float value, float limit)
{
    const float period = 4.0f*limit;
    float t = fmodf(value + limit, period);
    if (t < 0.0f) t += period;
    return t < 2.0f*limit ? t - limit : 3.0f*limit - t;
}

void Demo7DeferredRenderPass::OnUpdateLights()
{
    // Centre of the camera fireflies' area: on the ground, a little past the camera target
    // in the direction the camera faces, kept far enough inside the floor that the area fits.
    const Camera3D* camera3D = pActiveCamera->GetCamera3D();
    Vector2 facing = { camera3D->target.x - camera3D->position.x, camera3D->target.z - camera3D->position.z };
    if (Vector2LengthSqr(facing) > 0.0001f) facing = Vector2Normalize(facing);
    const float centreLimit = LightAreaHalfExtent - CameraLightHalfExtent;
    const Vector2 swarmCentre = {
        Clamp(camera3D->target.x + facing.x*CameraLightAhead, -centreLimit, centreLimit),
        Clamp(camera3D->target.z + facing.y*CameraLightAhead, -centreLimit, centreLimit)
    };

    const int count = (int)std::min(Lights.size(), fireflies.size());
    for (int i = 0; i < count; ++i)
    {
        // Firefly flight: straight-line travel that bounces off the edges of its area, a quick
        // sideways flutter, and a bob up and down.
        const Firefly& firefly = fireflies[i];
        const bool followsCamera = i >= count - CameraLightCount();
        const float halfExtent = followsCamera ? CameraLightHalfExtent : LightAreaHalfExtent;
        const Vector2 centre = followsCamera ? swarmCentre : Vector2{ 0.0f, 0.0f };
        const float flutterX = LightFlutter*std::sin(firefly.phase.x + time*firefly.speed.x*LightFlutterRate);
        const float flutterZ = LightFlutter*std::sin(firefly.phase.z + time*firefly.speed.z*LightFlutterRate);
        Lights[i].position = {
            centre.x + BounceInRange(firefly.home.x + firefly.velocity.x*time, halfExtent) + flutterX,
            firefly.home.y + 0.95f*std::sin(firefly.phase.y + time*firefly.speed.y*LightBobRate),
            centre.y + BounceInRange(firefly.home.z + firefly.velocity.y*time, halfExtent) + flutterZ
        };
    }
}
