#include "DeferredRenderPass.h"
#include "LitDepthRenderPass.h"

#include "rlgl.h"

#include <algorithm>
#include <cmath>
#include <random>

bool DeferredRenderPass::Create(Scene* scene)
{
    return Create(scene, Display::Width(), Display::Height());
}

// Reads one of the glsl330 shaders. Desktop OpenGL 3.3 compiles it as written. OpenGL ES 3.0
// (Android) accepts the same code once the header asks for GLSL ES 3.00 at full precision:
// highp floats are needed to rebuild positions from depth and to read the 24-bit light masks
// exactly, and GLSL ES fragment shaders default samplers to lowp.
static std::string LoadShaderSource(const std::string& path)
{
    char* text = LoadFileText(path.c_str());
    if (text == nullptr) return {};
    std::string source(text);
    UnloadFileText(text);
    if (rlGetVersion() == RL_OPENGL_ES_30)
        source.replace(0, source.find('\n'),
            "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;");
    return source;
}

int DeferredRenderPass::LightCountForUniformVectors(int uniformVectors)
{
    if (uniformVectors <= 0) return MaxLightCount;
    const int fits = (uniformVectors - ReservedUniformVectors)/UniformVectorsPerLight;
    return std::clamp(fits, MinLightCount, MaxLightCount) & ~1;  // Even, so half can follow the camera
}

void DeferredRenderPass::SetLightCount(int count, int fallbackCount)
{
    lightCount = std::clamp(count, MinLightCount, MaxLightCount) & ~1;
    fallbackLightCount = std::clamp(fallbackCount, MinLightCount, MaxLightCount) & ~1;
}

// Builds the deferred lighting shader and the forward shader for lightCount point lights.
// LIGHT_COUNT is injected into the source, so C++ and GLSL can never disagree on the count.
bool DeferredRenderPass::LoadLightingShaders(const std::string& quadVertexSource,
    const std::string& geometryVertexSource, const std::string& lightingSource)
{
    UnloadLightingShaders();
    std::string deferredSource = lightingSource;
    deferredSource.insert(deferredSource.find('\n') + 1, TextFormat("#define LIGHT_COUNT %d\n", lightCount));
    std::string forwardSource = deferredSource;
    forwardSource.insert(forwardSource.find('\n') + 1, "#define FORWARD_PASS\n");
    lightingShader = LoadShaderFromMemory(quadVertexSource.c_str(), deferredSource.c_str());
    forwardShader = LoadShaderFromMemory(geometryVertexSource.c_str(), forwardSource.c_str());
    const auto valid = [](Shader shader) { return shader.id != 0 && shader.id != rlGetShaderIdDefault(); };
    return valid(lightingShader) && valid(forwardShader);
}

void DeferredRenderPass::UnloadLightingShaders()
{
    // UnloadShader leaves raylib's default shader alone, which a failed load returns.
    if (lightingShader.id != 0) UnloadShader(lightingShader);
    if (forwardShader.id != 0) UnloadShader(forwardShader);
    lightingShader = {};
    forwardShader = {};
}

