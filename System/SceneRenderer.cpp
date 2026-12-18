#include "pch.h"
#include "SceneRenderer.h"
#include "Common/OffscreenRenderTarget.h"
#include "Components/LightComponent.h"
#include "Components/TransformComponent.h"
#include "Effect/Skybox.h"
#include "Entities/ActorManager.h"
#include "Framework/Game.h"
#include "Framework/GameContext.h"
#include "System/PostProcessSystem.h"
#include "System/ShadowSystem.h"
#include <algorithm>
#include <cmath>
#include <wrl/client.h>

namespace HEIN
{
	// Ring-buffered non-blocking D3D11 timestamp queries covering the full GPU frame (Shadow + MainPass + UI).
	// Timestamp slots: 0=FrameStart, 1=ShadowStart, 2=ShadowEnd, 3=MainStart, 4=DepthEnd, 5=3DEnd, 6=PostEnd, 7=FrameEnd.
	struct GpuPassTimer
	{
		static constexpr int kRingCount = 4;
		static constexpr int kQueryCount = 8;
		ID3D11Device* cachedDevice = nullptr;
		Microsoft::WRL::ComPtr<ID3D11Query> disjoint[kRingCount];
		Microsoft::WRL::ComPtr<ID3D11Query> ts[kRingCount][kQueryCount];
		bool pending[kRingCount] = {};
		bool wroteShadow[kRingCount] = {};
		bool wroteMain[kRingCount] = {};
		int activeSlot = -1;
		int nextWriteIdx = 0;
		bool cleanupRegistered = false;

		void Release()
		{
			cachedDevice = nullptr;
			activeSlot = -1;
			nextWriteIdx = 0;
			for (int i = 0; i < kRingCount; ++i)
			{
				pending[i] = false;
				wroteShadow[i] = false;
				wroteMain[i] = false;
				disjoint[i].Reset();
				for (int q = 0; q < kQueryCount; ++q) ts[i][q].Reset();
			}
		}

		void Ensure(ID3D11Device* device)
		{
			if (!device || cachedDevice == device) return;
			if (!cleanupRegistered)
			{
				cleanupRegistered = true;
				Game::RegisterDeviceCleanupCallback([this]() { Release(); });
			}
			cachedDevice = device;
			activeSlot = -1;
			nextWriteIdx = 0;
			D3D11_QUERY_DESC dq = {};
			dq.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
			D3D11_QUERY_DESC tq = {};
			tq.Query = D3D11_QUERY_TIMESTAMP;
			for (int i = 0; i < kRingCount; ++i)
			{
				pending[i] = false;
				wroteShadow[i] = false;
				wroteMain[i] = false;
				device->CreateQuery(&dq, disjoint[i].ReleaseAndGetAddressOf());
				for (int q = 0; q < kQueryCount; ++q)
				{
					device->CreateQuery(&tq, ts[i][q].ReleaseAndGetAddressOf());
				}
			}
		}

