#include "pch.h"
#include "SceneRenderer.h"
#include "Common/OffscreenRenderTarget.h"
#include "Components/LightComponent.h"
#include "Components/TransformComponent.h"
#include "Effect/Skybox.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#include "System/PostProcessSystem.h"
#include "System/ShadowSystem.h"
#include <algorithm>
#include <cmath>

namespace HEIN
{
	void SceneRenderer::RenderShadowPass(GameContext& gameContext, ID3D11DeviceContext* context, const SceneShadowPassDesc& desc)
	{
		if (!context || !desc.actorManager || !desc.shadowSystem) return;

		// Prioritize directional light for shadow mapping, then fall back to any active caster
		LightComponent* activeLight = nullptr;
		for (auto& pair : desc.actorManager->GetAllActors())
		{
			if (!pair.second || !pair.second->IsActive()) continue;
			auto* lc = pair.second->GetComponent<LightComponent>();
			if (lc && lc->CastsShadows() && lc->GetLightType() == LightType::Directional)
			{
				activeLight = lc;
				break;
			}
		}

		if (!activeLight)
		{
			for (auto& pair : desc.actorManager->GetAllActors())
			{
				if (!pair.second || !pair.second->IsActive()) continue;
				auto* lc = pair.second->GetComponent<LightComponent>();
				if (lc && lc->CastsShadows())
				{
					activeLight = lc;
					break;
				}
			}
		}

		DirectX::SimpleMath::Vector3 lightDir(0.5f, -1.0f, 0.5f);
		DirectX::SimpleMath::Matrix lightViewProj = DirectX::SimpleMath::Matrix::Identity;

		if (activeLight)
		{
			if (auto* lightOwner = activeLight->GetOwner())
			{
				if (auto* lightTransform = lightOwner->GetComponent<TransformComponent>())
				{
					lightDir = lightTransform->GetForward();
				}
			}
		}
		lightDir.Normalize();

		if (activeLight == nullptr || activeLight->GetLightType() == LightType::Directional)
		{
			const D3D11_VIEWPORT viewport = gameContext.deviceResources.GetScreenViewport();
			const float aspectRatio = (viewport.Height > 0.0f) ? (viewport.Width / viewport.Height) : (16.0f / 9.0f);
			const float maxShadowDist = (activeLight && activeLight->GetRange() > 10.0f) ? activeLight->GetRange() : 750.0f;
			lightViewProj = desc.shadowSystem->CalculateCameraFittedLightViewProj(
				lightDir,
				desc.cameraView,
				desc.cameraFov,
				aspectRatio,
				maxShadowDist
			);
		}
		else
		{
			DirectX::SimpleMath::Vector3 lightPos = DirectX::SimpleMath::Vector3::Zero;
			const float projSize = activeLight->GetRange();
			if (auto* lightOwner = activeLight->GetOwner())
			{
				if (auto* lightTransform = lightOwner->GetComponent<TransformComponent>())
				{
					lightPos = lightTransform->GetPosition();
				}
			}

			DirectX::SimpleMath::Vector3 up = DirectX::SimpleMath::Vector3::Up;
			if (std::abs(lightDir.Dot(up)) > 0.999f)
			{
				up = DirectX::SimpleMath::Vector3::Right;
			}

			const DirectX::SimpleMath::Matrix viewMat = DirectX::SimpleMath::Matrix::CreateLookAt(lightPos, lightPos + lightDir, up);
			const DirectX::SimpleMath::Matrix projMat = DirectX::SimpleMath::Matrix::CreateOrthographic(projSize, projSize, 0.1f, projSize);
			lightViewProj = viewMat * projMat;
		}

		desc.shadowSystem->SetLightViewProj(lightViewProj);
		desc.shadowSystem->BindShadowMap(context);
		if (!desc.skipRenderIfNoCaster || (activeLight && activeLight->CastsShadows()))
		{
			desc.actorManager->DrawAllShadows(gameContext, lightViewProj);
		}
		desc.shadowSystem->UnbindShadowMap(context);
	}

	void SceneRenderer::BindShadowResources(ID3D11DeviceContext* context, const ShadowSystem* shadowSystem)
	{
		if (!context || !shadowSystem) return;

		ID3D11ShaderResourceView* shadowSRV = shadowSystem->GetShadowMapSRV();
		context->PSSetShaderResources(4, 1, &shadowSRV);

		ID3D11SamplerState* shadowSampler = shadowSystem->GetShadowSampler();
		context->PSSetSamplers(1, 1, &shadowSampler);
	}

	void SceneRenderer::UnbindShadowResources(ID3D11DeviceContext* context)
	{
		if (!context) return;

		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->PSSetShaderResources(4, 1, &nullSRV);

		ID3D11SamplerState* nullSampler = nullptr;
		context->PSSetSamplers(1, 1, &nullSampler);
	}

