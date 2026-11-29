#pragma once

#include "Knight.h"
#include "DeferredRenderPass.h"
#include "LitDepthRenderPass.h"

#include <vector>

class Demo7Deferred : public Knight
{
public:
    void Start() override;

protected:
    void Update(float elapsedSeconds) override;
    void DrawOffscreen() override;
    void DrawFrame() override;
    void DrawGUI() override;
    void OnConfigKnightApp() override;
    void OnCreateDefaultResources() override;
    void OnReleaseDefaultResources() override;
    void OnDisplayChange(const DisplayInfo& previous) override;
    void OnConfigureInput() override;

private:
    static constexpr float FloorSize = 140.0f;     // World is FloorSize x FloorSize, centered on the origin
    static constexpr float ShadowRange = 40.0f;    // Width of the shadowed area that follows the camera
    static constexpr float SunDistance = 50.0f;    // Light camera distance back along the sun direction

    void UpdateShadowVolume();

    FlyThroughCamera* pMainCamera = nullptr;
    Vector3 sunDirection = {};                     // Direction sunlight travels (normalized)
    DeferredRenderPass* deferredPass = nullptr;
    LitDepthRenderPass* shadowPass = nullptr;   // Knight library PCF shadow map pass

    struct Spinner
    {
        SceneActor* actor = nullptr;
        Vector3 degreesPerSecond = {};
    };
    std::vector<Spinner> spinners;
    std::vector<Texture2D> sharedTextures;      // Shared by the models, unloaded by the demo
    Shader depthViewShader = {};                // Shows the shadow map's depth as grayscale
};
