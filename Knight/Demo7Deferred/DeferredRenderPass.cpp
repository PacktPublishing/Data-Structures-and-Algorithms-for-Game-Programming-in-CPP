#include "DeferredRenderPass.h"
#include "LitDepthRenderPass.h"

#include "rlgl.h"

#include <cmath>
#include <random>

bool DeferredRenderPass::Create(Scene* scene)
{
    return Create(scene, Display::Width(), Display::Height());
}

bool DeferredRenderPass::Create(Scene* scene, int width, int height)
{
    pScene = scene;
#if defined(PLATFORM_WEB) || defined(PLATFORM_ANDROID)
    TraceLog(LOG_ERROR, "DEFERRED: This sample requires OpenGL 3.3 multiple render targets");
    return false;
#else
    const std::string shaderPath = Knight::Instance->Config.ResourcesBasePath + KNIGHT_SHADER_DIRECTORY;
    geometryShader = LoadShader((shaderPath + "def_geometry.vs").c_str(), (shaderPath + "def_geometry.fs").c_str());
    lightingShader = LoadShader((shaderPath + "def_lighting.vs").c_str(), (shaderPath + "def_lighting.fs").c_str());
    char* source = LoadFileText((shaderPath + "def_lighting.fs").c_str());
    if (source == nullptr) return false;
    std::string forwardSource(source);
    UnloadFileText(source);
    forwardSource.insert(forwardSource.find('\n') + 1, "#define FORWARD_PASS\n");
    char* vertexSource = LoadFileText((shaderPath + "def_geometry.vs").c_str());
    if (vertexSource == nullptr) return false;
    forwardShader = LoadShaderFromMemory(vertexSource, forwardSource.c_str());
    UnloadFileText(vertexSource);
    const auto valid = [](Shader shader) { return shader.id != 0 && shader.id != rlGetShaderIdDefault(); };
    if (!valid(geometryShader) || !valid(lightingShader) || !valid(forwardShader)) return false;

    lightingShader.locs[SHADER_LOC_VECTOR_VIEW] = GetShaderLocation(lightingShader, "viewPosition");
    rlEnableShader(lightingShader.id);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gPosition"), &positionTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gNormal"), &normalTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gAlbedo"), &albedoTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    const int depthUnit = 3;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gDepth"), &depthUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "shadowMap"), &ShadowTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    rlDisableShader();
    // The forward comparison path samples the same shadow map unit.
    SetShaderValue(forwardShader, GetShaderLocation(forwardShader, "shadowMap"), &ShadowTextureUnit, SHADER_UNIFORM_SAMPLER2D);

    std::mt19937 random(7);
    std::uniform_real_distribution<float> phase(0.0f, 2.0f*PI);
    std::uniform_real_distribution<float> speed(0.25f, 0.85f);
    std::uniform_real_distribution<float> hue(0.0f, 360.0f);
    for (int i = 0; i < LightCount; ++i)
    {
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
#endif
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
        ClearBackground(Color{ 13, 15, 20, 255 });
        UploadLights(forwardShader);
        UploadSun(forwardShader);
        BindShadowMap();
        Hints.pOverrideShader = &forwardShader;
        DrawGeometry();
        Hints.pOverrideShader = &geometryShader;
        UnbindShadowMap();
        DrawLightMarkers();
        return;
    }

    rlDrawRenderBatchActive();
    rlEnableFramebuffer(gBuffer.framebufferId);
    rlActiveDrawBuffers(3);
    rlClearColor(0, 0, 0, 0);
    rlClearScreenBuffers();
    rlDisableColorBlend();
    rlEnableShader(geometryShader.id);
    DrawGeometry();
    rlDrawRenderBatchActive();
    rlDisableShader();
    rlEnableColorBlend();
    rlDisableFramebuffer();

    rlClearScreenBuffers();
    DrawLightingPass();
    if (mode == Shaded) DrawLightMarkers();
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
    // RGBA float formats are color-renderable on every desktop GL 3.3+/macOS driver (RGB float is not guaranteed).
    // Positions use 32-bit floats: half floats lose ~4 mm at 8 units, which shows up as shadow acne.
    gBuffer.positionTextureId = rlLoadTexture(nullptr, width, height, RL_PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1);
    gBuffer.normalTextureId = rlLoadTexture(nullptr, width, height, RL_PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, 1);
    gBuffer.albedoTextureId = rlLoadTexture(nullptr, width, height, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    gBuffer.depthTextureId = rlLoadTextureDepth(width, height, false);
    rlActiveDrawBuffers(3);
    rlFramebufferAttach(gBuffer.framebufferId, gBuffer.positionTextureId, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(gBuffer.framebufferId, gBuffer.normalTextureId, RL_ATTACHMENT_COLOR_CHANNEL1, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(gBuffer.framebufferId, gBuffer.albedoTextureId, RL_ATTACHMENT_COLOR_CHANNEL2, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(gBuffer.framebufferId, gBuffer.depthTextureId, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);

    const bool complete = rlFramebufferComplete(gBuffer.framebufferId);
    if (!complete)
    {
        TraceLog(LOG_ERROR, "DEFERRED: G-buffer framebuffer is incomplete");
        ReleaseGBuffer();
    }
    return complete;
}

void DeferredRenderPass::ReleaseGBuffer()
{
    if (gBuffer.framebufferId != 0) rlUnloadFramebuffer(gBuffer.framebufferId);
    if (gBuffer.positionTextureId != 0) rlUnloadTexture(gBuffer.positionTextureId);
    if (gBuffer.normalTextureId != 0) rlUnloadTexture(gBuffer.normalTextureId);
    if (gBuffer.albedoTextureId != 0) rlUnloadTexture(gBuffer.albedoTextureId);
    gBuffer = {};
}

void DeferredRenderPass::DrawLightingPass()
{
    if (mode == Shaded) UploadLights(lightingShader);
    if (mode == Shaded || mode == ShadowOnly) UploadSun(lightingShader);
    const int view = mode;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "displayMode"), &view, SHADER_UNIFORM_INT);

    const int writeDepth = mode == Shaded && showMarkers;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "writeDepth"), &writeDepth, SHADER_UNIFORM_INT);
    if (!writeDepth)
    {
        rlDisableDepthTest();
        rlDisableDepthMask();
    }
    rlDisableColorBlend();
    rlEnableShader(lightingShader.id);
    rlActiveTextureSlot(positionTextureUnit);
    rlEnableTexture(gBuffer.positionTextureId);
    rlActiveTextureSlot(normalTextureUnit);
    rlEnableTexture(gBuffer.normalTextureId);
    rlActiveTextureSlot(albedoTextureUnit);
    rlEnableTexture(gBuffer.albedoTextureId);
    rlActiveTextureSlot(3);
    rlEnableTexture(gBuffer.depthTextureId);
    BindShadowMap();
    rlLoadDrawQuad();
    UnbindShadowMap();
    for (int unit = 3; unit >= 0; --unit)
    {
        rlActiveTextureSlot(unit);
        rlDisableTexture();
    }
    rlDisableShader();
    rlEnableColorBlend();
    rlEnableDepthMask();
    rlEnableDepthTest();
}

