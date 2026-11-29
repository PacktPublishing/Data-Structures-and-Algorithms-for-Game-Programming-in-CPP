#include "Demo7Deferred.h"

#include "rlgl.h"

#include <cmath>
#include <random>

int main(int argc, char* argv[])
{
    Demo7Deferred demo;
    demo.Start();
    demo.GameLoop();
    return 0;
}

void Demo7Deferred::Start()
{
    __super::Start();
    Config.ShowFPS = true;
    SetTargetFPS(0);

    pMainCamera = _Scene->CreateSceneObject<FlyThroughCamera>("Main Camera");
    pMainCamera->SetUp(Vector3{ 0.0f, 1.0f, 0.0f }, 12.0f, 45.0f, 25.0f, 60.0f, CAMERA_PERSPECTIVE);

    // Directional sun light. It casts the PCF shadow; the 100 point lights stay unshadowed fill lights.
    LightData& sun = _Scene->Lights[DeferredRenderPass::SunLightIndex];
    sun.enabled = true;
    sun.type = 0;  // directional
    sun.position = Vector3{ 7.0f, 14.0f, 5.0f };
    sun.target = Vector3{ 0.0f, 0.0f, 0.0f };
    sun.color = Color{ 255, 244, 225, 255 };
    sun.dirty = true;

    // Load a handful of textures once and share them between the models at random.
    std::mt19937 random(2024);
    const char* textureFiles[] = {
        "textures/P4.png", "textures/P9.png", "textures/P10.png", "textures/P11.png",
        "textures/P12.png", "textures/P13.png", "textures/P14.png", "textures/stonewall.png",
        "textures/demoart.png", "textures/lake.png", "models/obj/wall_diffuse.png"
    };
    for (const char* file : textureFiles)
    {
        Texture2D texture = LoadTextureForPlatform((Config.ResourcesBasePath + file).c_str());
        if (texture.id == 0) continue;
        SetTextureFilter(texture, TEXTURE_FILTER_BILINEAR);
        sharedTextures.push_back(texture);
    }
    std::uniform_int_distribution<size_t> pickTexture(0, sharedTextures.empty() ? 0 : sharedTextures.size() - 1);
    const auto applyRandomTexture = [&](ModelComponent* model) {
        if (sharedTextures.empty()) return;
        model->GetModel()->materials[0].maps[MATERIAL_MAP_DIFFUSE].texture = sharedTextures[pickTexture(random)];
    };
    std::uniform_real_distribution<float> spinSpeed(-60.0f, 60.0f);

    SceneActor* floor = _Scene->CreateSceneObject<SceneActor>("Floor");
    floor->Position = Vector3{ 0.0f, -0.55f, 0.0f };
    ModelComponent* floorModel = floor->CreateAndAddComponent<ModelComponent>();
    floorModel->LoadFromMesh(GenMeshCube(14.0f, 0.1f, 14.0f),
        (Config.ResourcesBasePath + "textures/P8.png").c_str());
    floorModel->receiveShadow = true;

    const Vector3 positions[] = {
        { 0.0f, 0.0f, 0.0f }, { -2.5f, 0.0f, -2.0f }, { 2.5f, 0.0f, -2.0f },
        { -2.5f, 0.0f, 2.0f }, { 2.5f, 0.0f, 2.0f }
    };
    for (int i = 0; i < 5; ++i)
    {
        SceneActor* cube = _Scene->CreateSceneObject<SceneActor>(TextFormat("Cube %d", i + 1));
        cube->Position = positions[i];
        cube->Rotation.y = i * 18.0f;
        ModelComponent* cubeModel = cube->CreateAndAddComponent<ModelComponent>();
        cubeModel->LoadFromMesh(GenMeshCube(1.0f, 1.0f + 0.35f * i, 1.0f));
        applyRandomTexture(cubeModel);
        cubeModel->castShadow = Component::eShadowCastingType::Shadow;
        cubeModel->receiveShadow = true;
        // Cubes spin around their vertical axis so their shadows sweep across the floor.
        spinners.push_back({ cube, Vector3{ 0.0f, 25.0f + 12.0f*i, 0.0f } });
    }

    // Keep the geometry and camera identical when switching lighting paths.
    // A sparse 4x4 grid of rings floats above the cubes, so their shadows fall
    // cleanly onto the cubes and the floor instead of into a pile of geometry.
    for (int z = 0; z < 4; ++z)
    {
        for (int x = 0; x < 4; ++x)
        {
            const int index = z*4 + x;
            SceneActor* ring = _Scene->CreateSceneObject<SceneActor>(TextFormat("Ring %d", index));
            ring->Position = Vector3{ -4.5f + x*3.0f, 2.0f + 0.4f*(index%3), -4.5f + z*3.0f };
            ring->Rotation = Vector3{ 25.0f + 17.0f*(index%7), 31.0f*(index%11), 0.0f };
            ModelComponent* ringModel = ring->CreateAndAddComponent<ModelComponent>();
            ringModel->LoadFromMesh(GenMeshTorus(0.36f, 1.45f, 32, 32));
            applyRandomTexture(ringModel);
            ringModel->castShadow = Component::eShadowCastingType::Shadow;
            ringModel->receiveShadow = true;
            // Every other ring tumbles; the rest stay put as a stable reference.
            if (index % 2 == 0)
                spinners.push_back({ ring, Vector3{ spinSpeed(random), spinSpeed(random), 0.0f } });
        }
    }

    // Knight library shadow-map pass. A tight orthographic volume around the
    // 14x14 floor keeps shadow texels small (about 1 cm) and depth precise.
    shadowPass = new LitDepthRenderPass();
    shadowPass->ShadowExtent = 22.0f;
    shadowPass->ShadowNear = 2.0f;
    shadowPass->ShadowFar = 40.0f;
    shadowPass->Create(_Scene);

#if !defined(PLATFORM_WEB) && !defined(PLATFORM_ANDROID)
    // Depth textures only fill the red channel; copy it to RGB so the thumbnail reads as grayscale.
    depthViewShader = LoadShaderFromMemory(nullptr,
        "#version 330\n"
        "in vec2 fragTexCoord;\n"
        "uniform sampler2D texture0;\n"
        "out vec4 finalColor;\n"
        "void main() { finalColor = vec4(vec3(texture(texture0, fragTexCoord).r), 1.0); }\n");
#endif

    deferredPass = new DeferredRenderPass();
    deferredPass->SetShadowSource(shadowPass);
    if (!deferredPass->Create(_Scene, Display::Width(), Display::Height()))
    {
        TraceLog(LOG_ERROR, "DEFERRED: Could not create the deferred render pass");
        ExitGameLoop();
    }
}

