#include "DeferredRenderPass.h"
#include "Knight.h"
#include "LitDepthRenderPass.h"
#include "GpuCaps.h"
#include "GpuTimer.h"

#include "rlgl.h"

#include <algorithm>
#include <climits>
#include <cmath>

#if defined(PLATFORM_ANDROID) || defined(PLATFORM_WEB)
#include <GLES3/gl3.h>
#else
// raylib already loads OpenGL through GLAD; this only declares its function pointers.
#include "external/glad.h"
#endif

namespace
{
    // Texture units for the G-buffer inputs of the lighting pass.
    constexpr int NormalTextureUnit = 1;
    constexpr int AlbedoTextureUnit = 2;
    constexpr int DepthTextureUnit = 3;

    // Binds a texture to a unit for one scope and unbinds it at the end, leaving unit 0 active
    // both times, so an early return cannot leave a unit bound.
    class TextureUnitBinding
    {
    public:
        TextureUnitBinding(int unit, unsigned int textureId) : unit(unit)
        {
            rlActiveTextureSlot(unit);
            rlEnableTexture(textureId);
            rlActiveTextureSlot(0);
        }
        ~TextureUnitBinding()
        {
            rlActiveTextureSlot(unit);
            rlDisableTexture();
            rlActiveTextureSlot(0);
        }
        TextureUnitBinding(const TextureUnitBinding&) = delete;
        TextureUnitBinding& operator=(const TextureUnitBinding&) = delete;

    private:
        int unit;
    };

    unsigned int CurrentFramebuffer()
    {
        GLint framebuffer = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
        return (unsigned int)framebuffer;
    }

#if !defined(NDEBUG)
    // The GL state Render() promises to leave as it found it (see DeferredRenderPass.h).
    struct RenderStateSnapshot
    {
        GLint framebuffer = 0;
        GLint activeTexture = 0;
        GLboolean blend = GL_FALSE;
        GLboolean depthTest = GL_FALSE;
        GLboolean depthMask = GL_FALSE;
        GLint unitTextures[3] = {};   // ShadowTextureUnit, LightGridTextureUnit, LightDataTextureUnit

        static RenderStateSnapshot Take()
        {
            RenderStateSnapshot state;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &state.framebuffer);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &state.activeTexture);
            state.blend = glIsEnabled(GL_BLEND);
            state.depthTest = glIsEnabled(GL_DEPTH_TEST);
            glGetBooleanv(GL_DEPTH_WRITEMASK, &state.depthMask);
            const int units[3] = { DeferredRenderPass::ShadowTextureUnit, DeferredRenderPass::LightGridTextureUnit,
                                   DeferredRenderPass::LightDataTextureUnit };
            for (int i = 0; i < 3; ++i)
            {
                glActiveTexture(GL_TEXTURE0 + units[i]);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.unitTextures[i]);
            }
            glActiveTexture((GLenum)state.activeTexture);
            return state;
        }
    };

    // Logs the first difference between the state before and after Render(), once per run.
    void CheckRenderState(const RenderStateSnapshot& before, const RenderStateSnapshot& after)
    {
        static bool warned = false;
        if (warned) return;
        struct Field { const char* name; int before; int after; };
        const Field fields[] = {
            { "the bound framebuffer", before.framebuffer, after.framebuffer },
            // raylib leaves whichever unit it bound last active (2 after drawing a normal-mapped
            // model), so Render() promises unit 0 rather than the unit it found.
            { "the active texture unit", 0, after.activeTexture - GL_TEXTURE0 },
            { "blending", before.blend, after.blend },
            { "the depth test", before.depthTest, after.depthTest },
            { "depth writes", before.depthMask, after.depthMask },
            { "the shadow map texture unit", before.unitTextures[0], after.unitTextures[0] },
            { "the light grid texture unit", before.unitTextures[1], after.unitTextures[1] },
            { "the light data texture unit", before.unitTextures[2], after.unitTextures[2] },
        };
        for (const Field& field : fields)
        {
            if (field.before == field.after) continue;
            warned = true;
            TraceLog(LOG_WARNING, "DEFERRED: Render() changed %s from %d to %d and did not restore it",
                field.name, field.before, field.after);
            return;
        }
    }