		void ResolveReady(ID3D11DeviceContext* ctx, GameContext::FrameTimingStats& outStats)
		{
			for (int i = 0; i < kRingCount; ++i)
			{
				if (!pending[i] || !disjoint[i]) continue;
				D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
				if (ctx->GetData(disjoint[i].Get(), &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
				{
					continue;
				}
				UINT64 t[kQueryCount] = {};
				bool allReady = true;
				for (int q = 0; q < kQueryCount; ++q)
				{
					const bool needed = (q == 0 || q == 7)
						|| (wroteShadow[i] && (q == 1 || q == 2))
						|| (wroteMain[i] && (q >= 3 && q <= 6));
					if (!needed) continue;
					if (!ts[i][q] || ctx->GetData(ts[i][q].Get(), &t[q], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
					{
						allReady = false;
						break;
					}
				}
				if (!allReady) continue;

				pending[i] = false;
				if (dj.Disjoint || dj.Frequency == 0) continue;

				const double toMs = 1000.0 / static_cast<double>(dj.Frequency);
				GameContext::FrameTimingStats::SmoothSample(outStats.gpuTotalMs, static_cast<double>(t[7] - t[0]) * toMs);
				if (wroteShadow[i])
				{
					GameContext::FrameTimingStats::SmoothSample(outStats.gpuShadowMs, static_cast<double>(t[2] - t[1]) * toMs);
				}
				if (wroteMain[i])
				{
					GameContext::FrameTimingStats::SmoothSample(outStats.gpuDepthMs, static_cast<double>(t[4] - t[3]) * toMs);
					GameContext::FrameTimingStats::SmoothSample(outStats.gpu3DMs, static_cast<double>(t[5] - t[4]) * toMs);
					GameContext::FrameTimingStats::SmoothSample(outStats.gpuPostMs, static_cast<double>(t[6] - t[5]) * toMs);
					GameContext::FrameTimingStats::SmoothSample(outStats.gpu2DMs, static_cast<double>(t[7] - t[6]) * toMs);
				}
			}
		}

		void BeginFrame(ID3D11Device* device, ID3D11DeviceContext* ctx, GameContext::FrameTimingStats& outStats)
		{
			Ensure(device);
			ResolveReady(ctx, outStats);
			activeSlot = -1;
			for (int n = 0; n < kRingCount; ++n)
			{
				const int cand = (nextWriteIdx + n) % kRingCount;
				if (!pending[cand] && disjoint[cand])
				{
					activeSlot = cand;
					nextWriteIdx = (cand + 1) % kRingCount;
					wroteShadow[cand] = false;
					wroteMain[cand] = false;
					ctx->Begin(disjoint[cand].Get());
					ctx->End(ts[cand][0].Get());
					break;
				}
			}
		}

		void Mark(ID3D11DeviceContext* ctx, int queryIndex)
		{
			if (activeSlot < 0 || queryIndex < 0 || queryIndex >= kQueryCount) return;
			if (ts[activeSlot][queryIndex])
			{
				ctx->End(ts[activeSlot][queryIndex].Get());
			}
		}

		void EndFrame(ID3D11DeviceContext* ctx)
		{
			if (activeSlot < 0 || !disjoint[activeSlot]) return;
			ctx->End(ts[activeSlot][7].Get());
			ctx->End(disjoint[activeSlot].Get());
			pending[activeSlot] = true;
			activeSlot = -1;
		}
	};

	static GpuPassTimer g_gpuPassTimer;

	void SceneRenderer::BeginGpuFrameProfile(GameContext& gameContext, ID3D11DeviceContext* context)
	{
		if (!context || !gameContext.showFPS) return;
		g_gpuPassTimer.BeginFrame(gameContext.deviceResources.GetD3DDevice(), context, gameContext.frameTimings);
	}

	void SceneRenderer::EndGpuFrameProfile(GameContext& gameContext, ID3D11DeviceContext* context)
	{
		if (!context || !gameContext.showFPS) return;
		g_gpuPassTimer.EndFrame(context);
	}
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
		g_gpuPassTimer.Mark(context, 1);
		desc.shadowSystem->BindShadowMap(context);
		if (!desc.skipRenderIfNoCaster || (activeLight && activeLight->CastsShadows()))
		{
			desc.actorManager->DrawAllShadows(gameContext, lightViewProj);
		}
		desc.shadowSystem->UnbindShadowMap(context);
		g_gpuPassTimer.Mark(context, 2);
		if (g_gpuPassTimer.activeSlot >= 0) g_gpuPassTimer.wroteShadow[g_gpuPassTimer.activeSlot] = true;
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

		const bool profileMain = !gameContext.isSceneViewPass && g_gpuPassTimer.activeSlot >= 0;
		if (profileMain)
		{
			g_gpuPassTimer.Mark(context, 3);
		}

		const bool useHDRPostProcess = (desc.postProcessSystem != nullptr && desc.hdrTarget != nullptr && desc.outputRTV != nullptr);
		if (useHDRPostProcess)
		{
			ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
			const int targetW = std::max(1, static_cast<int>(desc.viewport.Width));
			const int targetH = std::max(1, static_cast<int>(desc.viewport.Height));
			desc.postProcessSystem->BeginHDRPass(device, context, *desc.hdrTarget, targetW, targetH, desc.clearColor);

			// Apply Halton(2, 3) sub-pixel projection jitter for Z-Prepass & Main 3D Pass when TAA is active.
			// Keep desc.proj unjittered for TAA reprojection, SSAO, volumetric fog, and 2D/Debug overlays.
			const DirectX::SimpleMath::Matrix renderProj = desc.postProcessSystem->ComputeJitteredProjection(
				gameContext, *desc.hdrTarget, desc.view, desc.proj, desc.viewport
			);

			// Depth Pre-Pass (Z-Prepass): populate depth buffer with null pixel shader
			ID3D11DepthStencilView* hdrDSV = desc.hdrTarget->GetDepthStencilView();
			ID3D11RenderTargetView* nullRTV = nullptr;
			context->OMSetRenderTargets(1, &nullRTV, hdrDSV);
			context->OMSetDepthStencilState(desc.postProcessSystem->GetDepthPrepassDSS(), 0);
			desc.actorManager->DrawDepthPrePass(gameContext, desc.view, renderProj);
			if (profileMain) g_gpuPassTimer.Mark(context, 4);

			// Main 3D HDR Pass with read-only depth testing
			ID3D11RenderTargetView* hdrRTV = desc.hdrTarget->GetRenderTargetView();
			context->OMSetRenderTargets(1, &hdrRTV, hdrDSV);
			context->OMSetDepthStencilState(desc.postProcessSystem->GetDepthEqualReadOnlyDSS(), 0);

			BindShadowResources(context, desc.shadowSystem);
			RenderForwardSceneGeometry(gameContext, *desc.actorManager, desc.skybox, desc.view, renderProj);
			if (profileMain) g_gpuPassTimer.Mark(context, 5);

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
			if (profileMain) g_gpuPassTimer.Mark(context, 6);

			// Rebind output target + HDR depth buffer so 2D UI and debug wireframes share scene depth
			ID3D11RenderTargetView* outRTV = desc.outputRTV;
			context->OMSetRenderTargets(1, &outRTV, hdrDSV ? hdrDSV : desc.outputDSV);
			context->RSSetViewports(1, &desc.viewport);
			context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
		}
		else
		{
			if (profileMain) g_gpuPassTimer.Mark(context, 4);
			if (desc.bindOutputTargetWhenNoPostProcess && desc.outputRTV != nullptr)
			{
				// Rebind output target, viewport, and default depth state because earlier passes (such as shadow rendering) unbind RTV/DSV.
				ID3D11RenderTargetView* outRTV = desc.outputRTV;
				context->OMSetRenderTargets(1, &outRTV, desc.outputDSV);
				context->RSSetViewports(1, &desc.viewport);
				context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
				if (desc.clearOutputRTVBeforePostProcess)
				{
					context->ClearRenderTargetView(desc.outputRTV, desc.clearColor);
				}
			}

			BindShadowResources(context, desc.shadowSystem);
			RenderForwardSceneGeometry(gameContext, *desc.actorManager, desc.skybox, desc.view, desc.proj);
			if (profileMain)
			{
				g_gpuPassTimer.Mark(context, 5);
				g_gpuPassTimer.Mark(context, 6);
			}
		}

		if (profileMain)
		{
			g_gpuPassTimer.wroteMain[g_gpuPassTimer.activeSlot] = true;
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
