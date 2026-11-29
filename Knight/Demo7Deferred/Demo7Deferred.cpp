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

    // Stone wall color + tangent-space normal map from Demo6NormalMap, shared by every model.
    const auto loadSharedTexture = [&](const char* file) {
        Texture2D texture = LoadTextureForPlatform((Config.ResourcesBasePath + file).c_str());
        if (texture.id == 0) return texture;
        GenTextureMipmaps(&texture);  // Mipmapped normals avoid sparkling bumps in the distance
        SetTextureFilter(texture, TEXTURE_FILTER_TRILINEAR);
        sharedTextures.push_back(texture);
        return texture;
    };
    const Texture2D stoneColor = loadSharedTexture("textures/stonewall.png");
    const Texture2D stoneNormals = loadSharedTexture("textures/stonewall_n.png");

    // Gives every material the stone textures and every mesh the tangents normal mapping needs.
    const auto applyStoneMaterial = [&](ModelComponent* modelComponent) {
        Model* model = modelComponent->GetModel();
        for (int i = 0; i < model->materialCount; ++i)
        {
            model->materials[i].maps[MATERIAL_MAP_DIFFUSE].texture = stoneColor;
            model->materials[i].maps[MATERIAL_MAP_NORMAL].texture = stoneNormals;
        }
        for (int i = 0; i < model->meshCount; ++i)
            GenMeshTangents(&model->meshes[i]);
        modelComponent->castShadow = Component::eShadowCastingType::Shadow;
        modelComponent->receiveShadow = true;
    };

    SceneActor* floor = _Scene->CreateSceneObject<SceneActor>("Floor");
    floor->Position = Vector3{ 0.0f, -0.5f, 0.0f };
    ModelComponent* floorModel = floor->CreateAndAddComponent<ModelComponent>();
    // A plane, not a thin cube: LoadFromMesh smooths normals, which bends a thin cube's
    // top-face normals toward its edges and shades the floor with a gradient.
    // 140x140 world: tile the wood texture 10x10 so planks keep their original size.
    Mesh floorMesh = GenMeshPlane(FloorSize, FloorSize, 1, 1);
    for (int i = 0; i < floorMesh.vertexCount*2; ++i) floorMesh.texcoords[i] *= FloorSize/14.0f;
    UpdateMeshBuffer(floorMesh, 1, floorMesh.texcoords, floorMesh.vertexCount*2*sizeof(float), 0);
    floorModel->LoadFromMesh(floorMesh, (Config.ResourcesBasePath + "textures/P8.png").c_str());
    floorModel->receiveShadow = true;
    Texture2D& floorTexture = floorModel->GetModel()->materials[0].maps[MATERIAL_MAP_DIFFUSE].texture;
    GenTextureMipmaps(&floorTexture);  // Distant planks would shimmer without mipmaps
    SetTextureFilter(floorTexture, TEXTURE_FILTER_TRILINEAR);
    SetTextureWrap(floorTexture, TEXTURE_WRAP_REPEAT);

    // Keep the geometry and camera identical when switching lighting paths.
    // Four stone wells (well.obj from Demo6NormalMap) slowly turn so their shadows sweep the floor.
    const Vector3 wellPositions[] = {
        { -3.6f, -0.5f, -3.2f }, { 3.6f, -0.5f, -3.2f }, { -3.6f, -0.5f, 3.2f }, { 3.6f, -0.5f, 3.2f }
    };
    for (int i = 0; i < 4; ++i)
    {
        SceneActor* well = _Scene->CreateSceneObject<SceneActor>(TextFormat("Well %d", i + 1));
        well->Position = wellPositions[i];
        well->Scale = Vector3{ 0.35f, 0.35f, 0.35f };
        well->Rotation.y = i*40.0f;
        ModelComponent* wellModel = well->CreateAndAddComponent<ModelComponent>();
        wellModel->Load3DModel((Config.ResourcesBasePath + "models/obj/well.obj").c_str());
        applyStoneMaterial(wellModel);
        spinners.push_back({ well, Vector3{ 0.0f, i % 2 == 0 ? 12.0f : -12.0f, 0.0f } });
    }

    // Animated Suzanne heads (suzanne.m3d from Demo6NormalMap) in the middle, also turning.
    const Vector3 headPositions[] = { { -1.6f, 0.6f, 0.0f }, { 1.6f, 0.6f, 0.0f }, { 0.0f, 0.6f, -1.8f } };
    for (int i = 0; i < 3; ++i)
    {
        SceneActor* head = _Scene->CreateSceneObject<SceneActor>(TextFormat("Suzanne %d", i + 1));
        head->Position = headPositions[i];
        head->Rotation.y = i*120.0f;
        ModelComponent* headModel = head->CreateAndAddComponent<ModelComponent>();
        headModel->Load3DModel((Config.ResourcesBasePath + "models/m3d/suzanne.m3d").c_str());
        headModel->SetAnimation(10);
        applyStoneMaterial(headModel);
        spinners.push_back({ head, Vector3{ 0.0f, 20.0f, 0.0f } });
    }

    // Scatter more normal-mapped wells and heads across the large floor to explore with the camera.
    // Rejection sampling keeps them apart and out of the original cluster in the middle.
    std::mt19937 random(7);
    const float halfExtent = FloorSize*0.5f - 4.0f;
    std::uniform_real_distribution<float> coordinate(-halfExtent, halfExtent);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<Vector2> placed = { { 0.0f, 0.0f } };
    const auto findSpot = [&](Vector2& spot) {
        for (int attempt = 0; attempt < 200; ++attempt)
        {
            spot = { coordinate(random), coordinate(random) };
            bool clear = Vector2Length(spot) > 9.0f;
            for (size_t i = 1; clear && i < placed.size(); ++i)
                clear = Vector2Distance(spot, placed[i]) > 6.0f;
            if (clear) { placed.push_back(spot); return true; }
        }
        return false;
    };
    const int extraWells = 26;
    const int extraHeads = 14;
    for (int i = 0; i < extraWells + extraHeads; ++i)
    {
        Vector2 spot;
        if (!findSpot(spot)) break;
        const bool isWell = i < extraWells;
        SceneActor* actor = _Scene->CreateSceneObject<SceneActor>(
            TextFormat(isWell ? "Outer Well %d" : "Outer Suzanne %d", i + 1));
        actor->Rotation.y = unit(random)*360.0f;
        ModelComponent* model = actor->CreateAndAddComponent<ModelComponent>();
        if (isWell)
        {
            const float scale = 0.28f + 0.17f*unit(random);
            actor->Scale = Vector3{ scale, scale, scale };
            actor->Position = Vector3{ spot.x, -0.5f, spot.y };
            model->Load3DModel((Config.ResourcesBasePath + "models/obj/well.obj").c_str());
        }
        else
        {
            const float scale = 0.8f + 0.6f*unit(random);
            actor->Scale = Vector3{ scale, scale, scale };
            actor->Position = Vector3{ spot.x, -0.5f + 1.1f*scale, spot.y };
            model->Load3DModel((Config.ResourcesBasePath + "models/m3d/suzanne.m3d").c_str());
            model->SetAnimation(10);
        }
        applyStoneMaterial(model);
        if (i % 3 == 0)
            spinners.push_back({ actor, Vector3{ 0.0f, (unit(random) - 0.5f)*40.0f, 0.0f } });
    }

    // Knight library shadow-map pass. Covering the whole 140x140 world with one 2048 map would
    // give 7 cm texels; instead a ShadowRange-wide box follows the camera (2 cm texels) and
    // shadows fade out at its edge. See UpdateShadowVolume().
    sunDirection = Vector3Normalize(Vector3Subtract(sun.target, sun.position));
    shadowPass = new LitDepthRenderPass();
    shadowPass->ShadowExtent = ShadowRange;
    shadowPass->ShadowNear = 1.0f;
    shadowPass->ShadowFar = SunDistance*2.0f;
    shadowPass->Create(_Scene);
    UpdateShadowVolume();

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
        if (IsKeyPressed(KEY_N)) deferredPass->ToggleNormalMapping();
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