bool DeferredRenderPass::Create(Scene* scene, int width, int height)
{
    pScene = scene;
    // Multiple render targets, texelFetch and integer bit operations need GL 3.3 or GLES 3.0.
    const int glVersion = rlGetVersion();
    if (glVersion != RL_OPENGL_33 && glVersion != RL_OPENGL_43 && glVersion != RL_OPENGL_ES_30)
    {
        TraceLog(LOG_ERROR, "DEFERRED: This sample requires OpenGL 3.3 or OpenGL ES 3.0");
        return false;
    }
    // Every platform uses the glsl330 sources (LoadShaderSource adapts them to GLSL ES).
    const std::string shaderPath = Knight::Instance->Config.ResourcesBasePath + "shaders/glsl330/";
    const std::string geometryVertexSource = LoadShaderSource(shaderPath + "def_geometry.vs");
    const std::string geometryFragmentSource = LoadShaderSource(shaderPath + "def_geometry.fs");
    const std::string quadVertexSource = LoadShaderSource(shaderPath + "def_lighting.vs");
    // def_lighting.fs builds both the deferred lighting pass and the forward comparison pass.
    const std::string lightingSource = LoadShaderSource(shaderPath + "def_lighting.fs");
    if (geometryVertexSource.empty() || geometryFragmentSource.empty() || quadVertexSource.empty() ||
        lightingSource.empty()) return false;
    geometryShader = LoadShaderFromMemory(geometryVertexSource.c_str(), geometryFragmentSource.c_str());
    if (geometryShader.id == 0 || geometryShader.id == rlGetShaderIdDefault()) return false;

    // Drivers often accept more uniforms than they report (the Adreno 650 reports 256 vectors
    // but links the 200-light shader, about 424), so the real test is whether the shaders
    // link. If they do not, drop to the fallback count (what the reported limit allows), and
    // from there by a quarter at a time.
    while (!LoadLightingShaders(quadVertexSource, geometryVertexSource, lightingSource))
    {
        if (lightCount <= MinLightCount) return false;
        const int fewer = lightCount > fallbackLightCount ? fallbackLightCount
                                                          : std::max(MinLightCount, (lightCount*3/4) & ~1);
        TraceLog(LOG_WARNING, "DEFERRED: Lighting shaders did not link with %d point lights, retrying with %d",
            lightCount, fewer);
        lightCount = fewer;
    }
    TraceLog(LOG_INFO, "DEFERRED: %d point lights (%d follow the camera)", lightCount, CameraLightCount());

    lightingShader.locs[SHADER_LOC_VECTOR_VIEW] = GetShaderLocation(lightingShader, "viewPosition");
    rlEnableShader(lightingShader.id);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gNormal"), &normalTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gAlbedo"), &albedoTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gDepth"), &depthTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "lightGrid"), &lightGridTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "shadowMap"), &ShadowTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "tileSize"), &TileSize, SHADER_UNIFORM_INT);
    rlDisableShader();
    // The forward comparison path samples the same shadow map unit.
    SetShaderValue(forwardShader, GetShaderLocation(forwardShader, "shadowMap"), &ShadowTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    // Both paths fade point lights out at the same radius the culling uses.
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "lightRadius"), &LightRadius, SHADER_UNIFORM_FLOAT);
    SetShaderValue(forwardShader, GetShaderLocation(forwardShader, "lightRadius"), &LightRadius, SHADER_UNIFORM_FLOAT);

    std::mt19937 random(7);
    std::uniform_real_distribution<float> phase(0.0f, 2.0f*PI);
    std::uniform_real_distribution<float> speed(0.25f, 0.85f);
    std::uniform_real_distribution<float> hue(0.0f, 360.0f);
    // Lights start anywhere on the floor and travel across it in straight lines.
    std::uniform_real_distribution<float> home(-LightAreaHalfExtent, LightAreaHalfExtent);
    std::uniform_real_distribution<float> travelSpeed(LightMinSpeed, LightMaxSpeed);
    for (int i = 0; i < lightCount; ++i)
    {
        homes[i] = { home(random), LightLowHeight, home(random) };
        if (i % 3 == 0)  // High flyers light the well roofs
            homes[i].y = LightHighMinHeight + (LightHighMaxHeight - LightHighMinHeight)*(phase(random)/(2.0f*PI));
        if (i >= lightCount - CameraLightCount())
        {
            // Camera fireflies start anywhere inside their smaller area (relative to its centre).
            homes[i].x *= CameraLightHalfExtent/LightAreaHalfExtent;
            homes[i].z *= CameraLightHalfExtent/LightAreaHalfExtent;
        }
        const float heading = phase(random);
        velocities[i] = Vector2Scale(Vector2{ cosf(heading), sinf(heading) }, travelSpeed(random));
        phases[i] = { phase(random), phase(random), phase(random) };
        speeds[i] = { speed(random), speed(random), speed(random) };
        const Color color = ColorFromHSV(hue(random), 0.85f, 1.0f);
        colors[i] = { color.r/255.0f, color.g/255.0f, color.b/255.0f };
    }
    Hints.pOverrideShader = &geometryShader;
    Image marker = GenImageGradientRadial(32, 32, 0.35f, WHITE, Color{ 255, 255, 255, 0 });
    markerTexture = LoadTextureFromImage(marker);
    UnloadImage(marker);
    SetTextureFilter(markerTexture, TEXTURE_FILTER_BILINEAR);
    return CreateGBuffer(width, height);
}

