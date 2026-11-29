#include "Demo7Deferred.h"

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

    SceneActor* floor = _Scene->CreateSceneObject<SceneActor>("Floor");
    floor->Position = Vector3{ 0.0f, -0.55f, 0.0f };
    ModelComponent* floorModel = floor->CreateAndAddComponent<ModelComponent>();
    floorModel->LoadFromMesh(GenMeshCube(14.0f, 0.1f, 14.0f),
        (Config.ResourcesBasePath + "textures/P8.png").c_str());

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
        cubeModel->LoadFromMesh(GenMeshCube(1.0f, 1.0f + 0.35f * i, 1.0f),
            (Config.ResourcesBasePath + "models/obj/wall_diffuse.png").c_str());
    }

    // Keep the geometry and camera identical when switching lighting paths.
    // The holes in the toruses expose additional layers of geometry behind them.
    for (int z = -5; z <= 5; ++z)
    {
        for (int x = -5; x <= 5; ++x)
        {
            const int index = (z + 5)*11 + x + 5;
            SceneActor* ring = _Scene->CreateSceneObject<SceneActor>(TextFormat("Ring %d", index));
            ring->Position = Vector3{ x*1.1f, 0.35f + 0.38f*(index%5), z*1.1f };
            ring->Rotation = Vector3{ 25.0f + 17.0f*(index%7), 31.0f*(index%11), 0.0f };
            ring->CreateAndAddComponent<ModelComponent>()->LoadFromMesh(GenMeshTorus(0.36f, 1.45f, 32, 32));
        }
    }

    deferredPass = new DeferredRenderPass();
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
        if (IsKeyPressed(KEY_SPACE)) deferredPass->TogglePause();
        if (IsKeyPressed(KEY_M)) deferredPass->ToggleMarkers();
        deferredPass->Advance(elapsedSeconds);
    }
    __super::Update(elapsedSeconds);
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
    if (deferredPass == nullptr) return;
    deferredPass->Release();
    delete deferredPass;
    deferredPass = nullptr;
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
}
