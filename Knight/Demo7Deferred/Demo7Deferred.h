#pragma once

#include "Knight.h"
#include "Demo7DeferredRenderPass.h"
#include "GpuTimer.h"
#include "LitDepthRenderPass.h"

#include <vector>

// GpuTimer phases timed by Demo7Deferred.
enum DeferredGpuPhase { ShadowPhase, GeometryPhase, LightingPhase, ForwardPhase };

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
    static constexpr float ObjectCellSize = 11.0f; // One object per cell of this size (jittered grid)
    static constexpr int SunLightIndex = 0;        // Scene light that is the shadowed sun
    static constexpr int LightCountStep = 50;      // [ and ] remove or add this many fireflies
    static constexpr int MinLightCount = 50;
    static constexpr int MaxLightCount = 5000;     // Also never more than the pass's MaxLights()

    void UpdateShadowVolume();
    void ChangeLightCount(int change);
    void StartBenchmark();
    void UpdateBenchmark(float elapsedSeconds);
    bool IsBenchmarking() const { return benchmarkStage >= 0; }
    void DrawBenchmarkStatus();
    void DrawTouchGUI();
    const char* PassTimesText() const;
    void DrawShadowMapThumbnail(Rectangle target);

    FlyThroughCamera* pMainCamera = nullptr;
    Vector3 sunDirection = {};                     // Direction sunlight travels (normalized)
    static constexpr Color SunColor = { 255, 244, 225, 255 };  // Full-strength sun color
    float sunIntensity = 0.35f;                    // 0..1 scale on SunColor, adjusted with [-]/[=]
    int objectCount = 0;                           // Normal-mapped wells and heads in the scene

    static Color ScaleColor(Color color, float scale)
    {
        return Color{ (unsigned char)(color.r*scale), (unsigned char)(color.g*scale),
                      (unsigned char)(color.b*scale), color.a };
    }
    Demo7DeferredRenderPass* deferredPass = nullptr;
    LitDepthRenderPass* shadowPass = nullptr;   // Knight library PCF shadow map pass

    struct Spinner
    {
        SceneActor* actor = nullptr;
        Vector3 degreesPerSecond = {};
    };
    std::vector<Spinner> spinners;
    std::vector<Texture2D> sharedTextures;      // Shared by the models, unloaded by the demo
    Shader depthViewShader = {};                // Shows the shadow map's depth as grayscale
    GpuTimer gpuTimer;                          // GPU time per pass, shown on the HUD

    // [B] benchmark: the lights freeze at one fixed moment, then each stage warms up and
    // averages its timings over a fixed window. Results go to the log (console, logcat or the
    // browser console), so runs on different platforms and code versions can be compared.
    struct BenchmarkStage
    {
        const char* name;
        Demo7DeferredRenderPass::Mode mode;
        bool lightCulling;
        bool profiling;     // Off = frame time without GpuTimer draining the GPU between passes
    };
    static constexpr int BenchmarkStageCount = 5;
    static const BenchmarkStage BenchmarkStages[BenchmarkStageCount];
    static constexpr float BenchmarkWarmup = 1.5f;      // Seconds before a stage starts measuring
    static constexpr float BenchmarkMeasure = 4.0f;     // Seconds a stage measures
    static constexpr float BenchmarkLightTime = 20.0f;  // Animation moment the lights are frozen at
    enum BenchmarkValue { BenchFrame, BenchShadow, BenchGeometry, BenchLighting, BenchForward, BenchValueCount };
    float benchmarkAutoStart = -1.0f;           // Seconds until KNIGHT_BENCHMARK starts it; -1 = never
    bool benchmarkExitWhenDone = false;         // KNIGHT_BENCHMARK=exit quits after the results
    int benchmarkStage = -1;                    // -1 when no benchmark is running
    float benchmarkClock = 0.0f;                // Seconds into the current stage
    int benchmarkFrames = 0;                    // Frames measured in the current stage
    double benchmarkSums[BenchValueCount] = {};
    struct
    {
        Demo7DeferredRenderPass::Mode mode = Demo7DeferredRenderPass::Shaded;
        bool lightCulling = true;
        bool paused = false;
        bool profiling = true;
        float animationTime = 0.0f;
    } benchmarkSaved;                           // State restored when the benchmark ends
};
