#include "Demo7Deferred.h"
#include "GpuCaps.h"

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
    pMainCamera->SetUp(Vector3{ 0.0f, 2.0f, 0.0f }, 24.0f, 45.0f, 25.0f, 60.0f, CAMERA_PERSPECTIVE);

    // Directional sun light. It casts the PCF shadow; the 100 point lights stay unshadowed fill lights.
    LightData& sun = _Scene->Lights[DeferredRenderPass::SunLightIndex];
    sun.enabled = true;
    sun.type = 0;  // directional
    sun.position = Vector3{ 7.0f, 14.0f, 5.0f };
    sun.target = Vector3{ 0.0f, 0.0f, 0.0f };
    sun.color = ScaleColor(SunColor, sunIntensity);  // Dimmed so the moving point lights stand out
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
    // Normal-mapped wells (well.obj) and animated Suzanne heads (suzanne.m3d) from Demo6NormalMap,
    // spread evenly but randomly: the floor is split into ObjectCellSize cells and each cell gets
    // one object at a random spot inside it (a jittered grid), so there are no clumps or gaps.
    std::mt19937 random(7);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const int cellsPerSide = (int)(FloorSize/ObjectCellSize);
    const float gridStart = -0.5f*cellsPerSide*ObjectCellSize;
    const float margin = 0.3f*ObjectCellSize;   // Keeps neighbours in adjacent cells from touching
    for (int cz = 0; cz < cellsPerSide; ++cz)
    {
        for (int cx = 0; cx < cellsPerSide; ++cx)
        {
            const Vector2 spot = {
                gridStart + cx*ObjectCellSize + margin + unit(random)*(ObjectCellSize - 2.0f*margin),
                gridStart + cz*ObjectCellSize + margin + unit(random)*(ObjectCellSize - 2.0f*margin)
            };
            const bool isWell = unit(random) < 0.65f;
            // 2.5x the earlier sizes: wells 0.7..1.1 (about 4-6 units tall), heads 2.0..3.5.
            const float scale = isWell ? 0.7f + 0.4f*unit(random) : 2.0f + 1.5f*unit(random);
            SceneActor* actor = _Scene->CreateSceneObject<SceneActor>(
                TextFormat(isWell ? "Well %d" : "Suzanne %d", objectCount + 1));
            actor->Scale = Vector3{ scale, scale, scale };
            actor->Rotation.y = unit(random)*360.0f;
            ModelComponent* model = actor->CreateAndAddComponent<ModelComponent>();
            if (isWell)
            {
                actor->Position = Vector3{ spot.x, -0.5f, spot.y };
                model->Load3DModel((Config.ResourcesBasePath + "models/obj/well.obj").c_str());
            }
            else
            {
                actor->Position = Vector3{ spot.x, -0.5f + 1.1f*scale, spot.y };  // Rest on the floor
                model->Load3DModel((Config.ResourcesBasePath + "models/m3d/suzanne.m3d").c_str());
                model->SetAnimation(10);
            }
            applyStoneMaterial(model);
            ++objectCount;
            // A third of them turn slowly so their shadows sweep the floor.
            if (unit(random) < 0.33f)
                spinners.push_back({ actor, Vector3{ 0.0f, (unit(random) - 0.5f)*30.0f, 0.0f } });
        }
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

    // Depth textures only fill the red channel; copy it to RGB so the thumbnail reads as grayscale.
    // It pairs with raylib's default vertex shader, which is GLSL 330 on desktop and GLSL ES 100
    // on Android (see RL_DEFAULT_SHADER_GLSL100), so the fragment shader must match that version.
    const bool gles = rlGetVersion() == RL_OPENGL_ES_20 || rlGetVersion() == RL_OPENGL_ES_30;
    depthViewShader = LoadShaderFromMemory(nullptr, gles
        ? "#version 100\n"
          "precision mediump float;\n"
          "varying vec2 fragTexCoord;\n"
          "uniform sampler2D texture0;\n"
          "void main() { gl_FragColor = vec4(vec3(texture2D(texture0, fragTexCoord).r), 1.0); }\n"
        : "#version 330\n"
          "in vec2 fragTexCoord;\n"
          "uniform sampler2D texture0;\n"
          "out vec4 finalColor;\n"
          "void main() { finalColor = vec4(vec3(texture(texture0, fragTexCoord).r), 1.0); }\n");

    deferredPass = new DeferredRenderPass();
    // Each point light takes two uniform vectors in the lighting shader. Drivers often accept
    // more than the limit they report, so all 200 lights are tried first; only if the shaders
    // fail to link does Create() fall back to what the reported limit allows (half of the
    // lights always follow the camera).
    const int uniformVectors = GpuCaps::MaxFragmentUniformVectors();
    const int reportedFit = DeferredRenderPass::LightCountForUniformVectors(uniformVectors);
    deferredPass->SetLightCount(DeferredRenderPass::MaxLightCount, reportedFit);
    TraceLog(LOG_INFO, "DEFERRED: GPU reports %d fragment uniform vectors (room for %d point lights); trying %d",
        uniformVectors, reportedFit, DeferredRenderPass::MaxLightCount);
    deferredPass->SetShadowSource(shadowPass);
    deferredPass->SetGpuTimer(&gpuTimer);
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
        if (IsKeyPressed(KEY_SEVEN)) deferredPass->SetMode(DeferredRenderPass::LightHeatmap);
        if (IsKeyPressed(KEY_C)) deferredPass->ToggleLightCulling();
        // [-] / [=] dim or brighten the sun in 5% steps
        if (IsKeyPressed(KEY_MINUS)) sunIntensity = Clamp(sunIntensity - 0.05f, 0.0f, 1.0f);
        if (IsKeyPressed(KEY_EQUAL)) sunIntensity = Clamp(sunIntensity + 0.05f, 0.0f, 1.0f);
        if (IsKeyPressed(KEY_SPACE)) deferredPass->TogglePause();
        if (IsKeyPressed(KEY_M)) deferredPass->ToggleMarkers();
        if (IsKeyPressed(KEY_N)) deferredPass->ToggleNormalMapping();
        // [T] toggles per-pass profiling; it drains the GPU between passes, which lowers the frame rate.
        if (IsKeyPressed(KEY_T)) gpuTimer.SetEnabled(!gpuTimer.IsEnabled());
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
    sun.color = ScaleColor(SunColor, sunIntensity);
    sun.dirty = true;
}

