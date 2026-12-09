#pragma once

#include "SceneRenderPass.h"

#include <string>
#include <vector>

class GpuTimer;
class LitDepthRenderPass;

// One point light of a DeferredRenderPass. It lights everything within radius, fading to zero
// at the edge.
struct DeferredPointLight
{
    Vector3 position = { 0.0f, 0.0f, 0.0f };
    float radius = 6.0f;
    Vector3 color = { 1.0f, 1.0f, 1.0f };   // 0..1 per channel
    float intensity = 1.0f;
};

// Deferred shading with tiled light culling, for scenes with many point lights.
//
// Each frame it renders the scene's geometry once into a G-buffer (packed normal, albedo and
// depth), then lights every pixel in one full-screen pass: an optional directional sun with a
// PCF shadow map from a LitDepthRenderPass, plus the point lights in Lights. The screen is split
// into TileSize-pixel tiles and each tile only visits the lights that can reach it.
//
// Point lights live in a texture, not in shader uniforms, so their number is limited only by
// texture size (MaxLights()) and frame time, and changing it needs no shader rebuild.
//
// Setup:
//     DeferredRenderPass* pass = new DeferredRenderPass();
//     pass->SetSun(0, shadowPass);         // Optional: Scene::Lights[0] as a shadowed sun
//     pass->Create(scene);                 // Loads shaders/glsl330/def_*.vs/fs
//     pass->Lights.push_back(light);       // Any time; Lights is uploaded every frame
// Each frame, inside BeginMode3D (Knight's DrawFrame):
//     pass->BeginScene(); pass->Render(); pass->EndScene();
// Call Resize() when the display size changes, and Release() before deleting it.
//
// Web builds must package shaders/glsl330/def_geometry.vs, def_geometry.fs, def_lighting.vs and
// def_lighting.fs (list them in the sample's web_resources.txt).
//
// Subclasses can update lights each frame (OnUpdateLights), build more shaders from the same
// sources (LoadExtraShaders) and replace the deferred passes for some frames
// (RenderAlternatePath), for example to compare against forward rendering.
//
// Render state: Render() leaves the GL state as it found it: blending, depth test and depth
// writes as they were, texture unit 0 active, the texture units it uses unbound, and the
// framebuffer that was bound (the default one, or a render texture). Hints.pOverrideShader is
// restored after every draw. Debug builds check this at the end of Render() and log a warning
// naming the first difference, so a subclass that leaks state is caught on its first frame.
class DeferredRenderPass : public SceneRenderPass
{
public:
    // What the lighting pass shows. Values match displayMode in def_lighting.fs.
    enum View { Position = 0, Normal = 1, Albedo = 2, Shaded = 3, ShadowOnly = 5, LightHeatmap = 6 };

    // Tiled light culling: the screen is split into TileSize x TileSize pixel tiles and each tile
    // only loops over the point lights whose sphere overlaps it on screen.
    static constexpr int TileSize = 32;
    // Each tile stores a bitmask of its lights in float texels. A float holds integers exactly up
    // to 2^24, so each channel carries 24 light bits (as a plain number, never raw bit patterns,
    // which could be NaNs or denormals the GPU might alter).
    static constexpr int LightBitsPerChannel = 24;
    // The light data and light grid textures wrap their texels into rows this wide (a power of
    // two, so the shader splits an index with a mask and a shift; within OpenGL ES 3.0's
    // guaranteed 2048).
    static constexpr int TextureRowShift = 10;
    static constexpr int TextureRowWidth = 1 << TextureRowShift;
    // Texture units the lighting shaders read, above the ones raylib binds for the material maps
    // models use (albedo 0, normal 2).
    static constexpr int ShadowTextureUnit = 4;
    static constexpr int LightGridTextureUnit = 5;
    static constexpr int LightDataTextureUnit = 6;

    // The point lights. Add, remove and change them at any time; the pass uploads them every
    // frame. Only the first MaxLights() are used.
    std::vector<DeferredPointLight> Lights;
    // Point lights rendered this frame: Lights.size(), at most MaxLights().
    int LightCount() const;
    // Most point lights the light data and light grid textures can hold at the current G-buffer
    // size (both are limited by the GPU's maximum texture size); 0 before Create().
    int MaxLights() const;

    // Optional directional light: Scene::Lights[sceneLightIndex], shadowed by the depth pass,
    // which must render that light's shadow map every frame before this pass. A null shadowSource
    // keeps the sun unshadowed. Call before Create().
    void SetSun(int sceneLightIndex, LitDepthRenderPass* shadowSource);
    int SunLightIndex() const { return sunLightIndex; }
    // Optional: times the G-buffer and lighting passes on the GPU as these GpuTimer phases.
    void SetGpuTimer(GpuTimer* timer, int geometryPhase, int lightingPhase);

    void SetView(View value) { view = value; }
    View GetView() const { return view; }
    virtual const char* ViewName() const;

    void SetLightCulling(bool value) { lightCulling = value; }
    void ToggleLightCulling() { lightCulling = !lightCulling; }
    bool IsLightCulling() const { return lightCulling; }
    // Average number of point lights per tile in the last culled frame.
    float AverageLightsPerTile() const { return averageLightsPerTile; }