void DeferredRenderPass::Release()
{
    ReleaseGBuffer();
    if (markerTexture.id != 0) UnloadTexture(markerTexture);
    markerTexture = {};
    if (forwardShader.id != 0) UnloadShader(forwardShader);
    forwardShader = {};
    if (geometryShader.id != 0) UnloadShader(geometryShader);
    if (lightingShader.id != 0) UnloadShader(lightingShader);
    geometryShader = { 0 };
    lightingShader = { 0 };
}

void DeferredRenderPass::Resize(int width, int height)
{
    if (width <= 0 || height <= 0 || (width == gBuffer.width && height == gBuffer.height)) return;
    ReleaseGBuffer();
    if (!CreateGBuffer(width, height)) TraceLog(LOG_ERROR, "DEFERRED: Failed to resize the G-buffer");
}

void DeferredRenderPass::BeginScene(SceneCamera* overrideCamera)
{
    pActiveCamera = overrideCamera != nullptr ? overrideCamera : pScene->GetMainCameraActor();
    pScene->_CurrentRenderPass = this;
    pScene->ClearRenderQueue();
    BuildRenderQueue(pScene->SceneRoot);
}

void DeferredRenderPass::Render()
{
    if (gBuffer.framebufferId == 0 || pActiveCamera == nullptr) return;
    if (mode == Forward)
    {
        if (gpuTimer != nullptr) gpuTimer->Begin(GpuTimer::Forward);
        ClearBackground(Color{ 13, 15, 20, 255 });
        UploadLights(forwardShader);
        UploadSun(forwardShader);
        BindShadowMap();
        Hints.pOverrideShader = &forwardShader;
        DrawGeometry();
        Hints.pOverrideShader = &geometryShader;
        UnbindShadowMap();
        DrawLightMarkers();
        if (gpuTimer != nullptr) gpuTimer->End();
        return;
    }

    // Inside BeginMode3D: remember the camera matrices the G-buffer is rendered with, so the
    // lighting pass can turn depth back into world positions and project lights into tiles.
    viewProj = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());

    if (gpuTimer != nullptr) gpuTimer->Begin(GpuTimer::Geometry);
    rlDrawRenderBatchActive();
    rlEnableFramebuffer(gBuffer.framebufferId);
    rlActiveDrawBuffers(2);
    rlClearColor(0, 0, 0, 0);
    rlClearScreenBuffers();
    rlDisableColorBlend();
    rlEnableShader(geometryShader.id);
    DrawGeometry();
    rlDrawRenderBatchActive();
    rlDisableShader();
    rlEnableColorBlend();
    rlDisableFramebuffer();
    if (gpuTimer != nullptr) gpuTimer->End();

    if (gpuTimer != nullptr) gpuTimer->Begin(GpuTimer::Lighting);
    rlClearScreenBuffers();
    DrawLightingPass();
    if (mode == Shaded) DrawLightMarkers();
    if (gpuTimer != nullptr) gpuTimer->End();
}

void DeferredRenderPass::EndScene()
{
    pActiveCamera = nullptr;
    pScene->_CurrentRenderPass = nullptr;
}

// A model is normal mapped when it has a normal map texture and tangents to build the TBN basis from.
static bool HasNormalMap(Component* component)
{
    ModelComponent* modelComponent = dynamic_cast<ModelComponent*>(component);
    if (modelComponent == nullptr) return false;
    const Model* model = modelComponent->GetModel();
    if (model->meshCount == 0 || model->meshes[0].tangents == nullptr) return false;
    for (int i = 0; i < model->materialCount; ++i)
        if (model->materials[i].maps[MATERIAL_MAP_NORMAL].texture.id != 0) return true;
    return false;
}

