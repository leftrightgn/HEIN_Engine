#include "pch.h"
#include "PostProcessSystem.h"
#include "Framework/GameContext.h"
#include "Entities/ActorManager.h"
#include "Entities/Actor.h"
#include "Components/TransformComponent.h"
#include "Components/LightComponent.h"
#include "Components/FogComponent.h"
#include "System/ShadowSystem.h"
#include "Camera/CameraController.h"
#include "Effect/ReadData.h"
#include "Assets/AssetRegistry.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <vector>
#include <cmath>

#if HEIN_WITH_EDITOR
#include <ImGui/imgui.h>
#endif

namespace HEIN
{
	struct alignas(16) CB_TAAPass
	{
		DirectX::XMMATRIX InvCurrViewProj;
		DirectX::XMMATRIX PrevViewProj;
		DirectX::SimpleMath::Vector4 TexelAndParams;
		DirectX::SimpleMath::Vector4 FlagsAndPad;
	};
	static_assert(sizeof(CB_TAAPass) % 16 == 0, "CB_TAAPass must be 16-byte aligned.");

	static float EvaluateHalton(uint32_t index, uint32_t base)
	{
		float result = 0.0f;
		float f = 1.0f / static_cast<float>(base);
		uint32_t i = index;
		while (i > 0u)
		{
			result += f * static_cast<float>(i % base);
			i /= base;
			f /= static_cast<float>(base);
		}
		return result;
	}

	struct alignas(16) CB_BloomPass
		{
			DirectX::SimpleMath::Vector2 TexelSize;
			float Threshold;
			float SoftKnee;

			DirectX::SimpleMath::Vector3 BloomTint;
			int PassType;
		};

		struct alignas(16) CB_PostProcessUber
		{
			DirectX::SimpleMath::Matrix InvViewProj;
			DirectX::SimpleMath::Matrix ViewMatrix;
			DirectX::SimpleMath::Matrix ProjMatrix;
			DirectX::SimpleMath::Matrix LightViewProj;

			DirectX::SimpleMath::Vector3 CameraPos;
			float Time;

			DirectX::SimpleMath::Vector2 ViewportSize;
			DirectX::SimpleMath::Vector2 InvViewportSize;

			DirectX::SimpleMath::Vector3 LightDir;
			float NearZ;

			DirectX::SimpleMath::Vector3 LightColor;
			float FarZ;

			// Master & Debug View
			int   EnablePostProcess;
			int   TonemapMode;
			int   DebugViewMode;
			float SplitScreenPosition;

			// SSAO
			int   EnableSSAO;
			float SSAOIntensity;
			float SSAORadius;
			float SSAOBias;

			// Unified Atmospheric & Volumetric Fog
			int   EnableFog;
			int   EnableVolumetricFog;
			float FogDensity;
			float FogStartDistance;

			DirectX::SimpleMath::Vector3 FogColor;
			float FogMaxDistance;

			DirectX::SimpleMath::Vector3 FogInscatterColor;
			float FogBaseHeight;

			float FogHeightFalloff;
			float FogAnisotropy;
			float FogLightShaftIntensity;
			float FogNoiseAmount;

			float FogNoiseScale;
			float FogWindSpeed;
			int   FogRaymarchSteps;
			int   EnableBloom;

			// Bloom
			DirectX::SimpleMath::Vector3 BloomTint;
			float BloomIntensity;

			float BloomThreshold;
			float BloomSoftKnee;
			float BloomScatter;
			int   EnableWhiteBalance;

			// White Balance & Global Color Grading
			float Temperature;
			float Tint;
			int   EnableColorGrading;
			float PostExposure;

			DirectX::SimpleMath::Vector3 ColorFilter;
			float Contrast;

			float Saturation;
			float HueShift;
			int   EnableLiftGammaGain;
			int   EnableSplitToning;

			// 3-Way Color Wheels
			DirectX::SimpleMath::Vector4 Lift;
			DirectX::SimpleMath::Vector4 Gamma;
			DirectX::SimpleMath::Vector4 Gain;

			// Split Toning
			DirectX::SimpleMath::Vector3 ShadowTint;
			float SplitBalance;

			DirectX::SimpleMath::Vector3 HighlightTint;
			int   EnableVignette;

			// Lens & Impact Effects
			DirectX::SimpleMath::Vector3 VignetteColor;
			float VignetteIntensity;

			float VignetteSmoothness;
			int   EnableChromaticAberration;
			float ChromaticAberration;
			int   EnableRadialBlur;

			DirectX::SimpleMath::Vector2 RadialBlurCenter;
			float RadialBlurStrength;
			int   EnableSharpen;

			float SharpenStrength;
			int   EnableFilmGrain;
			float FilmGrainIntensity;
			int   EnableFXAA;

			float FXAASubpix;
			float FXAAEdgeThreshold;
			float FXAAEdgeThresholdMin;
			float Padding0;
		};

		static bool LoadOrCompileShaderBytecode(
			const wchar_t* csoName,
			const wchar_t* hlslName,
			const char* entryPoint,
			const char* targetProfile,
			std::vector<uint8_t>& outBytes)
		{
			outBytes.clear();

			const std::wstring resolvedCso = AssetRegistry::ResolveShaderPathW(csoName);
			try
			{
				outBytes = DX::ReadData(resolvedCso.c_str());
				if (!outBytes.empty()) return true;
			}
			catch (...)
			{
			}

			std::wstring hlslPaths[] = {
				std::wstring(L"External/Engine/Shaders/") + hlslName,
				std::wstring(L"../External/Engine/Shaders/") + hlslName,
				std::wstring(L"../../External/Engine/Shaders/") + hlslName,
				std::wstring(L"Shaders/") + hlslName
			};

			Microsoft::WRL::ComPtr<ID3DBlob> shaderBlob;
			Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
			for (const auto& p : hlslPaths)
			{
				if (SUCCEEDED(D3DCompileFromFile(
					p.c_str(),
					nullptr,
					D3D_COMPILE_STANDARD_FILE_INCLUDE,
					entryPoint,
					targetProfile,
					D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
					0,
					shaderBlob.ReleaseAndGetAddressOf(),
					errorBlob.ReleaseAndGetAddressOf())))
				{
					const uint8_t* ptr = static_cast<const uint8_t*>(shaderBlob->GetBufferPointer());
					outBytes.assign(ptr, ptr + shaderBlob->GetBufferSize());
					return true;
				}
			}

			return false;
		}