    // Normal maps are used for models that have one and have tangents.
    void SetNormalMapping(bool value) { normalMapping = value; }
    void ToggleNormalMapping() { normalMapping = !normalMapping; }
    bool IsNormalMapping() const { return normalMapping; }

    // Small glowing billboards at each point light, in the Shaded view.
    void SetShowMarkers(bool value) { showMarkers = value; }
    void ToggleMarkers() { showMarkers = !showMarkers; }
    bool IsShowingMarkers() const { return showMarkers; }

    bool Create(Scene* scene) override;
    bool Create(Scene* scene, int width, int height);
    void Release() override;
    void Resize(int width, int height);
    void BeginScene(SceneCamera* overrideCamera = nullptr) override;
    void Render() override;
    void EndScene() override;

protected:
    // Called at the start of every Render(), with pActiveCamera set: the place to move lights.
    virtual void OnUpdateLights() {}
    // Called in Create() after the built-in shaders load: build more shaders here, for example
    // from LightingFragmentSource() with extra defines. Returning false logs a warning and keeps
    // the pass working; the subclass should turn off whatever needed those shaders.
    virtual bool LoadExtraShaders() { return true; }
    virtual void UnloadExtraShaders() {}
    // Called every Render() after the lights are uploaded. Return true to skip the deferred
    // passes this frame, having drawn the frame another way.
    virtual bool RenderAlternatePath() { return false; }

    // Reads shaders/glsl330/<fileName>. Desktop OpenGL 3.3 compiles it as written; on OpenGL ES 3.0
    // the header becomes GLSL ES 3.00 at full precision. Empty if the file is missing.
    std::string LoadShaderSource(const std::string& fileName) const;
    // Inserts lines (each ending in '\n') right after the source's #version line.
    static std::string InsertAfterVersion(std::string source, const std::string& lines);
    // The sources the built-in shaders were made from, valid from LoadExtraShaders() on.
    // LightingFragmentSource() already defines TEXTURE_ROW_SHIFT.
    const std::string& GeometryVertexSource() const { return geometryVertexSource; }
    const std::string& LightingFragmentSource() const { return lightingFragmentSource; }
    // Points a shader built from def_lighting.fs at the shadow map and light data texture units.
    void ConfigureLightingShader(Shader& shader) const;

    // Drawing helpers for RenderAlternatePath() and subclasses.
    void SetLightUniforms(Shader& shader);    // Camera position and light count
    void UploadSun(Shader& shader);
    void BindShadowMap();
    void UnbindShadowMap();
    void BindLightData();
    void UnbindLightData();
    void DrawSceneWith(Shader& shader);       // The render queue, with shader as the override
    void DrawLightMarkers();
    GpuTimer* Timer() const { return gpuTimer; }

private:
    // 12 bytes per pixel: world positions are rebuilt from depth instead of stored, and normals
    // are packed into RGBA8.
    struct GBuffer
    {
        unsigned int framebufferId = 0;
        unsigned int normalTextureId = 0;
        unsigned int albedoTextureId = 0;
        unsigned int depthTextureId = 0;
        int width = 0;
        int height = 0;
    };

    bool CreateGBuffer(int width, int height);
    void ReleaseGBuffer();
    bool EnsureLightTextures(int count);
    void UploadLightData();
    void BuildLightGrid();
    void DrawGeometryPass();
    void DrawLightingPass();
    void UnloadShaders();
    // The per-tile light bitmask: LightBitsPerChannel lights per float channel, 4 channels per texel.
    static int MaskTexelsForLights(int count) { return ((count + LightBitsPerChannel - 1)/LightBitsPerChannel + 3)/4; }

    GBuffer gBuffer;
    LitDepthRenderPass* shadowSource = nullptr;
    int sunLightIndex = -1;
    GpuTimer* gpuTimer = nullptr;
    int geometryPhase = -1;
    int lightingPhase = -1;
    Shader geometryShader = {};
    Shader lightingShader = {};
    std::string geometryVertexSource;
    std::string lightingFragmentSource;
    View view = Shaded;
    bool lightCulling = true;
    bool normalMapping = true;
    bool showMarkers = true;
    int maxTextureSize = 0;             // GpuCaps::MaxTextureSize(), read in Create()
    bool warnedLightLimit = false;      // The "exceed the texture limit" warning was logged
    Texture2D markerTexture = {};

    Matrix viewProj = {};               // Camera view-projection the G-buffer was rendered with
    Texture2D lightDataTexture = {};    // RGBA32F, two texels per light: (position, radius), (color, intensity)
    std::vector<float> lightData;       // CPU copy, the lights one after another
    int lightDataCapacity = 0;          // Lights the texture has room for
    Texture2D lightGridTexture = {};    // RGBA32F, gridTexelsPerTile texels per tile, rows of TextureRowWidth
    std::vector<float> lightGrid;       // CPU copy: tiles row-major from the bottom, 4 floats per texel
    int gridTexelsPerTile = 0;
    int tilesX = 0;
    int tilesY = 0;
    float averageLightsPerTile = 0.0f;
};