void DeferredRenderPass::UploadLights(Shader shader)
{
    for (int i = 0; i < LightCount; ++i)
    {
        positions[i] = {
            6.0f*std::sin(phases[i].x + time*speeds[i].x),
            1.45f + 0.95f*std::sin(phases[i].y + time*speeds[i].y),
            6.0f*std::sin(phases[i].z + time*speeds[i].z)
        };
    }
    const Vector3 camera = pActiveCamera->GetPosition();
    SetShaderValue(shader, GetShaderLocation(shader, "viewPosition"), &camera, SHADER_UNIFORM_VEC3);
    SetShaderValueV(shader, GetShaderLocation(shader, "lightPositions[0]"), positions, SHADER_UNIFORM_VEC3, LightCount);
    SetShaderValueV(shader, GetShaderLocation(shader, "lightColors[0]"), colors, SHADER_UNIFORM_VEC3, LightCount);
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
    for (int i = 0; i < LightCount; ++i)
    {
        const Vector3 color = colors[i];
        const Color tint = ColorFromNormalized(Vector4{ color.x, color.y, color.z, 0.9f });
        DrawBillboard(camera, markerTexture, positions[i], 0.28f, tint);
    }
    EndBlendMode();
    rlDrawRenderBatchActive();
    rlEnableDepthMask();
}
