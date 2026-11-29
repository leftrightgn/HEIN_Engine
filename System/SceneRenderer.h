#pragma once

#include "SimpleMath.h"
#include <d3d11.h>
#include <functional>

struct GameContext;

namespace HEIN
{
	class ActorManager;
	class OffscreenRenderTarget;
	class PostProcessSystem;
	class ShadowSystem;
	class Skybox;

	/**
	 * @brief Parameters describing a shadow-map depth generation pass.
	 */
	struct SceneShadowPassDesc
	{
		ActorManager* actorManager = nullptr;
		ShadowSystem* shadowSystem = nullptr;
		DirectX::SimpleMath::Matrix cameraView = DirectX::SimpleMath::Matrix::Identity;
		float cameraFov = DirectX::XM_PI / 4.0f;
		bool skipRenderIfNoCaster = true;
	};

	/**
	 * @brief Parameters describing a forward scene render pass (with optional HDR + Z-Prepass + Post-Process).
	 */
	struct SceneMainPassDesc
	{
		ActorManager* actorManager = nullptr;
		ShadowSystem* shadowSystem = nullptr;
		PostProcessSystem* postProcessSystem = nullptr;
		OffscreenRenderTarget* hdrTarget = nullptr;
		Skybox* skybox = nullptr;

		ID3D11RenderTargetView* outputRTV = nullptr;
		ID3D11DepthStencilView* outputDSV = nullptr;
		D3D11_VIEWPORT viewport = {};

		DirectX::SimpleMath::Matrix view = DirectX::SimpleMath::Matrix::Identity;
		DirectX::SimpleMath::Matrix proj = DirectX::SimpleMath::Matrix::Identity;
		float clearColor[4] = { 0.10f, 0.10f, 0.12f, 1.0f };

		bool bindOutputTargetWhenNoPostProcess = false;
		bool clearOutputRTVBeforePostProcess = true;
		bool draw2D = true;
		bool drawDebugBefore2D = false;
		bool flushDebugCollision = false;
		bool clearDebugCollisionWhenEmpty = true;

		std::function<void()> onQueueOverlayWireframes = nullptr;
	};

	/**
	 * @class SceneRenderer
	 * @brief Shared D3D11 scene rendering pipeline orchestrating shadow, HDR/Z-prepass, geometry, post-process, and 2D passes.
	 */
	class SceneRenderer
	{
	public:
		static void RenderShadowPass(GameContext& gameContext, ID3D11DeviceContext* context, const SceneShadowPassDesc& desc);
		static void BindShadowResources(ID3D11DeviceContext* context, const ShadowSystem* shadowSystem);
		static void UnbindShadowResources(ID3D11DeviceContext* context);
		static void RenderForwardSceneGeometry(
			GameContext& gameContext,
			ActorManager& actorManager,
			Skybox* skybox,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);
		static void RenderMainPass(GameContext& gameContext, ID3D11DeviceContext* context, const SceneMainPassDesc& desc);
		static void BeginGpuFrameProfile(GameContext& gameContext, ID3D11DeviceContext* context);
		static void EndGpuFrameProfile(GameContext& gameContext, ID3D11DeviceContext* context);
	};
}