void DeferredRenderPass::DrawGeometry()
{
    // Hints.pOverrideShader is the G-buffer shader, or the forward shader in forward mode.
    const Shader& shader = *Hints.pOverrideShader;
    const int useNormalMapLoc = GetShaderLocation(shader, "useNormalMap");
    for (const auto& entry : pScene->_RenderQueue.Geometry)
    {
        // Models are drawn immediately (not batched), so a per-model uniform is safe here.
        const int useNormalMap = normalMapping && HasNormalMap(entry.pComponent) ? 1 : 0;
        SetShaderValue(shader, useNormalMapLoc, &useNormalMap, SHADER_UNIFORM_INT);
        entry.pComponent->Draw(&Hints);
    }
}

const char* DeferredRenderPass::ModeName() const
{
    switch (mode)
    {
    case Position: return "POSITION BUFFER";
    case Normal: return "NORMAL BUFFER";
    case Albedo: return "ALBEDO BUFFER";
    case Forward: return "FORWARD LIGHTING";
    case ShadowOnly: return "SUN SHADOW (PCF) VISIBILITY";
    case LightHeatmap: return TextFormat("POINT LIGHTS EVALUATED PER PIXEL (blue 0 .. red %d)", lightCount);
    default: return "DEFERRED LIGHTING";
    }
}