void Demo7Deferred::Update(float elapsedSeconds)
{
    if (deferredPass != nullptr)
    {
        if (IsKeyPressed(KEY_ONE)) deferredPass->SetMode(DeferredRenderPass::Position);
        if (IsKeyPressed(KEY_TWO)) deferredPass->SetMode(DeferredRenderPass::Normal);
        if (IsKeyPressed(KEY_THREE)) deferredPass->SetMode(DeferredRenderPass::Albedo);
        if (IsKeyPressed(KEY_FOUR)) deferredPass->SetMode(DeferredRenderPass::Shaded);
        if (IsKeyPressed(KEY_FIVE)) deferredPass->SetMode(DeferredRenderPass::Forward);
        if (IsKeyPressed(KEY_SIX)) deferredPass->SetMode(DeferredRenderPass::ShadowOnly);
        if (IsKeyPressed(KEY_SPACE)) deferredPass->TogglePause();
        if (IsKeyPressed(KEY_M)) deferredPass->ToggleMarkers();
        deferredPass->Advance(elapsedSeconds);

        if (!deferredPass->IsPaused())
        {
            for (Spinner& spinner : spinners)
            {
                Vector3& rotation = spinner.actor->Rotation;
                rotation = Vector3Add(rotation, Vector3Scale(spinner.degreesPerSecond, elapsedSeconds));
                rotation.x = fmodf(rotation.x, 360.0f);
                rotation.y = fmodf(rotation.y, 360.0f);
                rotation.z = fmodf(rotation.z, 360.0f);
            }
        }
    }
    __super::Update(elapsedSeconds);
}

