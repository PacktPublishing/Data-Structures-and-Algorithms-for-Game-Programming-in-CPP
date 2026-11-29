#pragma once

#include "Knight.h"
#include "DeferredRenderPass.h"

class Demo7Deferred : public Knight
{
public:
    void Start() override;

protected:
    void Update(float elapsedSeconds) override;
    void DrawFrame() override;
    void DrawGUI() override;
    void OnConfigKnightApp() override;
    void OnCreateDefaultResources() override;
    void OnReleaseDefaultResources() override;
    void OnDisplayChange(const DisplayInfo& previous) override;
    void OnConfigureInput() override;

private:
    FlyThroughCamera* pMainCamera = nullptr;
    DeferredRenderPass* deferredPass = nullptr;
};