bool DeferredRenderPass::CreateGBuffer(int width, int height)
{
    if (width <= 0 || height <= 0) return false;
    gBuffer.width = width;
    gBuffer.height = height;
    gBuffer.framebufferId = rlLoadFramebuffer();
    if (gBuffer.framebufferId == 0) return false;

    rlEnableFramebuffer(gBuffer.framebufferId);
    // 12 bytes per pixel: packed normal (RGBA8, see PackNormal in def_geometry.fs), albedo and depth.
    // No position target: the lighting pass rebuilds world positions from the depth texture.
    gBuffer.normalTextureId = rlLoadTexture(nullptr, width, height, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    gBuffer.albedoTextureId = rlLoadTexture(nullptr, width, height, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    gBuffer.depthTextureId = rlLoadTextureDepth(width, height, false);
    rlActiveDrawBuffers(2);
    rlFramebufferAttach(gBuffer.framebufferId, gBuffer.normalTextureId, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(gBuffer.framebufferId, gBuffer.albedoTextureId, RL_ATTACHMENT_COLOR_CHANNEL1, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(gBuffer.framebufferId, gBuffer.depthTextureId, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);

    const bool complete = rlFramebufferComplete(gBuffer.framebufferId);
    if (!complete)
    {
        TraceLog(LOG_ERROR, "DEFERRED: G-buffer framebuffer is incomplete");
        ReleaseGBuffer();
        return false;
    }

    // Light grid: a light bitmask per screen tile, rebuilt every frame.
    tilesX = (width + TileSize - 1)/TileSize;
    tilesY = (height + TileSize - 1)/TileSize;
    lightBits.assign((size_t)tilesX*tilesY*MaskChannels(), 0u);
    lightGrid.assign((size_t)tilesX*MaskTexelsPerTile()*tilesY*4, 0.0f);
    Image gridImage = { lightGrid.data(), tilesX*MaskTexelsPerTile(), tilesY, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32 };
    lightGridTexture = LoadTextureFromImage(gridImage);  // Copies the data; the vector stays ours
    SetTextureFilter(lightGridTexture, TEXTURE_FILTER_POINT);
    return lightGridTexture.id != 0;
}

void DeferredRenderPass::ReleaseGBuffer()
{
    // rlUnloadFramebuffer also deletes the attached depth texture.
    if (gBuffer.framebufferId != 0) rlUnloadFramebuffer(gBuffer.framebufferId);
    if (gBuffer.normalTextureId != 0) rlUnloadTexture(gBuffer.normalTextureId);
    if (gBuffer.albedoTextureId != 0) rlUnloadTexture(gBuffer.albedoTextureId);
    gBuffer = {};
    if (lightGridTexture.id != 0) UnloadTexture(lightGridTexture);
    lightGridTexture = {};
}

// CPU side of tiled light culling. Each point light's bounding box (center +/- radius)
// is projected to the screen; the light is added to every tile its screen rectangle
// touches. This is conservative: a tile may get a light whose sphere is in front of or
// behind the surfaces it shows, and the shader's distance test then skips it cheaply.
void DeferredRenderPass::BuildLightGrid()
{
    const int tileCount = tilesX*tilesY;
    if (tileCount == 0) return;
    std::fill(lightBits.begin(), lightBits.end(), 0u);

    const Matrix& m = viewProj;
    const float width = (float)gBuffer.width;
    const float height = (float)gBuffer.height;
    long long totalEntries = 0;

    // View frustum planes (left, right, bottom, top, near) from the view-projection rows
    // (Gribb-Hartmann). raylib matrices are column-major: row r is (m[r], m[r+4], m[r+8], m[r+12]).
    const Vector4 rows[4] = {
        { m.m0, m.m4, m.m8, m.m12 }, { m.m1, m.m5, m.m9, m.m13 },
        { m.m2, m.m6, m.m10, m.m14 }, { m.m3, m.m7, m.m11, m.m15 }
    };
    Vector4 planes[5] = {
        Vector4Add(rows[3], rows[0]), Vector4Subtract(rows[3], rows[0]),
        Vector4Add(rows[3], rows[1]), Vector4Subtract(rows[3], rows[1]),
        Vector4Add(rows[3], rows[2])
    };
    for (Vector4& plane : planes)
        plane = Vector4Scale(plane, 1.0f/Vector3Length(Vector3{ plane.x, plane.y, plane.z }));

    for (int i = 0; i < lightCount; ++i)
    {
        // Skip lights whose sphere is fully outside the view frustum.
        bool visible = true;
        for (const Vector4& plane : planes)
        {
            const float distance = plane.x*positions[i].x + plane.y*positions[i].y + plane.z*positions[i].z + plane.w;
            if (distance < -LightRadius) { visible = false; break; }
        }
        if (!visible) continue;

        float minX = 1.0f, minY = 1.0f, maxX = -1.0f, maxY = -1.0f;
        int cornersBehind = 0;
        for (int corner = 0; corner < 8; ++corner)
        {
            const Vector3 p = {
                positions[i].x + ((corner & 1) ? LightRadius : -LightRadius),
                positions[i].y + ((corner & 2) ? LightRadius : -LightRadius),
                positions[i].z + ((corner & 4) ? LightRadius : -LightRadius)
            };
            // Clip space (raylib matrices are column-major: m0, m4, m8, m12 is the first row)
            const float x = m.m0*p.x + m.m4*p.y + m.m8*p.z + m.m12;
            const float y = m.m1*p.x + m.m5*p.y + m.m9*p.z + m.m13;
            const float w = m.m3*p.x + m.m7*p.y + m.m11*p.z + m.m15;
            if (w <= 0.001f) { ++cornersBehind; continue; }
            minX = fminf(minX, x/w); maxX = fmaxf(maxX, x/w);
            minY = fminf(minY, y/w); maxY = fmaxf(maxY, y/w);
        }
        // A visible light whose box reaches behind the camera is right next to it: its
        // projection is unbounded, so conservatively cover the whole screen.
        if (cornersBehind > 0) { minX = minY = -1.0f; maxX = maxY = 1.0f; }
        if (maxX < -1.0f || minX > 1.0f || maxY < -1.0f || minY > 1.0f) continue;  // Off screen

        // NDC to tiles. Rows count from the bottom, matching the lighting pass texture coordinates.
        const int tx0 = std::clamp((int)((Clamp(minX, -1.0f, 1.0f)*0.5f + 0.5f)*width)/TileSize, 0, tilesX - 1);
        const int tx1 = std::clamp((int)((Clamp(maxX, -1.0f, 1.0f)*0.5f + 0.5f)*width)/TileSize, 0, tilesX - 1);
        const int ty0 = std::clamp((int)((Clamp(minY, -1.0f, 1.0f)*0.5f + 0.5f)*height)/TileSize, 0, tilesY - 1);
        const int ty1 = std::clamp((int)((Clamp(maxY, -1.0f, 1.0f)*0.5f + 0.5f)*height)/TileSize, 0, tilesY - 1);
        const int word = i/LightBitsPerChannel;
        const unsigned int bit = 1u << (i % LightBitsPerChannel);
        for (int ty = ty0; ty <= ty1; ++ty)
            for (int tx = tx0; tx <= tx1; ++tx)
                lightBits[(size_t)(ty*tilesX + tx)*MaskChannels() + word] |= bit;
        totalEntries += (long long)(tx1 - tx0 + 1)*(ty1 - ty0 + 1);
    }
    averageLightsPerTile = (float)totalEntries/(float)tileCount;

    // Each 24-bit word goes into one float channel as an exact integer value.
    const int texelsPerRow = tilesX*MaskTexelsPerTile();
    for (int ty = 0; ty < tilesY; ++ty)
        for (int tx = 0; tx < tilesX; ++tx)
            for (int word = 0; word < MaskChannels(); ++word)
            {
                const size_t texel = (size_t)ty*texelsPerRow + (size_t)tx*MaskTexelsPerTile() + word/4;
                lightGrid[texel*4 + word % 4] = (float)lightBits[(size_t)(ty*tilesX + tx)*MaskChannels() + word];
            }
    UpdateTexture(lightGridTexture, lightGrid.data());
}

void DeferredRenderPass::DrawLightingPass()
{
    const bool pointLights = mode == Shaded || mode == LightHeatmap;
    if (pointLights)
    {
        UploadLights(lightingShader);
        if (lightCulling) BuildLightGrid();
    }
    if (mode == Shaded || mode == ShadowOnly) UploadSun(lightingShader);
    const int view = mode;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "displayMode"), &view, SHADER_UNIFORM_INT);

    // Depth -> world position, and which light-grid row each pixel reads.
    SetShaderValueMatrix(lightingShader, GetShaderLocation(lightingShader, "invViewProj"), MatrixInvert(viewProj));
    const Vector2 gBufferSize = { (float)gBuffer.width, (float)gBuffer.height };
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gBufferSize"), &gBufferSize, SHADER_UNIFORM_VEC2);
    const int useLightGrid = lightCulling ? 1 : 0;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "useLightGrid"), &useLightGrid, SHADER_UNIFORM_INT);

    const int writeDepth = mode == Shaded && showMarkers;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "writeDepth"), &writeDepth, SHADER_UNIFORM_INT);
    if (!writeDepth)
    {
        rlDisableDepthTest();
        rlDisableDepthMask();
    }
    rlDisableColorBlend();
    rlEnableShader(lightingShader.id);
    rlActiveTextureSlot(normalTextureUnit);
    rlEnableTexture(gBuffer.normalTextureId);
    rlActiveTextureSlot(albedoTextureUnit);
    rlEnableTexture(gBuffer.albedoTextureId);
    rlActiveTextureSlot(depthTextureUnit);
    rlEnableTexture(gBuffer.depthTextureId);
    rlActiveTextureSlot(lightGridTextureUnit);
    rlEnableTexture(lightGridTexture.id);
    BindShadowMap();
    rlLoadDrawQuad();
    UnbindShadowMap();
    for (int unit : { lightGridTextureUnit, depthTextureUnit, albedoTextureUnit, normalTextureUnit })
    {
        rlActiveTextureSlot(unit);
        rlDisableTexture();
    }
    rlActiveTextureSlot(0);
    rlDisableShader();
    rlEnableColorBlend();
    rlEnableDepthMask();
    rlEnableDepthTest();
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