	void PostProcessSystem::Initialize(ID3D11Device* device)
	{
		if (!device) return;
		if (m_cachedDevice == device && m_fullscreenVS && m_bloomPS && m_uberPS && m_volumetricFogPS && m_taaPS) return;

		Release();
		m_cachedDevice = device;

		std::vector<uint8_t> vsBytes;
		if (LoadOrCompileShaderBytecode(L"PostProcess_VS.cso", L"PostProcess_VS.hlsl", "main", "vs_5_0", vsBytes))
		{
			device->CreateVertexShader(vsBytes.data(), vsBytes.size(), nullptr, m_fullscreenVS.ReleaseAndGetAddressOf());
		}

		std::vector<uint8_t> bloomBytes;
		if (LoadOrCompileShaderBytecode(L"PostProcess_Bloom_PS.cso", L"PostProcess_Bloom_PS.hlsl", "main", "ps_5_0", bloomBytes))
		{
			device->CreatePixelShader(bloomBytes.data(), bloomBytes.size(), nullptr, m_bloomPS.ReleaseAndGetAddressOf());
		}

		std::vector<uint8_t> uberBytes;
		if (LoadOrCompileShaderBytecode(L"PostProcess_Uber_PS.cso", L"PostProcess_Uber_PS.hlsl", "main", "ps_5_0", uberBytes))
		{
			device->CreatePixelShader(uberBytes.data(), uberBytes.size(), nullptr, m_uberPS.ReleaseAndGetAddressOf());
		}

		std::vector<uint8_t> fogBytes;
		if (LoadOrCompileShaderBytecode(L"PostProcess_VolumetricFog_PS.cso", L"PostProcess_VolumetricFog_PS.hlsl", "main", "ps_5_0", fogBytes))
		{
			device->CreatePixelShader(fogBytes.data(), fogBytes.size(), nullptr, m_volumetricFogPS.ReleaseAndGetAddressOf());
		}

		std::vector<uint8_t> taaBytes;
		if (LoadOrCompileShaderBytecode(L"PostProcess_TAA_PS.cso", L"PostProcess_TAA_PS.hlsl", "main", "ps_5_0", taaBytes))
		{
			device->CreatePixelShader(taaBytes.data(), taaBytes.size(), nullptr, m_taaPS.ReleaseAndGetAddressOf());
		}

		// Constant Buffers
		D3D11_BUFFER_DESC cbDesc = {};
		cbDesc.Usage          = D3D11_USAGE_DYNAMIC;
		cbDesc.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
		cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		cbDesc.ByteWidth = sizeof(CB_BloomPass);
		device->CreateBuffer(&cbDesc, nullptr, m_cbBloom.ReleaseAndGetAddressOf());

		cbDesc.ByteWidth = sizeof(CB_PostProcessUber);
		device->CreateBuffer(&cbDesc, nullptr, m_cbUber.ReleaseAndGetAddressOf());

		cbDesc.ByteWidth = sizeof(CB_TAAPass);
		device->CreateBuffer(&cbDesc, nullptr, m_cbTAA.ReleaseAndGetAddressOf());

		// Samplers
		D3D11_SAMPLER_DESC sampDesc = {};
		sampDesc.Filter         = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampDesc.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampDesc.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampDesc.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampDesc.MaxAnisotropy  = 1;
		sampDesc.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
		sampDesc.MaxLOD         = D3D11_FLOAT32_MAX;
		device->CreateSamplerState(&sampDesc, m_linearClampSampler.ReleaseAndGetAddressOf());

		sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		device->CreateSamplerState(&sampDesc, m_pointClampSampler.ReleaseAndGetAddressOf());

		// Rasterizer State (CullNone for fullscreen triangle)
		D3D11_RASTERIZER_DESC rsDesc = {};
		rsDesc.FillMode      = D3D11_FILL_SOLID;
		rsDesc.CullMode      = D3D11_CULL_NONE;
		rsDesc.DepthClipEnable = TRUE;
		device->CreateRasterizerState(&rsDesc, m_fullscreenRS.ReleaseAndGetAddressOf());

		// Depth Stencil State (Depth Disabled for post-process quad)
		D3D11_DEPTH_STENCIL_DESC dssDesc = {};
		dssDesc.DepthEnable    = FALSE;
		dssDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		dssDesc.DepthFunc      = D3D11_COMPARISON_ALWAYS;
		device->CreateDepthStencilState(&dssDesc, m_depthDisabledDSS.ReleaseAndGetAddressOf());

		// Depth Stencil State for DOOM-style Z-Prepass (Write enabled, Less-Equal)
		D3D11_DEPTH_STENCIL_DESC prepassDesc = {};
		prepassDesc.DepthEnable    = TRUE;
		prepassDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		prepassDesc.DepthFunc      = D3D11_COMPARISON_LESS_EQUAL;
		device->CreateDepthStencilState(&prepassDesc, m_depthPrepassDSS.ReleaseAndGetAddressOf());

		// Depth Stencil State for Main Pass with pre-populated depth buffer (Read-Only, Less-Equal)
		D3D11_DEPTH_STENCIL_DESC equalDesc = {};
		equalDesc.DepthEnable    = TRUE;
		equalDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		equalDesc.DepthFunc      = D3D11_COMPARISON_LESS_EQUAL;
		device->CreateDepthStencilState(&equalDesc, m_depthEqualReadOnlyDSS.ReleaseAndGetAddressOf());

		// Blend State (Opaque)
		D3D11_BLEND_DESC bsDesc = {};
		bsDesc.RenderTarget[0].BlendEnable           = FALSE;
		bsDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		device->CreateBlendState(&bsDesc, m_opaqueBS.ReleaseAndGetAddressOf());
	}