#endif

    // A model is normal mapped when it has a normal map texture and tangents to build the TBN basis from.
    bool HasNormalMap(Component* component)
    {
        ModelComponent* modelComponent = dynamic_cast<ModelComponent*>(component);
        if (modelComponent == nullptr) return false;
        const Model* model = modelComponent->GetModel();
        if (model->meshCount == 0 || model->meshes[0].tangents == nullptr) return false;
        for (int i = 0; i < model->materialCount; ++i)
            if (model->materials[i].maps[MATERIAL_MAP_NORMAL].texture.id != 0) return true;
        return false;
    }

    bool IsValidShader(const Shader& shader)
    {
        return shader.id != 0 && shader.id != rlGetShaderIdDefault();
    }
}

bool DeferredRenderPass::Create(Scene* scene)
{
    return Create(scene, Display::Width(), Display::Height());
}

// Desktop OpenGL 3.3 compiles the glsl330 sources as written. OpenGL ES 3.0 (Android, WebGL 2)
// accepts the same code once the header asks for GLSL ES 3.00 at full precision: highp floats
// are needed to rebuild positions from depth and to read the 24-bit light masks exactly, and
// GLSL ES fragment shaders default samplers to lowp.
std::string DeferredRenderPass::LoadShaderSource(const std::string& fileName) const
{
    const std::string path = Knight::Instance->Config.ResourcesBasePath + "shaders/glsl330/" + fileName;
    char* text = LoadFileText(path.c_str());
    if (text == nullptr) return {};
    std::string source(text);
    UnloadFileText(text);
    if (rlGetVersion() == RL_OPENGL_ES_30)
        source.replace(0, source.find('\n'),
            "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;");
    return source;
}

std::string DeferredRenderPass::InsertAfterVersion(std::string source, const std::string& lines)
{
    source.insert(source.find('\n') + 1, lines);
    return source;
}