void DeferredRenderPass::UploadLights(Shader shader)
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

    for (int i = 0; i < lightCount; ++i)
    {
        // Firefly flight: straight-line travel that bounces off the edges of its area, a quick
        // sideways flutter, and a bob up and down.
        const bool followsCamera = i >= lightCount - CameraLightCount();
        const float halfExtent = followsCamera ? CameraLightHalfExtent : LightAreaHalfExtent;
        const Vector2 centre = followsCamera ? swarmCentre : Vector2{ 0.0f, 0.0f };
        const float flutterX = LightFlutter*std::sin(phases[i].x + time*speeds[i].x*LightFlutterRate);
        const float flutterZ = LightFlutter*std::sin(phases[i].z + time*speeds[i].z*LightFlutterRate);
        positions[i] = {
            centre.x + BounceInRange(homes[i].x + velocities[i].x*time, halfExtent) + flutterX,
            homes[i].y + 0.95f*std::sin(phases[i].y + time*speeds[i].y*LightBobRate),
            centre.y + BounceInRange(homes[i].z + velocities[i].y*time, halfExtent) + flutterZ
        };
    }
    const Vector3 camera = pActiveCamera->GetPosition();
    SetShaderValue(shader, GetShaderLocation(shader, "viewPosition"), &camera, SHADER_UNIFORM_VEC3);
    SetShaderValueV(shader, GetShaderLocation(shader, "lightPositions[0]"), positions, SHADER_UNIFORM_VEC3, lightCount);
    SetShaderValueV(shader, GetShaderLocation(shader, "lightColors[0]"), colors, SHADER_UNIFORM_VEC3, lightCount);
}