void Demo7Deferred::DrawOffscreen()
{
    // Render the sun's shadow map before the G-buffer and lighting passes read it.
    if (shadowPass == nullptr) return;
    shadowPass->BeginScene();
    shadowPass->Render();
    shadowPass->EndScene();
}

void Demo7Deferred::DrawFrame()
{
    if (deferredPass == nullptr) return;
    deferredPass->BeginScene();
    deferredPass->Render();
    deferredPass->EndScene();
}

void Demo7Deferred::DrawGUI()
{
    DrawText("G-buffer: [1] position  [2] normal  [3] albedo", 10, 48, 24, RAYWHITE);
    DrawText(TextFormat("%d moving point lights  |  [4] deferred  [5] forward  [Space] pause motion",
        DeferredRenderPass::LightCount), 10, 78, 24, RAYWHITE);
    DrawText(TextFormat("[M] toggle light markers  |  %.2f ms/frame (uncapped)", GetFrameTime()*1000.0f),
        10, 108, 24, RAYWHITE);
    DrawText("Sun light casts a PCF shadow  |  [6] shadow visibility", 10, 138, 24, RAYWHITE);

    if (shadowPass != nullptr)
    {
        // Render textures are stored bottom-up, so flip the source rectangle.
        const Texture2D& shadowMap = shadowPass->ShadowMaps[DeferredRenderPass::SunLightIndex].depth;
        const float size = 256.0f;
        const Rectangle source = { 0.0f, 0.0f, (float)shadowMap.width, -(float)shadowMap.height };
        const Rectangle target = { SCREEN_WIDTH - size - 16.0f, SCREEN_HEIGHT - size - 56.0f, size, size };
        if (depthViewShader.id != 0) BeginShaderMode(depthViewShader);
        DrawTexturePro(shadowMap, source, target, Vector2{ 0.0f, 0.0f }, 0.0f, WHITE);
        if (depthViewShader.id != 0) EndShaderMode();
        DrawRectangleLinesEx(target, 2.0f, GRAY);
        DrawText("Sun shadow map", (int)target.x, (int)target.y - 26, 20, RAYWHITE);
    }
    DrawText(deferredPass != nullptr ? deferredPass->ModeName() : "", 10, SCREEN_HEIGHT - 42, 26, LIME);
}

void Demo7Deferred::OnConfigKnightApp()
{
    Config.WindowTitle = "Knight - Deferred Rendering";
    Config.EnableDefaultLight = false;
    Config.EnableDefaultRenderPasses = false;
}

void Demo7Deferred::OnCreateDefaultResources()
{
    _Font = LoadFontEx((Config.ResourcesBasePath + "fonts/sparky.ttf").c_str(), 32, nullptr, 0);
}

void Demo7Deferred::OnReleaseDefaultResources()
{
    if (deferredPass != nullptr)
    {
        deferredPass->Release();
        delete deferredPass;
        deferredPass = nullptr;
    }
    if (shadowPass != nullptr)
    {
        shadowPass->Release();
        delete shadowPass;
        shadowPass = nullptr;
    }
    // raylib's UnloadModel leaves material textures alone, so the shared ones are freed here.
    for (Texture2D& texture : sharedTextures) UnloadTexture(texture);
    sharedTextures.clear();
    if (depthViewShader.id != 0 && depthViewShader.id != rlGetShaderIdDefault()) UnloadShader(depthViewShader);
    depthViewShader = {};
}

void Demo7Deferred::OnDisplayChange(const DisplayInfo& previous)
{
    if (deferredPass != nullptr) deferredPass->Resize(Display::Width(), Display::Height());
}

void Demo7Deferred::OnConfigureInput()
{
    Input.AddKeyButton(KEY_ONE, "POS", TouchButtonAnchor::TopRight);
    Input.AddKeyButton(KEY_TWO, "NRM", TouchButtonAnchor::TopRight);
    Input.AddKeyButton(KEY_THREE, "ALB", TouchButtonAnchor::TopRight);
    Input.AddKeyButton(KEY_FOUR, "DEFERRED", TouchButtonAnchor::TopRight);
    Input.AddKeyButton(KEY_SIX, "SHADOW", TouchButtonAnchor::TopRight);
}
