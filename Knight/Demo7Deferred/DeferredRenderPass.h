#pragma once

#include "Knight.h"
#include "GpuTimer.h"

#include <vector>

class LitDepthRenderPass;

class DeferredRenderPass : public SceneRenderPass
{
public:
    // Values match displayMode in def_lighting.fs.
    enum Mode { Position, Normal, Albedo, Shaded, Forward, ShadowOnly, LightHeatmap };
    static constexpr int LightCount = 200;
    static constexpr float LightAreaHalfExtent = 66.0f; // Lights travel within +/- this (the 140x140 floor)
    // The last CameraLightCount lights are "camera fireflies": they fly inside a smaller
    // area that stays centred a little ahead of where the camera looks, so the view always
    // has a dense swarm while the rest roam the whole floor.
    static constexpr int CameraLightCount = 100;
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
    static constexpr int LightMaskChannels = (LightCount + LightBitsPerChannel - 1)/LightBitsPerChannel;
    static constexpr int LightMaskTexelsPerTile = (LightMaskChannels + 3)/4;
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
    Vector3 colors[LightCount] = {};
    Vector3 positions[LightCount] = {};
    Texture2D markerTexture = {};
    Vector3 homes[LightCount] = {};      // Start position of each light
    Vector2 velocities[LightCount] = {}; // Ground-plane travel velocity of each light
    Vector3 phases[LightCount] = {};
    Vector3 speeds[LightCount] = {};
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
    Texture2D lightGridTexture = {};   // RGBA32F, LightMaskTexelsPerTile texels per tile
    std::vector<float> lightGrid;      // CPU copy: 4 floats per texel, row-major from the bottom
    std::vector<unsigned int> lightBits; // LightMaskChannels words of LightBitsPerChannel bits per tile
    int tilesX = 0;
    int tilesY = 0;
    float averageLightsPerTile = 0.0f;
};