void DeferredRenderPass::UploadSun(Shader shader)
{
    const LightData& sun = pScene->Lights[SunLightIndex];
    const int sunEnabled = sun.enabled ? 1 : 0;
    const int shadowEnabled = sun.enabled && shadowSource != nullptr ? 1 : 0;
    const Vector3 direction = Vector3Normalize(Vector3Subtract(sun.target, sun.position));
    const Vector3 color = { sun.color.r/255.0f, sun.color.g/255.0f, sun.color.b/255.0f };
    SetShaderValue(shader, GetShaderLocation(shader, "sunEnabled"), &sunEnabled, SHADER_UNIFORM_INT);
    SetShaderValue(shader, GetShaderLocation(shader, "shadowEnabled"), &shadowEnabled, SHADER_UNIFORM_INT);
    SetShaderValue(shader, GetShaderLocation(shader, "sunDirection"), &direction, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, GetShaderLocation(shader, "sunColor"), &color, SHADER_UNIFORM_VEC3);
    if (shadowSource == nullptr) return;
    SetShaderValueMatrix(shader, GetShaderLocation(shader, "lightVP"), shadowSource->LightViewProj[SunLightIndex]);
    SetShaderValue(shader, GetShaderLocation(shader, "shadowMapResolution"), &shadowSource->shadowMapResolution, SHADER_UNIFORM_INT);

    // Derive the bias from the shadow map's real texel size and depth range, so it stays
    // right when the shadow area or clip planes change. An orthographic depth buffer is
    // linear: one world unit along the light is 1/(far - near) depth units.
    const float texelWorld = shadowSource->ShadowExtent/(float)shadowSource->shadowMapResolution;
    const bool customClip = shadowSource->ShadowFar > shadowSource->ShadowNear && shadowSource->ShadowNear > 0.0f;
    const float depthRange = customClip ? shadowSource->ShadowFar - shadowSource->ShadowNear
                                        : (float)(rlGetCullDistanceFar() - rlGetCullDistanceNear());
    const float normalOffset = 1.5f*texelWorld;
    const Vector2 depthBias = { 1.0f*texelWorld/depthRange, 4.0f*texelWorld/depthRange };
    SetShaderValue(shader, GetShaderLocation(shader, "shadowNormalOffset"), &normalOffset, SHADER_UNIFORM_FLOAT);
    SetShaderValue(shader, GetShaderLocation(shader, "shadowDepthBias"), &depthBias, SHADER_UNIFORM_VEC2);
}

void DeferredRenderPass::BindShadowMap()
{
    if (shadowSource == nullptr) return;
    rlActiveTextureSlot(ShadowTextureUnit);
    rlEnableTexture(shadowSource->ShadowMaps[SunLightIndex].depth.id);
    rlActiveTextureSlot(0);
}

void DeferredRenderPass::UnbindShadowMap()
{
    if (shadowSource == nullptr) return;
    rlActiveTextureSlot(ShadowTextureUnit);
    rlDisableTexture();
    rlActiveTextureSlot(0);
}

void DeferredRenderPass::DrawLightMarkers()
{
    if (!showMarkers || markerTexture.id == 0) return;

    const Camera3D camera = *pActiveCamera->GetCamera3D();
    rlDisableDepthMask();
    BeginBlendMode(BLEND_ADDITIVE);
    for (int i = 0; i < lightCount; ++i)
    {
        const Vector3 color = colors[i];
        const Color tint = ColorFromNormalized(Vector4{ color.x, color.y, color.z, 0.9f });
        DrawBillboard(camera, markerTexture, positions[i], 0.28f, tint);
    }
    EndBlendMode();
    rlDrawRenderBatchActive();
    rlEnableDepthMask();
}