void DeferredRenderPass::ConfigureLightingShader(Shader& shader) const
{
    SetShaderValue(shader, GetShaderLocation(shader, "shadowMap"), &ShadowTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(shader, GetShaderLocation(shader, "lightData"), &LightDataTextureUnit, SHADER_UNIFORM_SAMPLER2D);
}

void DeferredRenderPass::SetSun(int sceneLightIndex, LitDepthRenderPass* depthPass)
{
    sunLightIndex = sceneLightIndex;
    shadowSource = depthPass;
}

void DeferredRenderPass::SetGpuTimer(GpuTimer* timer, int geometryTimerPhase, int lightingTimerPhase)
{
    gpuTimer = timer;
    geometryPhase = geometryTimerPhase;
    lightingPhase = lightingTimerPhase;
}

int DeferredRenderPass::MaxLights() const
{
    if (maxTextureSize <= 0 || tilesX*tilesY == 0) return 0;
    const long long maxTexels = (long long)TextureRowWidth*maxTextureSize;
    const long long byLightData = maxTexels/2;  // Two texels per light
    // Each tile's mask holds 4 channels of LightBitsPerChannel lights per texel.
    const long long byLightGrid = maxTexels/((long long)tilesX*tilesY)*4*LightBitsPerChannel;
    return (int)std::min<long long>(std::min(byLightData, byLightGrid), INT_MAX);
}

int DeferredRenderPass::LightCount() const
{
    const int maxLights = MaxLights();
    return maxLights > 0 ? std::min((int)Lights.size(), maxLights) : (int)Lights.size();
}

bool DeferredRenderPass::Create(Scene* scene, int width, int height)
{
    pScene = scene;
    // Multiple render targets, texelFetch and integer bit operations need GL 3.3 or GLES 3.0.
    const int glVersion = rlGetVersion();
    if (glVersion != RL_OPENGL_33 && glVersion != RL_OPENGL_43 && glVersion != RL_OPENGL_ES_30)
    {
        TraceLog(LOG_ERROR, "DEFERRED: Deferred rendering requires OpenGL 3.3 or OpenGL ES 3.0");
        return false;
    }

    // Every platform uses the glsl330 sources (LoadShaderSource adapts them to GLSL ES).
    geometryVertexSource = LoadShaderSource("def_geometry.vs");
    const std::string geometryFragmentSource = LoadShaderSource("def_geometry.fs");
    const std::string quadVertexSource = LoadShaderSource("def_lighting.vs");
    lightingFragmentSource = LoadShaderSource("def_lighting.fs");
    if (geometryVertexSource.empty() || geometryFragmentSource.empty() || quadVertexSource.empty() ||
        lightingFragmentSource.empty())
    {
        TraceLog(LOG_ERROR, "DEFERRED: Missing shaders/glsl330/def_geometry.vs/.fs or def_lighting.vs/.fs");
        return false;
    }
    // Only the texture row width is injected, so C++ and GLSL always agree on the texture
    // layout; the light count is a uniform.
    lightingFragmentSource = InsertAfterVersion(lightingFragmentSource,
        TextFormat("#define TEXTURE_ROW_SHIFT %d\n", TextureRowShift));
    geometryShader = LoadShaderFromMemory(geometryVertexSource.c_str(), geometryFragmentSource.c_str());
    lightingShader = LoadShaderFromMemory(quadVertexSource.c_str(), lightingFragmentSource.c_str());
    if (!IsValidShader(geometryShader) || !IsValidShader(lightingShader))
    {
        TraceLog(LOG_ERROR, "DEFERRED: The G-buffer or lighting shader failed to build");
        UnloadShaders();
        return false;
    }

    lightingShader.locs[SHADER_LOC_VECTOR_VIEW] = GetShaderLocation(lightingShader, "viewPosition");
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gNormal"), &NormalTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gAlbedo"), &AlbedoTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gDepth"), &DepthTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "lightGrid"), &LightGridTextureUnit, SHADER_UNIFORM_SAMPLER2D);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "tileSize"), &TileSize, SHADER_UNIFORM_INT);
    ConfigureLightingShader(lightingShader);
    Hints.pOverrideShader = &geometryShader;

    maxTextureSize = GpuCaps::MaxTextureSize();
    if (maxTextureSize <= 0) maxTextureSize = 2048;  // The OpenGL ES 3.0 / WebGL 2 minimum

    if (!LoadExtraShaders())
        TraceLog(LOG_WARNING, "DEFERRED: Extra shaders failed to build; the features that use them are off");

    Image marker = GenImageGradientRadial(32, 32, 0.35f, WHITE, Color{ 255, 255, 255, 0 });
    markerTexture = LoadTextureFromImage(marker);
    UnloadImage(marker);
    SetTextureFilter(markerTexture, TEXTURE_FILTER_BILINEAR);

    if (!CreateGBuffer(width, height)) return false;
    TraceLog(LOG_INFO, "DEFERRED: %d point lights, at most %d at %dx%d", (int)Lights.size(), MaxLights(), width, height);
    return EnsureLightTextures((int)Lights.size());
}

void DeferredRenderPass::UnloadShaders()
{
    // UnloadShader leaves raylib's default shader alone, which a failed load returns.
    if (geometryShader.id != 0) UnloadShader(geometryShader);
    if (lightingShader.id != 0) UnloadShader(lightingShader);
    geometryShader = {};
    lightingShader = {};
}

void DeferredRenderPass::Release()
{
    ReleaseGBuffer();
    if (lightDataTexture.id != 0) UnloadTexture(lightDataTexture);
    lightDataTexture = {};
    lightDataCapacity = 0;
    if (markerTexture.id != 0) UnloadTexture(markerTexture);
    markerTexture = {};
    UnloadExtraShaders();
    UnloadShaders();
    Hints.pOverrideShader = nullptr;
}

