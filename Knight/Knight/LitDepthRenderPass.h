#pragma once

#include "Knight.h"

#define SHADOWMAP_RESOLUTION 2048

class LitDepthRenderPass : public SceneRenderPass
{
public:

	LitDepthRenderPass();

	bool Create(Scene* sc) override;
	void Release() override;

	void BeginScene(SceneCamera* cam = NULL) override;
	void Render() override;
	void EndScene() override;
	bool OnAddToRender(Component* pSC, SceneObject* pSO) override;

	std::vector<RenderTexture2D> ShadowMaps;
	int shadowMapResolution = SHADOWMAP_RESOLUTION;

	int ShadowMapsLocs[NUM_MAX_LIGHTS] = { 0 };

	// Light view-projection matrix actually used to render each shadow map.
	// Receivers must use this exact matrix to project into the shadow map.
	Matrix LightViewProj[NUM_MAX_LIGHTS] = {};

	// Orthographic shadow volume: ShadowExtent is the height (and width) of the
	// light's view in world units. ShadowNear/ShadowFar of 0 keep rlgl's
	// default clip planes; tighter planes give better depth precision.
	float ShadowExtent = 45.0f;
	float ShadowNear = 0.0f;
	float ShadowFar = 0.0f;

	Shader depthShader = { 0 };

	OrthogonalCamera *pLightCamera = nullptr;

protected:

	RenderTexture2D LoadShadowmapRenderTexture(int width, int height);
	void UnloadShadowmapRenderTexture(RenderTexture2D target);
};


