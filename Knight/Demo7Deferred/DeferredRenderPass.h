#pragma once

#include "Knight.h"

class LitDepthRenderPass;

class DeferredRenderPass : public SceneRenderPass
{
public:
    // Values match displayMode in def_lighting.fs.
    enum Mode { Position, Normal, Albedo, Shaded, Forward, ShadowOnly };
    static constexpr int LightCount = 100;
    static constexpr int SunLightIndex = 0;   // Scene light that casts the PCF shadow
    static constexpr int ShadowTextureUnit = 4;

    // The depth pass renders the shadow map of Scene::Lights[SunLightIndex] each frame.
    void SetShadowSource(LitDepthRenderPass* depthPass) { shadowSource = depthPass; }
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
    struct GBuffer
    {
        unsigned int framebufferId = 0;
        unsigned int positionTextureId = 0;
        unsigned int normalTextureId = 0;
        unsigned int albedoTextureId = 0;
        unsigned int depthTextureId = 0;
        int width = 0;
        int height = 0;
    };

    bool CreateGBuffer(int width, int height);
    void ReleaseGBuffer();
    void DrawLightingPass();
    void UploadLights(Shader shader);
    void UploadSun(Shader shader);
    void BindShadowMap();
    void UnbindShadowMap();
    void DrawLightMarkers();
    void DrawGeometry();

    GBuffer gBuffer;
    LitDepthRenderPass* shadowSource = nullptr;
    Shader geometryShader = { 0 };
    Shader lightingShader = { 0 };
    Shader forwardShader = {};
    Vector3 colors[LightCount] = {};
    Vector3 positions[LightCount] = {};
    Texture2D markerTexture = {};
    Vector3 phases[LightCount] = {};
    Vector3 speeds[LightCount] = {};
    float time = 0.0f;
    bool paused = false;
    bool showMarkers = true;
    bool normalMapping = true;
    Mode mode = Shaded;
    int positionTextureUnit = 0;
    int normalTextureUnit = 1;
    int albedoTextureUnit = 2;
};