// Centers the sun's orthographic shadow box on what the camera is looking at.
// The center is snapped to whole shadow-map texels in light space: moving the box by
// fractions of a texel would resample the scene differently each frame and make
// shadow edges shimmer while the camera moves.
void Demo7Deferred::UpdateShadowVolume()
{
    if (pMainCamera == nullptr || shadowPass == nullptr) return;
    const Camera3D* camera = pMainCamera->GetCamera3D();

    // Shift the box a quarter of its width past the camera target, where most of the view is.
    Vector3 viewForward = Vector3Subtract(camera->target, camera->position);
    viewForward.y = 0.0f;
    if (Vector3LengthSqr(viewForward) > 0.0001f) viewForward = Vector3Normalize(viewForward);
    Vector3 center = Vector3Add(camera->target, Vector3Scale(viewForward, ShadowRange*0.25f));
    center.y = 0.0f;

    // Light space has a fixed orientation (the sun never rotates), so snapping the
    // center's light-space x/y to the texel grid keeps every texel at a stable world spot.
    const Matrix lightView = MatrixLookAt(Vector3Zero(), sunDirection, Vector3{ 0.0f, 1.0f, 0.0f });
    const float texelSize = ShadowRange/(float)shadowPass->shadowMapResolution;
    Vector3 lightSpace = Vector3Transform(center, lightView);
    lightSpace.x = floorf(lightSpace.x/texelSize)*texelSize;
    lightSpace.y = floorf(lightSpace.y/texelSize)*texelSize;
    center = Vector3Transform(lightSpace, MatrixInvert(lightView));

    LightData& sun = _Scene->Lights[DeferredRenderPass::SunLightIndex];
    sun.target = center;
    sun.position = Vector3Subtract(center, Vector3Scale(sunDirection, SunDistance));
    sun.dirty = true;
}

void Demo7Deferred::DrawOffscreen()
{
    // Render the sun's shadow map before the G-buffer and lighting passes read it.
    if (shadowPass == nullptr) return;
    UpdateShadowVolume();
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
    DrawText(TextFormat("[N] normal mapping: %s",
        deferredPass != nullptr && deferredPass->IsNormalMapping() ? "ON" : "OFF"), 10, 168, 24, RAYWHITE);
    DrawText(TextFormat("Arrow keys move  |  right-drag turn  |  wheel zoom  |  shadows within %.0f units of view",
        ShadowRange*0.5f), 10, 198, 24, RAYWHITE);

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
    Input.AddKeyButton(KEY_N, "NMAP", TouchButtonAnchor::TopRight);
}