void DeferredRenderPass::Resize(int width, int height)
{
    if (width <= 0 || height <= 0 || (width == gBuffer.width && height == gBuffer.height)) return;
    ReleaseGBuffer();
    if (!CreateGBuffer(width, height) || !EnsureLightTextures(LightCount()))
        TraceLog(LOG_ERROR, "DEFERRED: Failed to resize the G-buffer");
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
#if !defined(NDEBUG)
    const RenderStateSnapshot stateBefore = RenderStateSnapshot::Take();
#endif

    OnUpdateLights();
    UploadLightData();
    if (!RenderAlternatePath())
    {
        // Inside BeginMode3D: remember the camera matrices the G-buffer is rendered with, so the
        // lighting pass can turn depth back into world positions and project lights into tiles.
        viewProj = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());

        if (gpuTimer != nullptr) gpuTimer->Begin(geometryPhase);
        DrawGeometryPass();
        if (gpuTimer != nullptr) gpuTimer->End();

        if (gpuTimer != nullptr) gpuTimer->Begin(lightingPhase);
        rlClearScreenBuffers();
        DrawLightingPass();
        if (view == Shaded) DrawLightMarkers();
        if (gpuTimer != nullptr) gpuTimer->End();
    }

#if !defined(NDEBUG)
    CheckRenderState(stateBefore, RenderStateSnapshot::Take());
#endif
}

void DeferredRenderPass::EndScene()
{
    pActiveCamera = nullptr;
    pScene->_CurrentRenderPass = nullptr;
}

void DeferredRenderPass::DrawSceneWith(Shader& shader)
{
    Shader* previous = Hints.pOverrideShader;
    Hints.pOverrideShader = &shader;
    const int useNormalMapLoc = GetShaderLocation(shader, "useNormalMap");
    for (const auto& entry : pScene->_RenderQueue.Geometry)
    {
        // Models are drawn immediately (not batched), so a per-model uniform is safe here.
        const int useNormalMap = normalMapping && HasNormalMap(entry.pComponent) ? 1 : 0;
        SetShaderValue(shader, useNormalMapLoc, &useNormalMap, SHADER_UNIFORM_INT);
        entry.pComponent->Draw(&Hints);
    }
    Hints.pOverrideShader = previous;
}

void DeferredRenderPass::DrawGeometryPass()
{
    // Render into the G-buffer, then return to whatever was bound: the screen or a render texture.
    rlDrawRenderBatchActive();
    const unsigned int previousFramebuffer = CurrentFramebuffer();
    rlEnableFramebuffer(gBuffer.framebufferId);
    rlActiveDrawBuffers(2);
    rlClearColor(0, 0, 0, 0);
    rlClearScreenBuffers();
    rlDisableColorBlend();
    rlEnableShader(geometryShader.id);
    DrawSceneWith(geometryShader);
    rlDrawRenderBatchActive();
    rlDisableShader();
    rlEnableColorBlend();
    if (previousFramebuffer != 0) rlEnableFramebuffer(previousFramebuffer);
    else rlDisableFramebuffer();
}