void Demo7Deferred::DrawOffscreen()
{
    // Render the sun's shadow map before the G-buffer and lighting passes read it.
    if (shadowPass == nullptr) return;
    UpdateShadowVolume();
    gpuTimer.Begin(GpuTimer::Shadow);
    shadowPass->BeginScene();
    shadowPass->Render();
    shadowPass->EndScene();
    gpuTimer.End();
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
    if (Input.Profile() == InputProfile::Touch)
    {
        DrawTouchGUI();
        return;
    }
    DrawText("G-buffer: [1] position  [2] normal  [3] albedo", 10, 48, 24, RAYWHITE);
    DrawText(TextFormat("%d moving point lights  |  [4] deferred  [5] forward  [Space] pause motion",
        (deferredPass != nullptr ? deferredPass->LightCount() : 0)), 10, 78, 24, RAYWHITE);
    DrawText(TextFormat("[M] toggle light markers  |  %.2f ms/frame (uncapped)", GetFrameTime()*1000.0f),
        10, 108, 24, RAYWHITE);
    DrawText("Sun light casts a PCF shadow  |  [6] shadow visibility", 10, 138, 24, RAYWHITE);
    DrawText(TextFormat("[N] normal mapping: %s",
        deferredPass != nullptr && deferredPass->IsNormalMapping() ? "ON" : "OFF"), 10, 168, 24, RAYWHITE);
    DrawText(TextFormat("Arrow keys move  |  right-drag turn  |  wheel zoom  |  shadows within %.0f units of view",
        ShadowRange*0.5f), 10, 198, 24, RAYWHITE);
    DrawText(TextFormat("[-]/[=] sun intensity: %d%%  |  %d objects", (int)roundf(sunIntensity*100.0f),
        objectCount), 10, 288, 24, RAYWHITE);

    const float size = 256.0f;
    DrawShadowMapThumbnail(Rectangle{ SCREEN_WIDTH - size - 16.0f, SCREEN_HEIGHT - size - 56.0f, size, size });
    DrawText(deferredPass != nullptr ? deferredPass->ModeName() : "", 10, SCREEN_HEIGHT - 42, 26, LIME);

    const char* gpuLine = gpuTimer.IsEnabled()
        ? TextFormat("[T] %s", PassTimesText())
        : "[T] pass profiling: OFF (frame rate unaffected)";
    DrawText(gpuLine, 10, 228, 24, YELLOW);
    if (deferredPass != nullptr)
    {
        DrawText(deferredPass->IsLightCulling()
            ? TextFormat("[C] tiled light culling: ON (%.1f lights per %dpx tile)  |  [7] light heatmap",
                deferredPass->AverageLightsPerTile(), DeferredRenderPass::TileSize)
            : TextFormat("[C] tiled light culling: OFF (every pixel tests all %d lights)  |  [7] light heatmap",
                deferredPass->LightCount()),
            10, 258, 24, YELLOW);
    }
    gpuTimer.EndFrame();
}