	void PostProcessSystem::Release()
	{
		m_fullscreenVS.Reset();
		m_bloomPS.Reset();
		m_uberPS.Reset();
		m_volumetricFogPS.Reset();
		m_taaPS.Reset();
		m_cbBloom.Reset();
		m_cbUber.Reset();
		m_cbTAA.Reset();
		m_linearClampSampler.Reset();
		m_pointClampSampler.Reset();
		m_fullscreenRS.Reset();
		m_depthDisabledDSS.Reset();
		m_depthPrepassDSS.Reset();
		m_depthEqualReadOnlyDSS.Reset();
		m_opaqueBS.Reset();

		m_sceneHDRTarget.Release();
		m_gameHDRTarget.Release();
		m_standaloneHDRTarget.Release();
		for (auto& m : m_bloomDownMips) m.Release();
		for (auto& m : m_bloomUpMips)   m.Release();
		m_volumetricFogTarget.Release();
		m_sceneTaaHistory.Release();
		m_gameTaaHistory.Release();
		m_standaloneTaaHistory.Release();

		m_cachedDevice = nullptr;
	}

	void PostProcessSystem::Update(float deltaTime)
	{
		if (m_pulseTimer > 0.0f)
		{
			m_pulseTimer -= deltaTime;
			if (m_pulseTimer < 0.0f)
			{
				m_pulseTimer = 0.0f;
			}
		}
	}

	void PostProcessSystem::TriggerGlobalImpactPulse(float chromaticPeak, float radialBlurPeak, float exposurePeak, float duration)
	{
		m_pulseChromaticPeak  = chromaticPeak;
		m_pulseRadialBlurPeak = radialBlurPeak;
		m_pulseExposurePeak   = exposurePeak;
		m_pulseDuration       = std::max(0.01f, duration);
		m_pulseTimer          = m_pulseDuration;
	}

	void PostProcessSystem::SetRuntimeOverride(float weight, const PostProcessSettings& settings)
	{
		m_runtimeOverrideWeight = std::clamp(weight, 0.0f, 1.0f);
		m_runtimeOverrideSettings = settings;
	}

	void PostProcessSystem::ClearRuntimeOverride() noexcept
	{
		m_runtimeOverrideWeight = 0.0f;
	}

	PostProcessSettings PostProcessSystem::EvaluateVolumes(ActorManager& actorManager, const DirectX::SimpleMath::Vector3& cameraPos, ActorID activeViewerID)
	{
		// Read from ActorManager's cached active-component bucket so only active actors owning a volume are visited.
		const auto& activeVolumes = actorManager.GetActiveComponents<PostProcessVolumeComponent>();
		m_scratchVolumes.clear();

		// Find the highest-priority exclusive override volume first so a full-weight actor override can bypass global volumes.
		const PostProcessVolumeComponent* bestOverride = nullptr;
		float bestOverrideWeight = 0.0f;

		for (PostProcessVolumeComponent* vol : activeVolumes)
		{
			if (!vol || !vol->ShouldEvaluateForViewer(activeViewerID)) continue;
			const float w = vol->ComputeSpatialWeight(cameraPos);
			if (w <= 0.0001f) continue;

			if (vol->IsOverrideGlobal())
			{
				const bool isHigherPriority = !bestOverride
					|| (vol->GetPriority() > bestOverride->GetPriority())
					|| (vol->GetPriority() == bestOverride->GetPriority()
						&& static_cast<int>(vol->GetActivationScope()) >= static_cast<int>(bestOverride->GetActivationScope()));
				if (isHigherPriority)
				{
					bestOverride = vol;
					bestOverrideWeight = w;
				}
			}
			else
			{
				m_scratchVolumes.push_back(vol);
			}
		}

		// Strictly component-driven unless a runtime look override is active: if neither exists, pass through unedited.
		if (bestOverride == nullptr && m_scratchVolumes.empty() && m_runtimeOverrideWeight <= 0.0001f)
		{
			PostProcessSettings passThrough;
			passThrough.enablePostProcess = false;
			m_evaluatedSettings = passThrough;
			return passThrough;
		}

		PostProcessSettings result;
		result.enablePostProcess = false;
		bool initialized = false;

		// Fast-path exclusive overwrite: when an actor/override volume is active at full weight, skip Global/lower volumes completely.
		if (bestOverride != nullptr && bestOverrideWeight >= 0.999f)
		{
			result = bestOverride->GetEffectiveSettings();
			initialized = true;
		}
		else
		{
			// Sort non-override volumes by priority ascending so higher-priority volumes layer on top of Global baseline.
			std::sort(m_scratchVolumes.begin(), m_scratchVolumes.end(), [](const PostProcessVolumeComponent* a, const PostProcessVolumeComponent* b) {
				if (a->IsGlobal() != b->IsGlobal())
				{
					return a->IsGlobal(); // Global baseline volumes evaluate first when priorities match
				}
				return a->GetPriority() < b->GetPriority();
			});

			for (const auto* vol : m_scratchVolumes)
			{
				const float w = vol->ComputeSpatialWeight(cameraPos);
				if (w <= 0.0001f) continue;

				if (!initialized)
				{
					result = vol->GetEffectiveSettings();
					initialized = true;
				}
				else
				{
					result = PostProcessSettings::Lerp(result, vol->GetEffectiveSettings(), w);
				}
			}

			// Partial-weight exclusive override blends cleanly from the baseline volume into the override look.
			if (bestOverride != nullptr)
			{
				if (!initialized)
				{
					result = bestOverride->GetEffectiveSettings();
					initialized = true;
				}
				else
				{
					result = PostProcessSettings::Lerp(result, bestOverride->GetEffectiveSettings(), bestOverrideWeight);
				}
			}
		}

		// If no volume encompasses the current camera position, fall back to neutral defaults only when a runtime override is active.
		if (!initialized)
		{
			if (m_runtimeOverrideWeight <= 0.0001f)
			{
				PostProcessSettings passThrough;
				passThrough.enablePostProcess = false;
				m_evaluatedSettings = passThrough;
				return passThrough;
			}
			result = PostProcessSettings();
			result.enablePostProcess = true;
		}

		// Blend any active runtime post-process look override (e.g., slow-motion / realm shift) on top of scene volumes.
		if (m_runtimeOverrideWeight > 0.0001f)
		{
			PostProcessSettings targetOverride = m_runtimeOverrideSettings;
			targetOverride.enablePostProcess = true;
			result = PostProcessSettings::Lerp(result, targetOverride, m_runtimeOverrideWeight);
			result.enablePostProcess = true;
		}

		// Apply global combat/cinematic impact pulse if active
		if (m_pulseTimer > 0.0f && m_pulseDuration > 0.0f)
		{
			float env = std::clamp(m_pulseTimer / m_pulseDuration, 0.0f, 1.0f);
			env = env * env;
			if (m_pulseChromaticPeak > 0.0f)
			{
				result.enableChromaticAberration = true;
				result.chromaticAberration += m_pulseChromaticPeak * env;
			}
			if (m_pulseRadialBlurPeak > 0.0f)
			{
				result.enableRadialBlur = true;
				result.radialBlurStrength += m_pulseRadialBlurPeak * env;
			}
			result.postExposure += m_pulseExposurePeak * env;
		}

		m_evaluatedSettings = result;
		return result;
	}