const char* DeferredRenderPass::ViewName() const
{
    switch (view)
    {
    case Position: return "POSITION BUFFER";
    case Normal: return "NORMAL BUFFER";
    case Albedo: return "ALBEDO BUFFER";
    case ShadowOnly: return "SUN SHADOW (PCF) VISIBILITY";
    case LightHeatmap: return TextFormat("POINT LIGHTS EVALUATED PER PIXEL (blue 0 .. red %d)", LightCount());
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

    if (!rlFramebufferComplete(gBuffer.framebufferId))
    {
        TraceLog(LOG_ERROR, "DEFERRED: G-buffer framebuffer is incomplete");
        ReleaseGBuffer();
        return false;
    }

    // The light grid has one light bitmask per screen tile; EnsureLightTextures sizes it.
    tilesX = (width + TileSize - 1)/TileSize;
    tilesY = (height + TileSize - 1)/TileSize;
    return true;
}

void DeferredRenderPass::ReleaseGBuffer()
{
    // rlUnloadFramebuffer also deletes the attached depth texture.
    if (gBuffer.framebufferId != 0) rlUnloadFramebuffer(gBuffer.framebufferId);
    if (gBuffer.normalTextureId != 0) rlUnloadTexture(gBuffer.normalTextureId);
    if (gBuffer.albedoTextureId != 0) rlUnloadTexture(gBuffer.albedoTextureId);
    gBuffer = {};
    // The grid depends on the tile count, so it goes with the G-buffer.
    if (lightGridTexture.id != 0) UnloadTexture(lightGridTexture);
    lightGridTexture = {};
    gridTexelsPerTile = 0;
    tilesX = tilesY = 0;
}

// Makes the light data and light grid textures big enough for count lights. The light data
// texture grows (to at least double) and never shrinks; the grid is rebuilt whenever the number
// of mask texels per tile changes, which happens every 96 lights.
bool DeferredRenderPass::EnsureLightTextures(int count)
{
    count = std::max(count, 1);
    if (count > lightDataCapacity || lightDataTexture.id == 0)
    {
        const int wanted = std::max(count, lightDataCapacity*2);
        const int rows = (2*wanted + TextureRowWidth - 1)/TextureRowWidth;
        if (lightDataTexture.id != 0) UnloadTexture(lightDataTexture);
        lightData.assign((size_t)rows*TextureRowWidth*4, 0.0f);
        Image image = { lightData.data(), TextureRowWidth, rows, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32 };
        lightDataTexture = LoadTextureFromImage(image);  // Copies the data; the vector stays ours
        SetTextureFilter(lightDataTexture, TEXTURE_FILTER_POINT);
        lightDataCapacity = rows*TextureRowWidth/2;
        if (lightDataTexture.id == 0) return false;
    }

    const int texelsPerTile = MaskTexelsForLights(count);
    if (texelsPerTile != gridTexelsPerTile || lightGridTexture.id == 0)
    {
        // Tiles follow each other in row-major order, wrapped into rows of TextureRowWidth
        // texels, so the texture stays narrow however many lights or tiles there are.
        const int rows = (tilesX*tilesY*texelsPerTile + TextureRowWidth - 1)/TextureRowWidth;
        if (lightGridTexture.id != 0) UnloadTexture(lightGridTexture);
        lightGrid.assign((size_t)std::max(rows, 1)*TextureRowWidth*4, 0.0f);
        Image image = { lightGrid.data(), TextureRowWidth, std::max(rows, 1), 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32 };
        lightGridTexture = LoadTextureFromImage(image);
        SetTextureFilter(lightGridTexture, TEXTURE_FILTER_POINT);
        gridTexelsPerTile = texelsPerTile;
        if (lightGridTexture.id == 0) return false;
    }
    return true;
}

void DeferredRenderPass::UploadLightData()
{
    const int count = LightCount();
    if ((int)Lights.size() > count && !warnedLightLimit)
    {
        TraceLog(LOG_WARNING, "DEFERRED: %d point lights exceed the texture limit at %dx%d; rendering %d",
            (int)Lights.size(), gBuffer.width, gBuffer.height, count);
        warnedLightLimit = true;
    }
    if (!EnsureLightTextures(count))
    {
        TraceLog(LOG_ERROR, "DEFERRED: Could not create the light textures for %d point lights", count);
        return;
    }
    if (count == 0) return;

    // Two texels per light: (position, radius) and (color, intensity). Rows are an even number of
    // texels wide, so the texture data is simply the lights one after another.
    for (int i = 0; i < count; ++i)
    {
        const DeferredPointLight& light = Lights[i];
        float* texels = &lightData[(size_t)i*8];
        texels[0] = light.position.x; texels[1] = light.position.y; texels[2] = light.position.z; texels[3] = light.radius;
        texels[4] = light.color.x;    texels[5] = light.color.y;    texels[6] = light.color.z;    texels[7] = light.intensity;
    }
    const int rows = (2*count + TextureRowWidth - 1)/TextureRowWidth;
    UpdateTextureRec(lightDataTexture, Rectangle{ 0.0f, 0.0f, (float)TextureRowWidth, (float)rows }, lightData.data());
}

void DeferredRenderPass::SetLightUniforms(Shader& shader)
{
    const Vector3 camera = pActiveCamera->GetPosition();
    const int count = LightCount();
    SetShaderValue(shader, GetShaderLocation(shader, "viewPosition"), &camera, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, GetShaderLocation(shader, "lightCount"), &count, SHADER_UNIFORM_INT);
}

// CPU side of tiled light culling. Each point light's bounding box (center +/- radius)
// is projected to the screen; the light is added to every tile its screen rectangle
// touches. This is conservative: a tile may get a light whose sphere is in front of or
// behind the surfaces it shows, and the shader's distance test then skips it cheaply.
void DeferredRenderPass::BuildLightGrid()
{
    const int tileCount = tilesX*tilesY;
    if (tileCount == 0) return;
    std::fill(lightGrid.begin(), lightGrid.end(), 0.0f);
    const int floatsPerTile = gridTexelsPerTile*4;
    const int count = LightCount();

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

    for (int i = 0; i < count; ++i)
    {
        const Vector3 position = Lights[i].position;
        const float radius = Lights[i].radius;
        // Skip lights whose sphere is fully outside the view frustum.
        bool visible = true;
        for (const Vector4& plane : planes)
        {
            const float distance = plane.x*position.x + plane.y*position.y + plane.z*position.z + plane.w;
            if (distance < -radius) { visible = false; break; }
        }
        if (!visible) continue;

        float minX = 1.0f, minY = 1.0f, maxX = -1.0f, maxY = -1.0f;
        int cornersBehind = 0;
        for (int corner = 0; corner < 8; ++corner)
        {
            const Vector3 p = {
                position.x + ((corner & 1) ? radius : -radius),
                position.y + ((corner & 2) ? radius : -radius),
                position.z + ((corner & 4) ? radius : -radius)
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
        // Channel `word` of a tile holds lights word*24 .. word*24+23. A light adds its bit to a
        // tile at most once, so each channel's sum stays an exact integer below 2^24: the same
        // value as OR-ing the bits, written straight into the texture data.
        const int word = i/LightBitsPerChannel;
        const float bit = (float)(1u << (i % LightBitsPerChannel));
        for (int ty = ty0; ty <= ty1; ++ty)
            for (int tx = tx0; tx <= tx1; ++tx)
                lightGrid[(size_t)(ty*tilesX + tx)*floatsPerTile + word] += bit;
        totalEntries += (long long)(tx1 - tx0 + 1)*(ty1 - ty0 + 1);
    }
    averageLightsPerTile = (float)totalEntries/(float)tileCount;
    UpdateTexture(lightGridTexture, lightGrid.data());
}

void DeferredRenderPass::DrawLightingPass()
{
    const bool pointLights = view == Shaded || view == LightHeatmap;
    if (pointLights)
    {
        SetLightUniforms(lightingShader);
        if (lightCulling) BuildLightGrid();
    }
    if (view == Shaded || view == ShadowOnly) UploadSun(lightingShader);
    const int displayMode = view;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "displayMode"), &displayMode, SHADER_UNIFORM_INT);

    // Depth -> world position, and which light-grid texels each pixel reads.
    SetShaderValueMatrix(lightingShader, GetShaderLocation(lightingShader, "invViewProj"), MatrixInvert(viewProj));
    const Vector2 gBufferSize = { (float)gBuffer.width, (float)gBuffer.height };
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "gBufferSize"), &gBufferSize, SHADER_UNIFORM_VEC2);
    const int useLightGrid = lightCulling ? 1 : 0;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "useLightGrid"), &useLightGrid, SHADER_UNIFORM_INT);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "tilesX"), &tilesX, SHADER_UNIFORM_INT);
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "maskTexelsPerTile"), &gridTexelsPerTile, SHADER_UNIFORM_INT);

    // The lighting pass writes the G-buffer's depth only when markers need to hide behind geometry.
    const int writeDepth = view == Shaded && showMarkers;
    SetShaderValue(lightingShader, GetShaderLocation(lightingShader, "writeDepth"), &writeDepth, SHADER_UNIFORM_INT);
    if (!writeDepth)
    {
        rlDisableDepthTest();
        rlDisableDepthMask();
    }
    rlDisableColorBlend();
    rlEnableShader(lightingShader.id);
    {
        const TextureUnitBinding normal(NormalTextureUnit, gBuffer.normalTextureId);
        const TextureUnitBinding albedo(AlbedoTextureUnit, gBuffer.albedoTextureId);
        const TextureUnitBinding depth(DepthTextureUnit, gBuffer.depthTextureId);
        const TextureUnitBinding grid(LightGridTextureUnit, lightGridTexture.id);
        BindShadowMap();
        BindLightData();
        rlLoadDrawQuad();
        UnbindLightData();
        UnbindShadowMap();
    }
    rlDisableShader();
    rlEnableColorBlend();
    rlEnableDepthMask();
    rlEnableDepthTest();
}