// Touch screens offer only the 1-5 view buttons and camera movement, so the HUD leaves out
// the keyboard-only controls and keeps the numbers.
void Demo7Deferred::DrawTouchGUI()
{
    DrawText(TextFormat("%d moving point lights  |  %d objects  |  %.2f ms/frame",
        (deferredPass != nullptr ? deferredPass->LightCount() : 0), objectCount, GetFrameTime()*1000.0f), 10, 48, 24, RAYWHITE);
    DrawText("Left pad moves  |  drag turns  |  pinch zooms", 10, 78, 24, RAYWHITE);
    DrawText(PassTimesText(), 10, 108, 24, YELLOW);
    if (deferredPass != nullptr && deferredPass->IsLightCulling() && !gpuTimer.IsActive(GpuTimer::Forward))
        DrawText(TextFormat("Tiled light culling: %.1f lights per %dpx tile",
            deferredPass->AverageLightsPerTile(), DeferredRenderPass::TileSize), 10, 138, 24, YELLOW);
    // The bottom-right corner holds buttons, so the thumbnail sits under the text.
    DrawShadowMapThumbnail(Rectangle{ 10.0f, 200.0f, 192.0f, 192.0f });
    DrawText(deferredPass != nullptr ? deferredPass->ModeName() : "", 10, SCREEN_HEIGHT - 42, 26, LIME);
    gpuTimer.EndFrame();
}

// GPU time per pass, measured by GpuTimer (glFinish around each pass).
const char* Demo7Deferred::PassTimesText() const
{
    const auto ms = [&](GpuTimer::Phase phase) { return gpuTimer.Milliseconds(phase); };
    return gpuTimer.IsActive(GpuTimer::Forward)
        ? TextFormat("pass ms:  shadow %.2f  +  forward %.2f  =  %.2f ms",
            ms(GpuTimer::Shadow), ms(GpuTimer::Forward), ms(GpuTimer::Shadow) + ms(GpuTimer::Forward))
        : TextFormat("pass ms:  shadow %.2f  +  G-buffer %.2f  +  lighting %.2f  =  %.2f ms",
            ms(GpuTimer::Shadow), ms(GpuTimer::Geometry), ms(GpuTimer::Lighting),
            ms(GpuTimer::Shadow) + ms(GpuTimer::Geometry) + ms(GpuTimer::Lighting));
}

void Demo7Deferred::DrawShadowMapThumbnail(Rectangle target)
{
    if (shadowPass == nullptr) return;
    // Render textures are stored bottom-up, so flip the source rectangle.
    const Texture2D& shadowMap = shadowPass->ShadowMaps[DeferredRenderPass::SunLightIndex].depth;
    const Rectangle source = { 0.0f, 0.0f, (float)shadowMap.width, -(float)shadowMap.height };
    if (depthViewShader.id != 0) BeginShaderMode(depthViewShader);
    DrawTexturePro(shadowMap, source, target, Vector2{ 0.0f, 0.0f }, 0.0f, WHITE);
    if (depthViewShader.id != 0) EndShaderMode();
    DrawRectangleLinesEx(target, 2.0f, GRAY);
    DrawText("Sun shadow map", (int)target.x, (int)target.y - 26, 20, RAYWHITE);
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
    // Touch screens get only the main views (keys 1-5) and camera movement; every other key
    // control stays keyboard-only. These buttons are not shown on the keyboard/mouse profile.
    Input.AddKeyButton(KEY_ONE, "POS", TouchButtonAnchor::TopRight);
    Input.AddKeyButton(KEY_TWO, "NRM", TouchButtonAnchor::TopRight);
    Input.AddKeyButton(KEY_THREE, "ALB", TouchButtonAnchor::TopRight);
    Input.AddKeyButton(KEY_FOUR, "DEFERRED", TouchButtonAnchor::BottomRight);
    Input.AddKeyButton(KEY_FIVE, "FORWARD", TouchButtonAnchor::BottomRight);
    // FlyThroughCamera moves with the arrow keys; on touch the left pad drives them.
    // Turning (drag in open space) and zoom (pinch) already come through Knight's input.
    Input.AddKeyPad(TouchPad::Left, "Fly", KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT);
}
