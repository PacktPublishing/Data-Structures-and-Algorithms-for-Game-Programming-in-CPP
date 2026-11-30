#pragma once

#include "Knight.h"
#include "GpuTimer.h"

#include <string>
#include <vector>

class LitDepthRenderPass;

class DeferredRenderPass : public SceneRenderPass
{
public:
    // Values match displayMode in def_lighting.fs.
    enum Mode { Position, Normal, Albedo, Shaded, Forward, ShadowOnly, LightHeatmap };
    // Point lights: up to MaxLightCount. Each needs two uniform vectors (position and color)
    // in the lighting shader, so a GPU with a small uniform limit gets fewer; see
    // LightCountForUniformVectors() and SetLightCount().
    static constexpr int MaxLightCount = 200;
    static constexpr int MinLightCount = 8;
    static constexpr int UniformVectorsPerLight = 2;
    static constexpr int ReservedUniformVectors = 32; // Everything else in def_lighting.fs (about 24, plus margin)
    static constexpr float LightAreaHalfExtent = 66.0f; // Lights travel within +/- this (the 140x140 floor)
    // The last half of the lights are "camera fireflies": they fly inside a smaller
    // area that stays centred a little ahead of where the camera looks, so the view always
    // has a dense swarm while the rest roam the whole floor.
    static constexpr float CameraLightHalfExtent = 21.0f; // Camera fireflies fly within +/- this of the centre
    static constexpr float CameraLightAhead = 12.0f;      // Centre is this far past the camera target
    // Firefly motion: lights travel across the floor at these speeds (units per second),
    // bob up and down, and flutter sideways in a quick zig-zag.
    static constexpr float LightMinSpeed = 2.2f;
    static constexpr float LightMaxSpeed = 7.6f;
    static constexpr float LightBobRate = 3.0f;      // Multiplier on each light's up/down bob frequency
    static constexpr float LightFlutter = 0.6f;      // Sideways zig-zag amplitude in units
    static constexpr float LightFlutterRate = 6.0f;  // Multiplier on the zig-zag frequency
    // Every third light flies at roof height instead of near the ground, so the well roofs
    // (about 4-6.5 units up) catch light too. It still bobs +/- 0.95 around this height.
    static constexpr float LightLowHeight = 1.45f;
    static constexpr float LightHighMinHeight = 5.0f;
    static constexpr float LightHighMaxHeight = 7.0f;
    static constexpr float LightRadius = 6.0f; // Point lights fade to zero at this distance
    static constexpr int SunLightIndex = 0;   // Scene light that casts the PCF shadow
    static constexpr int ShadowTextureUnit = 4;

    // Tiled light culling: the screen is split into TileSize x TileSize pixel tiles and
    // each tile only loops over the point lights whose sphere overlaps it on screen.
    static constexpr int TileSize = 32;
    // Each tile stores a bitmask of its lights in float texels. A float holds integers
    // exactly up to 2^24, so each channel carries 24 light bits (as a plain number, never
    // raw bit patterns, which could be NaNs or denormals the GPU might alter).
    static constexpr int LightBitsPerChannel = 24;

    // Most lights whose positions and colors fit in the given number of fragment uniform
    // vectors, between MinLightCount and MaxLightCount and even, so half can follow the
    // camera. 0 (limit unknown) gives MaxLightCount.
    static int LightCountForUniformVectors(int uniformVectors);
    // Call before Create(). Create() first tries count lights; if the shaders fail to link it
    // drops to fallbackCount, then by a quarter at a time until they link.
    void SetLightCount(int count, int fallbackCount);
    int LightCount() const { return lightCount; }
    int CameraLightCount() const { return lightCount/2; }

    void ToggleLightCulling() { lightCulling = !lightCulling; }
    bool IsLightCulling() const { return lightCulling; }
    float AverageLightsPerTile() const { return averageLightsPerTile; }

    // The depth pass renders the shadow map of Scene::Lights[SunLightIndex] each frame.
    void SetShadowSource(LitDepthRenderPass* depthPass) { shadowSource = depthPass; }
    // Optional: times the G-buffer, lighting and forward passes on the GPU.
    void SetGpuTimer(GpuTimer* timer) { gpuTimer = timer; }
    bool IsPaused() const { return paused; }
    void ToggleNormalMapping() { normalMapping = !normalMapping; }
    bool IsNormalMapping() const { return normalMapping; }

    bool Create(Scene* scene) override;
    bool Create(Scene* scene, int width, int height);
    void Release() override;
    void Resize(int width, int height);
    void BeginScene(SceneCamera* overrideCamera = nullptr) override;
    void Render() override;
    void EndScene() override;
    void SetMode(Mode value) { mode = value; }
    void Advance(float seconds) { if (!paused) time += seconds; }
    void TogglePause() { paused = !paused; }
    void ToggleMarkers() { showMarkers = !showMarkers; }
    const char* ModeName() const;

private:
    // 12 bytes per pixel (was 32): world positions are rebuilt from depth instead of
    // stored, and normals are packed into RGBA8 instead of half-float RGBA.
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
    void BuildLightGrid();
    void DrawLightingPass();
    void UploadLights(Shader shader);
    void UploadSun(Shader shader);
    void BindShadowMap();
    void UnbindShadowMap();
    void DrawLightMarkers();
    void DrawGeometry();

    GBuffer gBuffer;
    LitDepthRenderPass* shadowSource = nullptr;
    GpuTimer* gpuTimer = nullptr;
    Shader geometryShader = { 0 };
    Shader lightingShader = { 0 };
    Shader forwardShader = {};
    bool LoadLightingShaders(const std::string& quadVertexSource, const std::string& geometryVertexSource,
        const std::string& lightingSource);
    void UnloadLightingShaders();
    // The per-tile light bitmask: LightBitsPerChannel lights per float channel, 4 channels per texel.
    int MaskChannels() const { return (lightCount + LightBitsPerChannel - 1)/LightBitsPerChannel; }
    int MaskTexelsPerTile() const { return (MaskChannels() + 3)/4; }

    int lightCount = MaxLightCount;
    int fallbackLightCount = MaxLightCount; // First count to try if lightCount fails to link
    Vector3 colors[MaxLightCount] = {};
    Vector3 positions[MaxLightCount] = {};
    Texture2D markerTexture = {};
    Vector3 homes[MaxLightCount] = {};      // Start position of each light
    Vector2 velocities[MaxLightCount] = {}; // Ground-plane travel velocity of each light
    Vector3 phases[MaxLightCount] = {};
    Vector3 speeds[MaxLightCount] = {};
    float time = 0.0f;
    bool paused = false;
    bool showMarkers = true;
    bool normalMapping = true;
    bool lightCulling = true;
    Mode mode = Shaded;
    int normalTextureUnit = 1;
    int albedoTextureUnit = 2;
    int depthTextureUnit = 3;
    int lightGridTextureUnit = 5;

    Matrix viewProj = {};              // Camera view-projection used for the G-buffer this frame
    Texture2D lightGridTexture = {};   // RGBA32F, MaskTexelsPerTile() texels per tile
    std::vector<float> lightGrid;      // CPU copy: 4 floats per texel, row-major from the bottom
    std::vector<unsigned int> lightBits; // MaskChannels() words of LightBitsPerChannel bits per tile
    int tilesX = 0;
    int tilesY = 0;
    float averageLightsPerTile = 0.0f;
};
