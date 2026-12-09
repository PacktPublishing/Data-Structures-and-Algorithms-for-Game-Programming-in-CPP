#pragma once

#include "Knight.h"
#include "DeferredRenderPass.h"

#include <vector>

// inherit from Knight's DeferredRenderPass
// - a forward rendering view of the same scene and lights, to compare against deferred
// - the point lights as fireflies: they fly across the floor, half of them in a swarm that
//   stays ahead of the camera
class Demo7DeferredRenderPass : public DeferredRenderPass
{
public:
    // The demo's views, in key order 1-7. All but Forward are DeferredRenderPass views with the
    // same values.
    enum Mode { Position, Normal, Albedo, Shaded, Forward, ShadowOnly, LightHeatmap };

    static constexpr int DefaultLightCount = 200;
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
    static constexpr float LightRadius = 6.0f;       // Point lights fade to zero at this distance
    // With varied sizes on, each light's radius is between these instead.
    static constexpr float LightMinRadius = 4.0f;
    static constexpr float LightMaxRadius = 8.0f;

    // Replaces Lights with count fireflies (rounded down to an even number, so half can follow
    // the camera). The same count always gives the same lights.
    void SetFireflyCount(int count);
    int CameraLightCount() const { return (int)Lights.size()/2; }
    // Off: every light has LightRadius. On: radii vary between LightMinRadius and LightMaxRadius.
    // The tiled culling follows each light's own radius either way.
    void SetVariedLightSizes(bool value);
    bool HasVariedLightSizes() const { return variedLightSizes; }

    void SetMode(Mode value);
    Mode GetMode() const { return mode; }
    bool IsForwardAvailable() const { return forwardShader.id != 0; }
    // Times the forward view as this GpuTimer phase (on the timer given to SetGpuTimer).
    void SetForwardGpuPhase(int phase) { forwardPhase = phase; }
    const char* ViewName() const override;

    // Firefly animation clock.
    void Advance(float seconds) { if (!paused) time += seconds; }
    void TogglePause() { paused = !paused; }
    void SetPaused(bool value) { paused = value; }
    bool IsPaused() const { return paused; }
    // Setting the clock poses every light as at that moment.
    float AnimationTime() const { return time; }
    void SetAnimationTime(float seconds) { time = seconds; }

protected:
    void OnUpdateLights() override;
    bool LoadExtraShaders() override;
    void UnloadExtraShaders() override;
    bool RenderAlternatePath() override;

private:
    // Per-firefly flight parameters, parallel to Lights.
    struct Firefly
    {
        Vector3 home = {};          // Start position (relative to the swarm centre for camera fireflies)
        Vector2 velocity = {};      // Ground-plane travel velocity
        Vector3 phase = {};
        Vector3 speed = {};
    };

    void ApplyLightSizes();

    std::vector<Firefly> fireflies;
    bool variedLightSizes = false;
    Shader forwardShader = {};      // def_lighting.fs with FORWARD_PASS; id 0 if it failed to build
    int forwardPhase = -1;
    Mode mode = Shaded;
    float time = 0.0f;
    bool paused = false;
};