	void SceneRenderer::RenderForwardSceneGeometry(
		GameContext& gameContext,
		ActorManager& actorManager,
		Skybox* skybox,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj
	)
	{
		actorManager.DrawOpaque3D(gameContext, view, proj);

		// Draw Skybox after opaque geometry so hardware Early-Z skips occluded pixels
		if (skybox)
		{
			skybox->Draw(gameContext, view, proj);
		}

		actorManager.DrawTransparent3D(gameContext, view, proj);
	}

	void SceneRenderer::RenderMainPass(GameContext& gameContext, ID3D11DeviceContext* context, const SceneMainPassDesc& desc)
	{
		if (!context || !desc.actorManager) return;

		const bool useHDRPostProcess = (desc.postProcessSystem != nullptr && desc.hdrTarget != nullptr && desc.outputRTV != nullptr);
		if (useHDRPostProcess)
		{
			ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
			const int targetW = std::max(1, static_cast<int>(desc.viewport.Width));
			const int targetH = std::max(1, static_cast<int>(desc.viewport.Height));
			desc.postProcessSystem->BeginHDRPass(device, context, *desc.hdrTarget, targetW, targetH, desc.clearColor);

			// Depth Pre-Pass (Z-Prepass): populate depth buffer with null pixel shader
			ID3D11DepthStencilView* hdrDSV = desc.hdrTarget->GetDepthStencilView();
			ID3D11RenderTargetView* nullRTV = nullptr;
			context->OMSetRenderTargets(1, &nullRTV, hdrDSV);
			context->OMSetDepthStencilState(desc.postProcessSystem->GetDepthPrepassDSS(), 0);
			desc.actorManager->DrawDepthPrePass(gameContext, desc.view, desc.proj);

			// Main 3D HDR Pass with read-only depth testing
			ID3D11RenderTargetView* hdrRTV = desc.hdrTarget->GetRenderTargetView();
			context->OMSetRenderTargets(1, &hdrRTV, hdrDSV);
			context->OMSetDepthStencilState(desc.postProcessSystem->GetDepthEqualReadOnlyDSS(), 0);

			BindShadowResources(context, desc.shadowSystem);
			RenderForwardSceneGeometry(gameContext, *desc.actorManager, desc.skybox, desc.view, desc.proj);

			if (desc.clearOutputRTVBeforePostProcess)
			{
				context->ClearRenderTargetView(desc.outputRTV, desc.clearColor);
			}
			desc.postProcessSystem->ExecutePostProcess(
				gameContext,
				*desc.hdrTarget,
				desc.outputRTV,
				desc.viewport,
				desc.view,
				desc.proj
			);

			// Rebind output target + HDR depth buffer so 2D UI and debug wireframes share scene depth
			ID3D11RenderTargetView* outRTV = desc.outputRTV;
			context->OMSetRenderTargets(1, &outRTV, hdrDSV ? hdrDSV : desc.outputDSV);
			context->RSSetViewports(1, &desc.viewport);
			context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
		}
		else
		{
			if (desc.bindOutputTargetWhenNoPostProcess && desc.outputRTV != nullptr)
			{
				ID3D11RenderTargetView* outRTV = desc.outputRTV;
				context->OMSetRenderTargets(1, &outRTV, desc.outputDSV);
				context->RSSetViewports(1, &desc.viewport);
			}

			BindShadowResources(context, desc.shadowSystem);
			RenderForwardSceneGeometry(gameContext, *desc.actorManager, desc.skybox, desc.view, desc.proj);
		}

		auto flushDebug = [&]()
		{
			if (desc.onQueueOverlayWireframes)
			{
				desc.onQueueOverlayWireframes();
			}

			if (desc.flushDebugCollision && gameContext.debugCollisionRenderer != nullptr)
			{
				if (gameContext.debugCollisionRenderer->HasQueuedData() || !desc.clearDebugCollisionWhenEmpty)
				{
					gameContext.debugCollisionRenderer->RenderAndFlush(context, gameContext.commonStates, desc.view, desc.proj);
				}
				else
				{
					gameContext.debugCollisionRenderer->Clear();
				}
			}
		};

		if (desc.drawDebugBefore2D)
		{
			flushDebug();
			if (desc.draw2D)
			{
				desc.actorManager->Draw2DAll(gameContext);
			}
		}
		else
		{
			if (desc.draw2D)
			{
				desc.actorManager->Draw2DAll(gameContext);
			}
			flushDebug();
		}

		UnbindShadowResources(context);
		context->RSSetState(gameContext.commonStates.CullCounterClockwise());
		context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
		context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
	}
}