	void PostProcessSystem::BeginHDRPass(
		ID3D11Device* device,
		ID3D11DeviceContext* context,
		OffscreenRenderTarget& hdrTarget,
		int width,
		int height,
		const float clearColor[4])
	{
		Initialize(device);
		int safeW = std::max(1, width);
		int safeH = std::max(1, height);
		hdrTarget.Resize(device, safeW, safeH, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_D24_UNORM_S8_UINT);
		hdrTarget.Begin(context, clearColor);
	}

	PostProcessSystem::TAAViewportHistory& PostProcessSystem::ResolveTAAHistory(const OffscreenRenderTarget& hdrTarget)
	{
		if (&hdrTarget == &m_sceneHDRTarget) return m_sceneTaaHistory;
		if (&hdrTarget == &m_gameHDRTarget) return m_gameTaaHistory;
		return m_standaloneTaaHistory;
	}

	DirectX::SimpleMath::Matrix PostProcessSystem::ComputeJitteredProjection(
		GameContext& gameContext,
		const OffscreenRenderTarget& hdrTarget,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj,
		const D3D11_VIEWPORT& viewport)
	{
		if (!m_taaPS || viewport.Width < 2.0f || viewport.Height < 2.0f) return proj;

		DirectX::SimpleMath::Matrix invView = DirectX::SimpleMath::Matrix::Identity;
		if (std::abs(view.Determinant()) > 1e-6f) invView = view.Invert();

		PostProcessSettings settings;
		settings.enablePostProcess = false;
		if (gameContext.actorManager != nullptr)
		{
			settings = EvaluateVolumes(*gameContext.actorManager, invView.Translation(), gameContext.activeViewerActorID);
		}
		if (!settings.enablePostProcess || !settings.enableTAA) return proj;

		const TAAViewportHistory& taa = ResolveTAAHistory(hdrTarget);
		const uint32_t sampleIdx = (taa.frameIndex % 8u) + 1u;
		const float jitterX = EvaluateHalton(sampleIdx, 2u) - 0.5f;
		const float jitterY = EvaluateHalton(sampleIdx, 3u) - 0.5f;

		DirectX::SimpleMath::Matrix jittered = proj;
		const float ndcShiftX = (jitterX * 2.0f) / viewport.Width;
		const float ndcShiftY = (jitterY * 2.0f) / viewport.Height;
		const float projW = (std::abs(proj._34) > 1e-5f) ? proj._34 : -1.0f;
		jittered._31 += ndcShiftX * projW;
		jittered._32 += ndcShiftY * projW;
		return jittered;
	}

	void PostProcessSystem::ExecutePostProcess(
		GameContext& gameContext,
		OffscreenRenderTarget& hdrSource,
		ID3D11RenderTargetView* destRTV,
		const D3D11_VIEWPORT& destViewport,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj)
	{
		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!device || !context || !destRTV) return;

		Initialize(device);
		hdrSource.End(context);

		if (!m_fullscreenVS || !m_uberPS)
		{
			return;
		}

		// Determine camera eye position from inverse View matrix
		DirectX::SimpleMath::Matrix invView = DirectX::SimpleMath::Matrix::Identity;
		if (std::abs(view.Determinant()) > 1e-6f)
		{
			invView = view.Invert();
		}
		DirectX::SimpleMath::Vector3 cameraPos = invView.Translation();

		// Evaluate active spatial volumes for this camera position
		PostProcessSettings settings;
		settings.enablePostProcess = false;
		if (gameContext.actorManager != nullptr)
		{
			settings = EvaluateVolumes(*gameContext.actorManager, cameraPos, gameContext.activeViewerActorID);
		}
		else
		{
			m_evaluatedSettings = settings;
		}

		// Save pipeline state that might be needed after post-processing
		context->IASetInputLayout(nullptr);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->VSSetShader(m_fullscreenVS.Get(), nullptr, 0);
		context->RSSetState(m_fullscreenRS.Get());
		context->OMSetDepthStencilState(m_depthDisabledDSS.Get(), 0);
		const float blendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		context->OMSetBlendState(m_opaqueBS.Get(), blendFactor, 0xFFFFFFFF);

		ID3D11SamplerState* samplers[2] = { m_linearClampSampler.Get(), m_pointClampSampler.Get() };
		context->PSSetSamplers(0, 2, samplers);
		if (gameContext.shadowSystem != nullptr)
		{
			ID3D11SamplerState* shadowCmp = gameContext.shadowSystem->GetShadowSampler();
			context->PSSetSamplers(2, 1, &shadowCmp);
		}

		// ------------------------------------------------------------------
		// TEMPORAL ANTI-ALIASING (TAA) RESOLVE IN LINEAR HDR SPACE
		// Stabilizes sub-pixel geometric grass blades and highlights prior to Bloom & Tonemapping.
		// ------------------------------------------------------------------
		ID3D11ShaderResourceView* resolvedHdrSRV = hdrSource.GetShaderResourceView();
		TAAViewportHistory& taaState = ResolveTAAHistory(hdrSource);
		const DirectX::SimpleMath::Matrix currViewProj = view * proj;