void DeferredRenderPass::UploadSun(Shader& shader)
{
    if (sunLightIndex < 0 || sunLightIndex >= NUM_MAX_LIGHTS)
    {
        const int off = 0;
        SetShaderValue(shader, GetShaderLocation(shader, "sunEnabled"), &off, SHADER_UNIFORM_INT);
        SetShaderValue(shader, GetShaderLocation(shader, "shadowEnabled"), &off, SHADER_UNIFORM_INT);
        return;
    }
    const LightData& sun = pScene->Lights[sunLightIndex];
    const int sunEnabled = sun.enabled ? 1 : 0;
    const int shadowEnabled = sun.enabled && shadowSource != nullptr ? 1 : 0;
    const Vector3 direction = Vector3Normalize(Vector3Subtract(sun.target, sun.position));
    const Vector3 color = { sun.color.r/255.0f, sun.color.g/255.0f, sun.color.b/255.0f };
    SetShaderValue(shader, GetShaderLocation(shader, "sunEnabled"), &sunEnabled, SHADER_UNIFORM_INT);
    SetShaderValue(shader, GetShaderLocation(shader, "shadowEnabled"), &shadowEnabled, SHADER_UNIFORM_INT);
    SetShaderValue(shader, GetShaderLocation(shader, "sunDirection"), &direction, SHADER_UNIFORM_VEC3);
    SetShaderValue(shader, GetShaderLocation(shader, "sunColor"), &color, SHADER_UNIFORM_VEC3);
    if (shadowSource == nullptr) return;
    SetShaderValueMatrix(shader, GetShaderLocation(shader, "lightVP"), shadowSource->LightViewProj[sunLightIndex]);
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
    if (shadowSource == nullptr || sunLightIndex < 0 || sunLightIndex >= (int)shadowSource->ShadowMaps.size()) return;
    rlActiveTextureSlot(ShadowTextureUnit);
    rlEnableTexture(shadowSource->ShadowMaps[sunLightIndex].depth.id);
    rlActiveTextureSlot(0);
}