		if (settings.enablePostProcess && settings.enableTAA && m_taaPS && m_cbTAA && hdrSource.GetWidth() > 0 && hdrSource.GetHeight() > 0)
		{
			const int hdrW = hdrSource.GetWidth();
			const int hdrH = hdrSource.GetHeight();
			const bool sizeChanged = (taaState.lastWidth != hdrW || taaState.lastHeight != hdrH);
			if (sizeChanged)
			{
				taaState.history[0].Resize(device, hdrW, hdrH, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_UNKNOWN);
				taaState.history[1].Resize(device, hdrW, hdrH, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_UNKNOWN);
				taaState.lastWidth = hdrW;
				taaState.lastHeight = hdrH;
				taaState.valid = false;
			}

			const uint32_t writeIdx = 1u - taaState.readIdx;
			const float blackClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			taaState.history[writeIdx].Begin(context, blackClear);

			DirectX::SimpleMath::Matrix invCurrVP = DirectX::SimpleMath::Matrix::Identity;
			if (std::abs(currViewProj.Determinant()) > 1e-6f) invCurrVP = currViewProj.Invert();

			D3D11_MAPPED_SUBRESOURCE mappedTaa = {};
			if (SUCCEEDED(context->Map(m_cbTAA.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedTaa)))
			{
				auto* cb = static_cast<CB_TAAPass*>(mappedTaa.pData);
				cb->InvCurrViewProj = DirectX::XMMatrixTranspose(invCurrVP);
				cb->PrevViewProj = DirectX::XMMatrixTranspose(taaState.prevViewProj);
				cb->TexelAndParams = DirectX::SimpleMath::Vector4(
					1.0f / static_cast<float>(hdrW),
					1.0f / static_cast<float>(hdrH),
					settings.taaBlendFactor,
					settings.taaVarianceClampGamma
				);
				cb->FlagsAndPad = DirectX::SimpleMath::Vector4(taaState.valid ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
				context->Unmap(m_cbTAA.Get(), 0);
			}

			context->PSSetShader(m_taaPS.Get(), nullptr, 0);
			ID3D11Buffer* taaCBs[1] = { m_cbTAA.Get() };
			context->PSSetConstantBuffers(0, 1, taaCBs);
			ID3D11ShaderResourceView* taaSRVs[3] = {
				hdrSource.GetShaderResourceView(),
				taaState.history[taaState.readIdx].GetShaderResourceView(),
				hdrSource.GetDepthShaderResourceView()
			};
			context->PSSetShaderResources(0, 3, taaSRVs);
			context->Draw(3, 0);

			ID3D11ShaderResourceView* nullTaaSRVs[3] = { nullptr, nullptr, nullptr };
			context->PSSetShaderResources(0, 3, nullTaaSRVs);
			taaState.history[writeIdx].End(context);

			resolvedHdrSRV = taaState.history[writeIdx].GetShaderResourceView();
			taaState.readIdx = writeIdx;
			taaState.prevViewProj = currViewProj;
			taaState.frameIndex++;
			taaState.valid = true;
		}
		else
		{
			taaState.valid = false;
			taaState.prevViewProj = currViewProj;
		}

		// ------------------------------------------------------------------
		// DUAL-FILTER 4-MIP HDR BLOOM PYRAMID PASS
		// ------------------------------------------------------------------
		ID3D11ShaderResourceView* finalBloomSRV = nullptr;
		if (settings.enablePostProcess && settings.enableBloom && settings.bloomIntensity > 0.0001f && m_bloomPS)
		{
			int baseW = std::max(2, hdrSource.GetWidth() / 4);
			int baseH = std::max(2, hdrSource.GetHeight() / 4);

			for (int i = 0; i < 4; ++i)
			{
				int mipW = std::max(1, baseW >> i);
				int mipH = std::max(1, baseH >> i);
				m_bloomDownMips[i].Resize(device, mipW, mipH, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_UNKNOWN);
			}
			for (int i = 0; i < 3; ++i)
			{
				int mipW = std::max(1, baseW >> i);
				int mipH = std::max(1, baseH >> i);
				m_bloomUpMips[i].Resize(device, mipW, mipH, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_UNKNOWN);
			}

			context->PSSetShader(m_bloomPS.Get(), nullptr, 0);
			ID3D11Buffer* bloomCBs[1] = { m_cbBloom.Get() };
			context->PSSetConstantBuffers(0, 1, bloomCBs);

			// Downsample Chain (Mip 0..3)
			for (int i = 0; i < 4; ++i)
			{
				ID3D11ShaderResourceView* srcSRV = (i == 0)
					? resolvedHdrSRV
					: m_bloomDownMips[i - 1].GetShaderResourceView();
				int srcW = (i == 0) ? hdrSource.GetWidth()  : m_bloomDownMips[i - 1].GetWidth();
				int srcH = (i == 0) ? hdrSource.GetHeight() : m_bloomDownMips[i - 1].GetHeight();

				const float blackClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
				m_bloomDownMips[i].Begin(context, blackClear);

				D3D11_MAPPED_SUBRESOURCE mapped = {};
				if (SUCCEEDED(context->Map(m_cbBloom.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				{
					auto* cb = static_cast<CB_BloomPass*>(mapped.pData);
					cb->TexelSize = DirectX::SimpleMath::Vector2(1.0f / std::max(1, srcW), 1.0f / std::max(1, srcH));
					cb->Threshold = settings.bloomThreshold;
					cb->SoftKnee  = settings.bloomSoftKnee;
					cb->BloomTint = settings.bloomTint;
					cb->PassType  = (i == 0) ? 0 : 1;
					context->Unmap(m_cbBloom.Get(), 0);
				}

				context->PSSetShaderResources(0, 1, &srcSRV);
				context->Draw(3, 0);
				m_bloomDownMips[i].End(context);
			}

			// Upsample Chain (Mip 2..0)
			for (int i = 2; i >= 0; --i)
			{
				ID3D11ShaderResourceView* highMipSRV = m_bloomDownMips[i].GetShaderResourceView();
				ID3D11ShaderResourceView* lowMipSRV  = (i == 2)
					? m_bloomDownMips[3].GetShaderResourceView()
					: m_bloomUpMips[i + 1].GetShaderResourceView();
				int lowW = (i == 2) ? m_bloomDownMips[3].GetWidth()  : m_bloomUpMips[i + 1].GetWidth();
				int lowH = (i == 2) ? m_bloomDownMips[3].GetHeight() : m_bloomUpMips[i + 1].GetHeight();

				const float blackClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
				m_bloomUpMips[i].Begin(context, blackClear);

				D3D11_MAPPED_SUBRESOURCE mapped = {};
				if (SUCCEEDED(context->Map(m_cbBloom.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				{
					auto* cb = static_cast<CB_BloomPass*>(mapped.pData);
					cb->TexelSize = DirectX::SimpleMath::Vector2(1.0f / std::max(1, lowW), 1.0f / std::max(1, lowH));
					cb->Threshold = settings.bloomThreshold;
					cb->SoftKnee  = settings.bloomScatter; // Scatter factor during tent upsample
					cb->BloomTint = settings.bloomTint;
					cb->PassType  = 2;
					context->Unmap(m_cbBloom.Get(), 0);
				}

				ID3D11ShaderResourceView* upSRVs[2] = { highMipSRV, lowMipSRV };
				context->PSSetShaderResources(0, 2, upSRVs);
				context->Draw(3, 0);
				m_bloomUpMips[i].End(context);
			}

			finalBloomSRV = m_bloomUpMips[0].GetShaderResourceView();
		}

		// ------------------------------------------------------------------
		// UBER COLOR GRADING, SSAO, VOLUMETRIC FOG & TONEMAPPING PASS
		// ------------------------------------------------------------------
		// Gather directional light direction & color for Volumetric Fog God Rays
		DirectX::SimpleMath::Vector3 lightDir(0.5f, -1.0f, 0.5f);
		DirectX::SimpleMath::Vector3 lightColor(1.0f, 0.95f, 0.85f);
		if (gameContext.actorManager != nullptr)
		{
			for (const auto& [id, actor] : gameContext.actorManager->GetAllActors())
			{
				if (!actor || !actor->IsActive()) continue;
				if (auto* lc = actor->GetComponent<LightComponent>())
				{
					if (lc->GetLightType() != LightType::Directional) continue;

					if (auto* lt = actor->GetComponent<TransformComponent>())
					{
						lightDir = lt->GetWorldMatrix().Forward();
						if (lightDir.LengthSquared() < 0.0001f) lightDir = DirectX::SimpleMath::Vector3(0.5f, -1.0f, 0.5f);
						lightDir.Normalize();
					}
					DirectX::SimpleMath::Color c = lc->GetColor();
					lightColor = DirectX::SimpleMath::Vector3(c.R(), c.G(), c.B()) * lc->GetIntensity();
					break;
				}
			}
		}

		DirectX::SimpleMath::Matrix viewProj = view * proj;
		DirectX::SimpleMath::Matrix invViewProj = DirectX::SimpleMath::Matrix::Identity;
		if (std::abs(viewProj.Determinant()) > 1e-6f)
		{
			invViewProj = viewProj.Invert();
		}

		DirectX::SimpleMath::Matrix lightViewProj = DirectX::SimpleMath::Matrix::Identity;
		if (gameContext.shadowSystem != nullptr)
		{
			lightViewProj = gameContext.shadowSystem->GetLightViewProj();
		}

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (SUCCEEDED(context->Map(m_cbUber.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			auto* cb = static_cast<CB_PostProcessUber*>(mapped.pData);
			cb->InvViewProj   = invViewProj.Transpose();
			cb->ViewMatrix    = view.Transpose();
			cb->ProjMatrix    = proj.Transpose();
			cb->LightViewProj = lightViewProj.Transpose();

			cb->CameraPos = cameraPos;
			cb->Time      = static_cast<float>(gameContext.timer.GetTotalSeconds());

			float vpW = std::max(1.0f, destViewport.Width);
			float vpH = std::max(1.0f, destViewport.Height);
			cb->ViewportSize    = DirectX::SimpleMath::Vector2(vpW, vpH);
			cb->InvViewportSize = DirectX::SimpleMath::Vector2(1.0f / vpW, 1.0f / vpH);

			cb->LightDir   = lightDir;
			cb->NearZ      = 0.1f;
			cb->LightColor = lightColor;
			cb->FarZ       = 5000.0f;

			cb->EnablePostProcess   = settings.enablePostProcess ? 1 : 0;
			cb->TonemapMode         = settings.tonemapMode;
			cb->DebugViewMode       = settings.debugViewMode;
			cb->SplitScreenPosition = settings.splitScreenPosition;

			cb->EnableSSAO    = settings.enableSSAO ? 1 : 0;
			cb->SSAOIntensity = settings.ssaoIntensity;
			cb->SSAORadius    = settings.ssaoRadius;
			cb->SSAOBias      = settings.ssaoBias;

			cb->EnableFog              = settings.enableFog ? 1 : 0;
			cb->EnableVolumetricFog    = settings.enableVolumetricFog ? 1 : 0;
			cb->FogDensity             = settings.fogDensity;
			cb->FogStartDistance       = settings.fogStartDistance;
			cb->FogColor               = settings.fogColor;
			cb->FogMaxDistance         = settings.fogMaxDistance;
			cb->FogInscatterColor      = settings.fogInscatterColor;
			cb->FogBaseHeight          = settings.fogBaseHeight;
			cb->FogHeightFalloff       = settings.fogHeightFalloff;
			cb->FogAnisotropy          = settings.fogAnisotropy;
			cb->FogLightShaftIntensity = settings.fogLightShaftIntensity;
			cb->FogNoiseAmount         = settings.fogNoiseAmount;
			cb->FogNoiseScale          = settings.fogNoiseScale;
			cb->FogWindSpeed           = settings.fogWindSpeed;
			cb->FogRaymarchSteps       = settings.fogRaymarchSteps;

			cb->EnableBloom    = (settings.enableBloom && finalBloomSRV != nullptr) ? 1 : 0;
			cb->BloomTint      = settings.bloomTint;
			cb->BloomIntensity = settings.bloomIntensity;
			cb->BloomThreshold = settings.bloomThreshold;
			cb->BloomSoftKnee  = settings.bloomSoftKnee;
			cb->BloomScatter   = settings.bloomScatter;

			cb->EnableWhiteBalance = settings.enableWhiteBalance ? 1 : 0;
			cb->Temperature        = settings.temperature;
			cb->Tint               = settings.tint;

			cb->EnableColorGrading = settings.enableColorGrading ? 1 : 0;
			cb->PostExposure       = settings.postExposure;
			cb->ColorFilter        = settings.colorFilter;
			cb->Contrast           = settings.contrast;
			cb->Saturation         = settings.saturation;
			cb->HueShift           = settings.hueShift;

			cb->EnableLiftGammaGain = settings.enableLiftGammaGain ? 1 : 0;
			cb->Lift                = settings.lift;
			cb->Gamma               = settings.gamma;
			cb->Gain                = settings.gain;

			cb->EnableSplitToning = settings.enableSplitToning ? 1 : 0;
			cb->ShadowTint        = settings.shadowTint;
			cb->SplitBalance      = settings.splitBalance;
			cb->HighlightTint     = settings.highlightTint;

			cb->EnableVignette     = settings.enableVignette ? 1 : 0;
			cb->VignetteColor      = settings.vignetteColor;
			cb->VignetteIntensity  = settings.vignetteIntensity;
			cb->VignetteSmoothness = settings.vignetteSmoothness;

			cb->EnableChromaticAberration = settings.enableChromaticAberration ? 1 : 0;
			cb->ChromaticAberration       = settings.chromaticAberration;

			cb->EnableRadialBlur   = settings.enableRadialBlur ? 1 : 0;
			cb->RadialBlurCenter   = settings.radialBlurCenter;
			cb->RadialBlurStrength = settings.radialBlurStrength;

			cb->EnableSharpen   = settings.enableSharpen ? 1 : 0;
			cb->SharpenStrength = settings.sharpenStrength;

			cb->EnableFilmGrain    = settings.enableFilmGrain ? 1 : 0;
			cb->FilmGrainIntensity = settings.filmGrainIntensity;
			cb->EnableFXAA         = settings.enableFXAA ? 1 : 0;

			cb->FXAASubpix           = settings.fxaaSubpix;
			cb->FXAAEdgeThreshold    = settings.fxaaEdgeThreshold;
			cb->FXAAEdgeThresholdMin = settings.fxaaEdgeThresholdMin;
			cb->Padding0             = 0.0f;

			context->Unmap(m_cbUber.Get(), 0);
		}

		// ------------------------------------------------------------------
		// HALF-RESOLUTION PRE-INTEGRATED VOLUMETRIC FOG PASS
		// ------------------------------------------------------------------
		ID3D11ShaderResourceView* shadowSRV = (gameContext.shadowSystem != nullptr)
			? gameContext.shadowSystem->GetShadowMapSRV()
			: nullptr;

		const bool runVolumetricFog = settings.enablePostProcess && settings.enableFog && settings.enableVolumetricFog && (m_volumetricFogPS != nullptr);
		if (runVolumetricFog)
		{
			int fogW = std::max(1, static_cast<int>(destViewport.Width * 0.5f));
			int fogH = std::max(1, static_cast<int>(destViewport.Height * 0.5f));
			if (m_volumetricFogTarget.GetWidth() != fogW || m_volumetricFogTarget.GetHeight() != fogH)
			{
				m_volumetricFogTarget.Resize(device, fogW, fogH, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN);
			}

			const float clearFog[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			m_volumetricFogTarget.Begin(context, clearFog);

			context->PSSetShader(m_volumetricFogPS.Get(), nullptr, 0);
			ID3D11Buffer* fogCBs[1] = { m_cbUber.Get() };
			context->PSSetConstantBuffers(0, 1, fogCBs);

			ID3D11ShaderResourceView* fogSRVs[2] = {
				hdrSource.GetDepthShaderResourceView(),
				shadowSRV
			};
			context->PSSetShaderResources(0, 2, fogSRVs);

			context->Draw(3, 0);

			m_volumetricFogTarget.End(context);

			ID3D11ShaderResourceView* nullFogSRVs[2] = { nullptr, nullptr };
			context->PSSetShaderResources(0, 2, nullFogSRVs);
		}
		else if (m_volumetricFogTarget.GetShaderResourceView() == nullptr)
		{
			m_volumetricFogTarget.Resize(device, 16, 16, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN);
			const float clearFog[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			m_volumetricFogTarget.Begin(context, clearFog);
			m_volumetricFogTarget.End(context);
		}

		// ------------------------------------------------------------------
		// UBER COLOR GRADING, SSAO, VOLUMETRIC FOG & TONEMAPPING PASS
		// ------------------------------------------------------------------
		context->OMSetRenderTargets(1, &destRTV, nullptr);
		context->RSSetViewports(1, &destViewport);

		context->PSSetShader(m_uberPS.Get(), nullptr, 0);
		ID3D11Buffer* uberCBs[1] = { m_cbUber.Get() };
		context->PSSetConstantBuffers(0, 1, uberCBs);

		ID3D11ShaderResourceView* uberSRVs[5] = {
			resolvedHdrSRV,
			hdrSource.GetDepthShaderResourceView(),
			finalBloomSRV,
			shadowSRV,
			m_volumetricFogTarget.GetShaderResourceView()
		};
		context->PSSetShaderResources(0, 5, uberSRVs);

		context->Draw(3, 0);

		// Unbind SRVs to avoid resource hazards on subsequent passes
		ID3D11ShaderResourceView* nullSRVs[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
		context->PSSetShaderResources(0, 5, nullSRVs);
		context->OMSetDepthStencilState(nullptr, 0);
	}

	void PostProcessSystem::DrawStudioPanelGUI(GameContext& gameContext, ActorManager& actorManager)
	{
#if HEIN_WITH_EDITOR
		ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f), "LINEAR HDR PIPELINE & COLOR GRADING STUDIO");
		ImGui::Separator();

		// Determine camera position for live spatial weight display
		DirectX::SimpleMath::Vector3 camPos = DirectX::SimpleMath::Vector3::Zero;
		if (gameContext.mainCamera != nullptr)
		{
			DirectX::SimpleMath::Matrix v = gameContext.mainCamera->GetView();
			if (std::abs(v.Determinant()) > 1e-6f)
			{
				camPos = v.Invert().Translation();
			}
		}

		// Collect all PostProcessVolumeComponent actors in the scene
		std::vector<PostProcessVolumeComponent*> volumes;
		for (const auto& [id, actor] : actorManager.GetAllActors())
		{
			if (!actor) continue;
			if (auto* vol = actor->GetComponent<PostProcessVolumeComponent>())
			{
				volumes.push_back(vol);
			}
		}

		// Quick-Spawn Volume Toolbar
		float availW = ImGui::GetContentRegionAvail().x;
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.72f, 1.0f));
		if (ImGui::Button("+ Global Volume Actor", ImVec2(availW * 0.5f - 3.0f, 26.0f)))
		{
			Actor* volActor = actorManager.CreateActor(L"PostProcessVolume_Global");
			volActor->AddComponent<TransformComponent>();
			auto* volComp = volActor->AddComponent<PostProcessVolumeComponent>();
			volComp->SetIsGlobal(true);
			volComp->SetPriority(0);
			volComp->GetSettings() = m_defaultSettings;
			volActor->Start();
		}
		ImGui::SameLine();
		if (ImGui::Button("+ Local Zone Volume", ImVec2(-1.0f, 26.0f)))
		{
			Actor* volActor = actorManager.CreateActor(L"PostProcessVolume_Zone");
			auto* trans = volActor->AddComponent<TransformComponent>();
			trans->SetPosition(camPos);
			auto* volComp = volActor->AddComponent<PostProcessVolumeComponent>();
			volComp->SetIsGlobal(false);
			volComp->SetPriority(10);
			volComp->SetBlendRadius(60.0f);
			volComp->SetBlendDistance(20.0f);
			volComp->GetSettings().ApplyPreset(PostProcessPreset::CrimsonBossArena);
			volActor->Start();
		}
		ImGui::PopStyleColor();

		// Spatial Volume Stack Overview
		static int s_selectedVolumeIdx = -1;
		if (!volumes.empty())
		{
			ImGui::Separator();
			ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.35f, 1.0f), "Active Scene Post-Process Volumes (%d):", static_cast<int>(volumes.size()));
			for (int i = 0; i < static_cast<int>(volumes.size()); ++i)
			{
				PostProcessVolumeComponent* v = volumes[i];
				Actor* owner = v->GetOwner();
				std::string name = owner ? StringUtils::ToString(owner->GetTag()) : "Volume";
				float liveWeight = v->ShouldEvaluateForViewer(gameContext.activeViewerActorID) ? v->ComputeSpatialWeight(camPos) : 0.0f;

				ImGui::PushID(i);
				bool isSelected = (s_selectedVolumeIdx == i);
				const char* scopeTag = "Local";
				if (v->GetActivationScope() == PostProcessActivationScope::ActorActive)
				{
					scopeTag = "Actor";
				}
				else if (v->GetActivationScope() == PostProcessActivationScope::ActiveViewerOnly)
				{
					scopeTag = "Viewer";
				}
				else if (v->IsGlobal())
				{
					scopeTag = "Global";
				}
				char labelBuf[256];
				snprintf(labelBuf, sizeof(labelBuf), "%s [%s%s | Prio %d | Blend %.0f%%]",
					name.c_str(),
					scopeTag,
					v->IsOverrideGlobal() ? " OVERRIDE" : "",
					v->GetPriority(),
					liveWeight * 100.0f);

				if (ImGui::Selectable(labelBuf, isSelected))
				{
					s_selectedVolumeIdx = i;
				}
				ImGui::PopID();
			}

			if (s_selectedVolumeIdx >= static_cast<int>(volumes.size()))
			{
				s_selectedVolumeIdx = 0;
			}
			else if (s_selectedVolumeIdx < 0)
			{
				s_selectedVolumeIdx = 0;
			}
		}
		else
		{
			s_selectedVolumeIdx = -1;
			ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.28f, 1.0f), "Post-Processing Inactive: No PostProcessVolumeComponent in Scene");
			ImGui::TextWrapped("The viewport is currently rendering 100%% unedited raw HDR scene geometry. To activate tonemapping, bloom, and color grading, spawn a Global or Local volume using the buttons above.");
			ImGui::Spacing();
			if (ImGui::Button("Spawn Global Volume Actor Now", ImVec2(-1.0f, 32.0f)))
			{
				Actor* volActor = actorManager.CreateActor(L"PostProcessVolume_Global");
				volActor->AddComponent<TransformComponent>();
				auto* volComp = volActor->AddComponent<PostProcessVolumeComponent>();
				volComp->SetIsGlobal(true);
				volComp->SetPriority(0);
				volActor->Start();
				s_selectedVolumeIdx = 0;
			}
		}

		ImGui::Separator();

		// Edit either the selected scene volume or show dormant status
		if (s_selectedVolumeIdx >= 0 && s_selectedVolumeIdx < static_cast<int>(volumes.size()))
		{
			PostProcessVolumeComponent* activeVol = volumes[s_selectedVolumeIdx];
			const char* scopeLabels[] = {
				"Spatial (Global / Local)",
				"Actor Active",
				"Active Viewer Only"
			};
			int scopeIdx = static_cast<int>(activeVol->GetActivationScope());
			if (ImGui::Combo("Activation Scope", &scopeIdx, scopeLabels, IM_ARRAYSIZE(scopeLabels)))
			{
				activeVol->SetActivationScope(static_cast<PostProcessActivationScope>(scopeIdx));
			}
			bool overrideGlob = activeVol->IsOverrideGlobal();
			if (ImGui::Checkbox("Override Global Volume", &overrideGlob)) activeVol->SetOverrideGlobal(overrideGlob);
			int prio = activeVol->GetPriority();
			if (ImGui::InputInt("Priority", &prio)) activeVol->SetPriority(prio);
			float weight = activeVol->GetBlendWeight();
			if (ImGui::SliderFloat("Master Weight", &weight, 0.0f, 1.0f)) activeVol->SetBlendWeight(weight);
			if (activeVol->GetActivationScope() == PostProcessActivationScope::Spatial)
			{
				bool isGlob = activeVol->IsGlobal();
				if (ImGui::Checkbox("Is Global Volume", &isGlob)) activeVol->SetIsGlobal(isGlob);
				if (!isGlob)
				{
					float rad = activeVol->GetBlendRadius();
					if (ImGui::SliderFloat("Inner Radius", &rad, 1.0f, 500.0f)) activeVol->SetBlendRadius(rad);
					float dist = activeVol->GetBlendDistance();
					if (ImGui::SliderFloat("Falloff Distance", &dist, 0.5f, 200.0f)) activeVol->SetBlendDistance(dist);
				}
			}
			if (ImGui::Button("Trigger Impact Pulse Preview", ImVec2(-1.0f, 24.0f)))
			{
				activeVol->TriggerImpactPulse(0.018f, 0.045f, 0.35f, 0.35f);
			}
			ImGui::Separator();
			PostProcessVolumeComponent::DrawSettingsEditorGUI(activeVol->GetSettings(), "StudioActiveVol");
		}
		else
		{
			ImGui::TextDisabled("Add a volume to begin adjusting color wheels and post-process parameters.");
		}
#else
		(void)gameContext;
		(void)actorManager;
#endif
	}
}