void DeferredRenderPass::UnbindShadowMap()
{
    rlActiveTextureSlot(ShadowTextureUnit);
    rlDisableTexture();
    rlActiveTextureSlot(0);
}

void DeferredRenderPass::BindLightData()
{
    rlActiveTextureSlot(LightDataTextureUnit);
    rlEnableTexture(lightDataTexture.id);
    rlActiveTextureSlot(0);
}

void DeferredRenderPass::UnbindLightData()
{
    rlActiveTextureSlot(LightDataTextureUnit);
    rlDisableTexture();
    rlActiveTextureSlot(0);
}

void DeferredRenderPass::DrawLightMarkers()
{
    if (!showMarkers || markerTexture.id == 0) return;

    const Camera3D camera = *pActiveCamera->GetCamera3D();
    const int count = LightCount();
    rlDisableDepthMask();
    BeginBlendMode(BLEND_ADDITIVE);
    for (int i = 0; i < count; ++i)
    {
        const Vector3 color = Lights[i].color;
        const Color tint = ColorFromNormalized(Vector4{ color.x, color.y, color.z, 0.9f });
        DrawBillboard(camera, markerTexture, Lights[i].position, 0.28f, tint);
    }
    EndBlendMode();
    rlDrawRenderBatchActive();
    rlEnableDepthMask();
}
