#include "pch.h"
#include "ParticleComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Components/TransformComponent.h"
#include "System/WindFieldSystem.h"
#include "Components/SocketAttachmentComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "Components/ColliderComponent/CapsuleColliderComponent.h"
#include "Message/Messenger.h"
#include "Framework/GameContext.h"
#include "Common/DeviceResources.h"
#include "Common/StringUtils.h"
#include "Effect/ReadData.h"
#include "Assets/AssetRegistry.h"
#include "DebugingTools/AssetPickerWidget.h"

#include <d3dcompiler.h>
#include <DirectXColors.h>
#include <DDSTextureLoader.h>
#include <WICTextureLoader.h>
#include <cmath>
#include <random>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#if HEIN_WITH_EDITOR
#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>
#include "DebugingTools/EditorUtils.h"
#endif

namespace HEIN
{
	// - Shared Engine GPU Shader & Procedural Texture Registry
	static Microsoft::WRL::ComPtr<ID3D11VertexShader>       s_universalParticleVS;
	static Microsoft::WRL::ComPtr<ID3D11PixelShader>        s_multiStyleParticlePS;
	static Microsoft::WRL::ComPtr<ID3D11SamplerState>       s_linearWrapSampler;
	static Microsoft::WRL::ComPtr<ID3D11SamplerState>       s_linearClampSampler;
	static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_sharedNoiseSRV;
	static Microsoft::WRL::ComPtr<ID3D11VertexShader>       s_universalTrailVS;
	static Microsoft::WRL::ComPtr<ID3D11PixelShader>        s_universalTrailPS;
	static Microsoft::WRL::ComPtr<ID3D11InputLayout>        s_trailInputLayout;

	static std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID3D11PixelShader>>        s_customPixelShaders;
	static std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> s_customTextureSRVs;
	static std::unordered_map<std::string, std::vector<ParticleEmitterSlot>>                 s_vfxAssetCache;
	static std::unordered_map<std::string, ParticleTrailModule>                            s_vfxTrailCache;
	static ID3D11Device*                                                                    s_cachedDevice = nullptr;

	static std::string NormalizeVFXAssetPath(std::string path)
	{
		path = NormalizeVirtualPath(std::move(path));
		const std::string lower = ToLowerAscii(path);
		const size_t resPos = lower.find("resources/");
		if (resPos != std::string::npos && (resPos == 0 || lower[resPos - 1] == '/'))
		{
			return "Resources/" + path.substr(resPos + 10);
		}
		return path;
	}

	static DirectX::SimpleMath::Vector4 TintColorPreserveLuminance(
		const DirectX::SimpleMath::Vector4& baseColor,
		const DirectX::SimpleMath::Vector4& tint)
	{
		const float lum = std::clamp(baseColor.x * 0.299f + baseColor.y * 0.587f + baseColor.z * 0.114f, 0.25f, 1.25f);
		const float scale = 0.45f + 0.55f * lum;
		return DirectX::SimpleMath::Vector4(
			tint.x * scale,
			tint.y * scale,
			tint.z * scale,
			baseColor.w * tint.w
		);
	}

	static void ApplyColorOverrideToSlot(
		ParticleEmitterSlot& slot,
		const DirectX::SimpleMath::Vector4& tint)
	{
		slot.startColor = TintColorPreserveLuminance(slot.startColor, tint);
		slot.midColor   = TintColorPreserveLuminance(slot.midColor, tint);
		slot.endColor   = TintColorPreserveLuminance(slot.endColor, tint);
	}

	static std::string MakeRuntimeSlotGroupKey(
		const std::string& assetPath,
		const std::string& cueName,
		const DirectX::SimpleMath::Vector4* colorOverride)
	{
		std::ostringstream oss;
		oss << NormalizeVFXAssetPath(assetPath) << "|" << cueName << "|";
		if (colorOverride)
		{
			oss << std::fixed << std::setprecision(3)
				<< colorOverride->x << "," << colorOverride->y << "," << colorOverride->z << "," << colorOverride->w;
		}
		else
		{
			oss << "raw";
		}
		return oss.str();
	}

	static ParticleComponent::TrailEmitQueryFunc s_trailEmitQuery;

	void ParticleComponent::SetTrailEmitQuery(TrailEmitQueryFunc query)
	{
		s_trailEmitQuery = std::move(query);
	}

	void ParticleComponent::ReleaseStaticGPUResources()
	{
		s_universalParticleVS.Reset();
		s_multiStyleParticlePS.Reset();
		s_linearWrapSampler.Reset();
		s_linearClampSampler.Reset();
		s_sharedNoiseSRV.Reset();
		s_universalTrailVS.Reset();
		s_universalTrailPS.Reset();
		s_trailInputLayout.Reset();
		s_customPixelShaders.clear();
		s_customTextureSRVs.clear();
		s_cachedDevice = nullptr;
	}

	void ParticleComponent::EnsureSharedResources(ID3D11Device* device)
	{
		if (!device) return;

		if (s_cachedDevice != device)
		{
			ReleaseStaticGPUResources();
			s_cachedDevice = device;
		}

		// - Initialize Universal Particle Billboard Shaders
		if (!s_universalParticleVS || !s_multiStyleParticlePS)
		{
			std::vector<uint8_t> vsData;
			std::vector<uint8_t> psData;
			bool loadedCso = false;

			try
			{
				vsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"Particle_VS.cso").c_str());
				psData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"Particle_PS.cso").c_str());
				loadedCso = !vsData.empty() && !psData.empty();
			}
			catch (...)
			{
				loadedCso = false;
			}



			const void* vsBytecode = nullptr;
			size_t vsBytecodeSize  = 0;
			const void* psBytecode = nullptr;
			size_t psBytecodeSize  = 0;
			Microsoft::WRL::ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;

			if (loadedCso)
			{
				vsBytecode     = vsData.data();
				vsBytecodeSize = vsData.size();
				psBytecode     = psData.data();
				psBytecodeSize = psData.size();
			}
			else
			{
				std::vector<std::wstring> vsCandidates = {
					L"External/Engine/Shaders/Particle_VS.hlsl",
					L"../External/Engine/Shaders/Particle_VS.hlsl"
				};
				for (const auto& path : vsCandidates)
				{
					if (SUCCEEDED(D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "vs_5_0", 0, 0, &vsBlob, &errBlob)))
					{
						vsBytecode     = vsBlob->GetBufferPointer();
						vsBytecodeSize = vsBlob->GetBufferSize();
						break;
					}
				}

				std::vector<std::wstring> psCandidates = {
					L"External/Engine/Shaders/Particle_PS.hlsl",
					L"../External/Engine/Shaders/Particle_PS.hlsl"
				};
				for (const auto& path : psCandidates)
				{
					if (SUCCEEDED(D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", 0, 0, &psBlob, &errBlob)))
					{
						psBytecode     = psBlob->GetBufferPointer();
						psBytecodeSize = psBlob->GetBufferSize();
						break;
					}
				}
			}

			if (vsBytecode && vsBytecodeSize > 0)
			{
				device->CreateVertexShader(vsBytecode, vsBytecodeSize, nullptr, s_universalParticleVS.ReleaseAndGetAddressOf());
			}
			if (psBytecode && psBytecodeSize > 0)
			{
				device->CreatePixelShader(psBytecode, psBytecodeSize, nullptr, s_multiStyleParticlePS.ReleaseAndGetAddressOf());
			}
		}

		// - Initialize Universal Ribbon Trail Shaders
		if (!s_universalTrailVS || !s_universalTrailPS || !s_trailInputLayout)
		{
			std::vector<uint8_t> vsData;
			std::vector<uint8_t> psData;
			bool loadedTrailCso = false;

			try
			{
				vsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"WeaponTrail_VS.cso").c_str());
				psData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"WeaponTrail_PS.cso").c_str());
				loadedTrailCso = !vsData.empty() && !psData.empty();
			}
			catch (...)
			{
				loadedTrailCso = false;
			}

			const void* vsBytecode = nullptr;
			size_t vsBytecodeSize  = 0;
			const void* psBytecode = nullptr;
			size_t psBytecodeSize  = 0;
			Microsoft::WRL::ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;

			if (loadedTrailCso)
			{
				vsBytecode     = vsData.data();
				vsBytecodeSize = vsData.size();
				psBytecode     = psData.data();
				psBytecodeSize = psData.size();
			}
			else
			{
				std::vector<std::wstring> vsCandidates = {
					L"External/Engine/Shaders/WeaponTrail_VS.hlsl",
					L"../External/Engine/Shaders/WeaponTrail_VS.hlsl"
				};
				for (const auto& path : vsCandidates)
				{
					if (SUCCEEDED(D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "vs_5_0", 0, 0, &vsBlob, &errBlob)))
					{
						vsBytecode     = vsBlob->GetBufferPointer();
						vsBytecodeSize = vsBlob->GetBufferSize();
						break;
					}
				}

				std::vector<std::wstring> psCandidates = {
					L"External/Engine/Shaders/WeaponTrail_PS.hlsl",
					L"../External/Engine/Shaders/WeaponTrail_PS.hlsl"
				};
				for (const auto& path : psCandidates)
				{
					if (SUCCEEDED(D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", 0, 0, &psBlob, &errBlob)))
					{
						psBytecode     = psBlob->GetBufferPointer();
						psBytecodeSize = psBlob->GetBufferSize();
						break;
					}
				}
			}

			if (vsBytecode && vsBytecodeSize > 0)
			{
				device->CreateVertexShader(vsBytecode, vsBytecodeSize, nullptr, s_universalTrailVS.ReleaseAndGetAddressOf());

				static const D3D11_INPUT_ELEMENT_DESC inputLayoutDesc[] =
				{
					{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
					{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
					{ "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0 }
				};

				device->CreateInputLayout(
					inputLayoutDesc,
					static_cast<UINT>(std::size(inputLayoutDesc)),
					vsBytecode,
					vsBytecodeSize,
					s_trailInputLayout.ReleaseAndGetAddressOf()
				);
			}

			if (psBytecode && psBytecodeSize > 0)
			{
				device->CreatePixelShader(psBytecode, psBytecodeSize, nullptr, s_universalTrailPS.ReleaseAndGetAddressOf());
			}
		}

		// - Linear Wrap & Clamp Sampler States
		auto ensureLinearSampler = [&](D3D11_TEXTURE_ADDRESS_MODE addressMode, Microsoft::WRL::ComPtr<ID3D11SamplerState>& outSampler)
		{
			if (outSampler) return;
			D3D11_SAMPLER_DESC sampDesc = {};
			sampDesc.Filter         = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sampDesc.AddressU       = addressMode;
			sampDesc.AddressV       = addressMode;
			sampDesc.AddressW       = addressMode;
			sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sampDesc.MinLOD         = 0.0f;
			sampDesc.MaxLOD         = D3D11_FLOAT32_MAX;
			device->CreateSamplerState(&sampDesc, outSampler.ReleaseAndGetAddressOf());
		};
		ensureLinearSampler(D3D11_TEXTURE_ADDRESS_WRAP, s_linearWrapSampler);
		ensureLinearSampler(D3D11_TEXTURE_ADDRESS_CLAMP, s_linearClampSampler);

		// - Shared Procedural In-Memory Noise Texture (Zero External Game Texture Dependency)
		if (!s_sharedNoiseSRV)
		{
			{
				constexpr int kDim = 64;
				std::vector<uint32_t> pixels(kDim * kDim);
				auto hash2D = [](int x, int y) -> float
				{
					int n = ((x & 63) * 73) ^ ((y & 63) * 199);
					n = (n << 13) ^ n;
					return 1.0f - static_cast<float>((n * (n * n * 15731 + 789221) + 1376312589) & 0x7fffffff) / 1073741824.0f;
				};

				for (int y = 0; y < kDim; ++y)
				{
					for (int x = 0; x < kDim; ++x)
					{
						float n0 = hash2D(x / 2, y / 2) * 0.5f + 0.5f;
						float n1 = hash2D(x, y) * 0.5f + 0.5f;
						float v  = std::clamp(n0 * 0.65f + n1 * 0.35f, 0.0f, 1.0f);
						uint8_t c = static_cast<uint8_t>(v * 255.0f);
						pixels[y * kDim + x] = (255u << 24) | (c << 16) | (c << 8) | c;
					}
				}

				D3D11_TEXTURE2D_DESC texDesc = {};
				texDesc.Width            = kDim;
				texDesc.Height           = kDim;
				texDesc.MipLevels        = 1;
				texDesc.ArraySize        = 1;
				texDesc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
				texDesc.SampleDesc.Count = 1;
				texDesc.Usage            = D3D11_USAGE_IMMUTABLE;
				texDesc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;

				D3D11_SUBRESOURCE_DATA initData = {};
				initData.pSysMem     = pixels.data();
				initData.SysMemPitch = kDim * sizeof(uint32_t);

				Microsoft::WRL::ComPtr<ID3D11Texture2D> noiseTex;
				if (SUCCEEDED(device->CreateTexture2D(&texDesc, &initData, noiseTex.GetAddressOf())))
				{
					device->CreateShaderResourceView(noiseTex.Get(), nullptr, s_sharedNoiseSRV.ReleaseAndGetAddressOf());
				}
			}
		}
	}

	ID3D11PixelShader* ParticleComponent::ResolvePixelShader(ID3D11Device* device, const std::string& shaderName)
	{
		EnsureSharedResources(device);

		std::string stem = shaderName;
		size_t lastSlash = stem.find_last_of("/\\");
		if (lastSlash != std::string::npos) stem = stem.substr(lastSlash + 1);
		size_t dotPos = stem.find_last_of('.');
		if (dotPos != std::string::npos) stem = stem.substr(0, dotPos);

		// - Procedural styles and all standard particle shaders route directly to the multi-style procedural shader
		if (stem.empty() ||
			stem == "Particle_PS" ||
			stem == "Default" ||
			stem == "HitEffect_PS" ||
			stem == "Particle_Eroded_PS" ||
			stem == "Particle_Streak_PS" ||
			stem == "Particle_Wisp_PS" ||
			stem == "Particle_Ring_PS" ||
			stem == "Particle_Square_PS" ||
			stem == "Particle_Diamond_PS" ||
			stem == "Particle_Octagon_PS" ||
			stem == "Particle_FourPointStar_PS" ||
			stem == "Particle_Cross_PS" ||
			stem == "Particle_Hexagon_PS" ||
			stem == "Particle_Triangle_PS" ||
			stem == "ParticleBlood_PS" ||
			stem == "ParticleSparks_PS")
		{
			return s_multiStyleParticlePS.Get();
		}

		auto it = s_customPixelShaders.find(shaderName);
		if (it != s_customPixelShaders.end())
		{
			return it->second ? it->second.Get() : s_multiStyleParticlePS.Get();
		}

		std::vector<std::wstring> csoCandidates = {
			AssetRegistry::ResolveShaderPathW(StringUtils::ToWString(stem) + L".cso"),
			StringUtils::ToWString(shaderName)
		};

		for (const auto& path : csoCandidates)
		{
			try
			{
				auto cso = DX::ReadData(path.c_str());
				if (!cso.empty())
				{
					Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;
					if (SUCCEEDED(device->CreatePixelShader(cso.data(), cso.size(), nullptr, ps.GetAddressOf())))
					{
						s_customPixelShaders[shaderName] = ps;
						return ps.Get();
					}
				}
			}
			catch (...) {}
		}

		std::vector<std::wstring> hlslCandidates = {
			L"External/Engine/Shaders/" + StringUtils::ToWString(stem) + L".hlsl",
			L"../External/Engine/Shaders/" + StringUtils::ToWString(stem) + L".hlsl",
			StringUtils::ToWString(shaderName)
		};

		for (const auto& path : hlslCandidates)
		{
			Microsoft::WRL::ComPtr<ID3DBlob> psBlob, errBlob;
			if (SUCCEEDED(D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", 0, 0, &psBlob, &errBlob)))
			{
				Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;
				if (SUCCEEDED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, ps.GetAddressOf())))
				{
					s_customPixelShaders[shaderName] = ps;
					return ps.Get();
				}
			}
		}

		// - Cache nullptr so failed lookups never hit disk again
		s_customPixelShaders[shaderName] = nullptr;
		return s_multiStyleParticlePS.Get();
	}

	ID3D11ShaderResourceView* ParticleComponent::ResolveTextureSRV(ID3D11Device* device, const std::string& customTexturePath)
	{
		EnsureSharedResources(device);
		if (customTexturePath.empty())
		{
			return s_sharedNoiseSRV.Get();
		}

		auto it = s_customTextureSRVs.find(customTexturePath);
		if (it != s_customTextureSRVs.end() && it->second)
		{
			return it->second.Get();
		}

		const std::wstring wpath = AssetRegistry::ResolvePathW(StringUtils::ToWString(customTexturePath));
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
		if (FAILED(DirectX::CreateDDSTextureFromFile(device, wpath.c_str(), nullptr, srv.GetAddressOf())))
		{
			DirectX::CreateWICTextureFromFile(device, wpath.c_str(), nullptr, srv.GetAddressOf());
		}

		if (srv)
		{
			s_customTextureSRVs[customTexturePath] = srv;
			return srv.Get();
		}

		return s_sharedNoiseSRV.Get();
	}

	float ParticleComponent::RandomRange(float minVal, float maxVal)
	{
		static thread_local std::mt19937 rng{ std::random_device{}() };
		if (minVal > maxVal) std::swap(minVal, maxVal);
		std::uniform_real_distribution<float> dist(minVal, maxVal);
		return dist(rng);
	}

	void ParticleComponent::EnsurePoolGPUResources(ID3D11Device* device, GPUParticlePool& pool)
	{
		if (!device) return;
		EnsureSharedResources(device);

		if (!pool.structuredBuffer || !pool.structuredSRV)
		{
			D3D11_BUFFER_DESC sbDesc = {};
			sbDesc.ByteWidth           = static_cast<UINT>(sizeof(GPUParticleSeed) * kMaxParticles);
			sbDesc.Usage               = D3D11_USAGE_DYNAMIC;
			sbDesc.BindFlags           = D3D11_BIND_SHADER_RESOURCE;
			sbDesc.CPUAccessFlags      = D3D11_CPU_ACCESS_WRITE;
			sbDesc.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			sbDesc.StructureByteStride = sizeof(GPUParticleSeed);

			D3D11_SUBRESOURCE_DATA initData = {};
			initData.pSysMem = pool.cpuSeeds.data();

			if (SUCCEEDED(device->CreateBuffer(&sbDesc, &initData, pool.structuredBuffer.ReleaseAndGetAddressOf())))
			{
				D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
				srvDesc.Format              = DXGI_FORMAT_UNKNOWN;
				srvDesc.ViewDimension       = D3D11_SRV_DIMENSION_BUFFER;
				srvDesc.Buffer.FirstElement = 0;
				srvDesc.Buffer.NumElements  = static_cast<UINT>(kMaxParticles);
				device->CreateShaderResourceView(pool.structuredBuffer.Get(), &srvDesc, pool.structuredSRV.ReleaseAndGetAddressOf());
			}
		}

		if (!m_cbParticleFrame)
		{
			D3D11_BUFFER_DESC cbDesc = {};
			cbDesc.ByteWidth      = sizeof(CB_ParticleFrame);
			cbDesc.Usage          = D3D11_USAGE_DYNAMIC;
			cbDesc.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
			cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			device->CreateBuffer(&cbDesc, nullptr, m_cbParticleFrame.ReleaseAndGetAddressOf());
		}
	}

	void ParticleComponent::EnsureTrailGPUResources(ID3D11Device* device)
	{
		if (!device) return;
		EnsureSharedResources(device);

		if (!m_trailDynamicVB)
		{
			D3D11_BUFFER_DESC vbDesc = {};
			vbDesc.Usage          = D3D11_USAGE_DYNAMIC;
			vbDesc.ByteWidth      = static_cast<UINT>(sizeof(TrailVertex) * kMaxTrailVertices);
			vbDesc.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
			vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			device->CreateBuffer(&vbDesc, nullptr, m_trailDynamicVB.ReleaseAndGetAddressOf());
		}

		if (!m_cbTrail)
		{
			D3D11_BUFFER_DESC cbDesc = {};
			cbDesc.Usage          = D3D11_USAGE_DYNAMIC;
			cbDesc.ByteWidth      = sizeof(CB_TrailParams);
			cbDesc.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
			cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			device->CreateBuffer(&cbDesc, nullptr, m_cbTrail.ReleaseAndGetAddressOf());
		}
	}

	void ParticleComponent::RegisterToWielderMessages()
	{
		if (!m_owner) return;

		ActorID listenID = INVALID_ACTOR_ID;

		// - Socket attachment owner (wielder actor holding the weapon)
		if (auto* socketAttach = m_owner->GetComponent<SocketAttachmentComponent>())
		{
			listenID = socketAttach->GetSocketOwnerActorID();
			if (m_actorManager && listenID != INVALID_ACTOR_ID && !m_actorManager->GetActor(listenID))
			{
				listenID = INVALID_ACTOR_ID;
			}
		}

		// - Hierarchy parent actor
		if (listenID == INVALID_ACTOR_ID && m_owner->GetParentID() != INVALID_ACTOR_ID)
		{
			listenID = m_owner->GetParentID();
			if (m_actorManager && !m_actorManager->GetActor(listenID))
			{
				listenID = INVALID_ACTOR_ID;
			}
		}

		// - Explicit owner ID (must not be the weapon itself)
		if (listenID == INVALID_ACTOR_ID && m_owner->GetOwnerID() != INVALID_ACTOR_ID && m_owner->GetOwnerID() != m_owner->GetID())
		{
			listenID = m_owner->GetOwnerID();
			if (m_actorManager && !m_actorManager->GetActor(listenID))
			{
				listenID = INVALID_ACTOR_ID;
			}
		}
		if (listenID != INVALID_ACTOR_ID && listenID != m_registeredListenID)
		{
			Messenger* msg = Messenger::GetInstance();
			if (!msg)
			{
				return;
			}
			if (m_registeredListenID != INVALID_ACTOR_ID)
			{
				msg->UnRegisterObserver(this);
			}
			msg->Register(listenID, this);
			m_registeredListenID = listenID;
		}
	}

	ParticleComponent::ParticleComponent(Actor* owner, ActorManager* manager)
		: IComponent(owner)
		, m_actorManager(manager)
	{
	}

	ParticleComponent::~ParticleComponent()
	{
		if (Messenger* msg = Messenger::GetInstance())
		{
			msg->UnRegisterObserver(this);
		}
	}

	void ParticleComponent::Start()
	{
		Clear();
		if (m_trail.enabled && !m_trail.hasCustomOffsets)
		{
			AutoFitOffsetsFromWeapon();
		}
		RegisterToWielderMessages();
	}

	void ParticleComponent::Clear()
	{
		m_gameplayPool.Reset();
		m_gameplayTrail.Clear();
		m_pendingGameplayEmissions.clear();
		ClearAdHocCueInstances();

#if HEIN_WITH_EDITOR
		m_previewPool.Reset();
		m_previewAdHocPool.Reset();
		m_previewTrail.Clear();
		m_pendingPreviewEmissions.clear();
#endif
	}

	void ParticleComponent::OnMessageAccepted(Message::MessageID messageID)
	{
		if (messageID == Message::HITBOX_ACTIVATE)
		{
			if (!m_isTrailEmitting)
			{
				m_gameplayTrail.Clear();
			}
			m_isTrailEmitting = true;
		}
		else if (messageID == Message::HITBOX_DEACTIVATE)
		{
			m_isTrailEmitting = false;
		}
		else if (messageID == Message::HITBOX_RESET)
		{
			m_gameplayTrail.Clear();
		}
	}

	static void ResolveActorRigidAnchor(
		Actor* owner,
		DirectX::SimpleMath::Vector3& outPos,
		DirectX::SimpleMath::Vector3& outRight,
		DirectX::SimpleMath::Vector3& outUp,
		DirectX::SimpleMath::Vector3& outFwd)
	{
		outPos   = DirectX::SimpleMath::Vector3::Zero;
		outUp    = DirectX::SimpleMath::Vector3::UnitY;
		outFwd   = DirectX::SimpleMath::Vector3::UnitZ;
		outRight = outFwd.Cross(outUp);
		outRight.Normalize();

		if (owner)
		{
			if (auto* transform = owner->GetComponent<TransformComponent>())
			{
				const DirectX::SimpleMath::Matrix worldMat = transform->GetWorldMatrix();
				outPos = worldMat.Translation();
				outFwd = worldMat.Forward();
				outFwd.y = 0.0f;
				if (outFwd.LengthSquared() > 0.0001f) outFwd.Normalize();
				else outFwd = DirectX::SimpleMath::Vector3::UnitZ;

				outRight = outFwd.Cross(outUp);
				if (outRight.LengthSquared() > 0.0001f) outRight.Normalize();
				else outRight = DirectX::SimpleMath::Vector3::Right;
			}
		}
	}

	void ParticleComponent::ComputeOrthonormalBasis(
		const DirectX::SimpleMath::Vector3& forwardDir,
		DirectX::SimpleMath::Vector3& outRight,
		DirectX::SimpleMath::Vector3& outUp)
	{
		DirectX::SimpleMath::Vector3 fwd = forwardDir;
		if (fwd.LengthSquared() < 0.0001f)
		{
			fwd = DirectX::SimpleMath::Vector3::UnitZ;
		}
		fwd.Normalize();

		DirectX::SimpleMath::Vector3 upRef = (std::abs(fwd.y) > 0.95f)
			? DirectX::SimpleMath::Vector3::UnitZ
			: DirectX::SimpleMath::Vector3::UnitY;

		outRight = fwd.Cross(upRef);
		if (outRight.LengthSquared() < 0.0001f)
		{
			outRight = DirectX::SimpleMath::Vector3::Right;
		}
		outRight.Normalize();

		outUp = outRight.Cross(fwd);
		outUp.Normalize();
	}

	void ParticleComponent::ProcessPendingEmissions(
		std::vector<PendingSlotEmission>& queue,
		GPUParticlePool& pool,
		float deltaTime)
	{
		if (queue.empty()) return;

		for (size_t i = 0; i < queue.size(); )
		{
			queue[i].remainingDelay -= deltaTime;
			if (queue[i].remainingDelay <= 0.0f)
			{
				PendingSlotEmission entry = queue[i];
				queue.erase(queue.begin() + static_cast<ptrdiff_t>(i));

				const ParticleEmitterSlot* slotPtr = GetSlotConst(entry.slotIndex);
				const bool hasValidSlot = (slotPtr != nullptr);
				const bool isForwardSlot = hasValidSlot
					&& (slotPtr->orientationMode == ParticleOrientationMode::EmitterForwardPlane);
				const bool isAttachedSlot = hasValidSlot
					&& slotPtr->attachToOwner
					&& (m_owner != nullptr);

				DirectX::SimpleMath::Vector3 emitPos = entry.worldPos;
				DirectX::SimpleMath::Vector3 emitDir = entry.dir;
				bool isLocalActorSpace = false;

				if (entry.followOwnerActor && m_owner)
				{
					const bool resolveForward = entry.followOwnerForward || isForwardSlot;
					if (isAttachedSlot)
					{
						emitPos = entry.localOffset;
						emitDir = resolveForward
							? DirectX::SimpleMath::Vector3::UnitZ
							: DirectX::SimpleMath::Vector3::UnitY;
						isLocalActorSpace = true;
					}
					else
					{
						DirectX::SimpleMath::Vector3 resolvedDir = entry.dir;
						ResolveActorEmitTransform(m_owner, entry.localOffset, resolveForward, emitPos, resolvedDir);
						if (resolveForward)
						{
							emitDir = resolvedDir;
						}
					}
				}

				SpawnSlotIntoPool(
					pool,
					entry.slotIndex,
					emitPos,
					emitDir,
					entry.intensityMultiplier,
					-1,
					entry.localRotationDeg,
					isLocalActorSpace
				);
			}
			else
			{
				++i;
			}
		}
	}

	void ParticleComponent::Update(float deltaTime)
	{
		if (!m_owner || !m_owner->IsActive()) return;

		ProcessPendingEmissions(m_pendingGameplayEmissions, m_gameplayPool, deltaTime);

		// - Update Continuous Rate-Over-Time Emitter Slots
		for (size_t i = 0; i < m_emitters.size(); ++i)
		{
			auto& slot = m_emitters[i];
			if (!slot.enabled || !slot.looping || slot.rateOverTime <= 0.0f) continue;

			slot.emissionAccumulator += slot.rateOverTime * deltaTime;
			if (slot.emissionAccumulator >= 1.0f)
			{
				int toSpawn = static_cast<int>(std::floor(slot.emissionAccumulator));
				slot.emissionAccumulator -= static_cast<float>(toSpawn);

				const bool isForwardSlot = (slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane);
				DirectX::SimpleMath::Vector3 worldPos = DirectX::SimpleMath::Vector3::Zero;
				DirectX::SimpleMath::Vector3 emitDir  = DirectX::SimpleMath::Vector3::UnitY;
				bool isLocalActorSpace = false;

				if (slot.attachToOwner && m_owner)
				{
					emitDir = isForwardSlot
						? DirectX::SimpleMath::Vector3::UnitZ
						: DirectX::SimpleMath::Vector3::UnitY;
					isLocalActorSpace = true;
				}
				else
				{
					DirectX::SimpleMath::Vector3 aPos, aRight, aUp, aFwd;
					ResolveActorRigidAnchor(m_owner, aPos, aRight, aUp, aFwd);
					worldPos = aPos;
					if (isForwardSlot)
					{
						emitDir = aFwd;
					}
					else
					{
						worldPos.y += m_impactHeightOffset;
					}
				}

				SpawnSlotIntoPool(
					m_gameplayPool,
					i,
					worldPos,
					emitDir,
					1.0f,
					toSpawn,
					DirectX::SimpleMath::Vector3::Zero,
					isLocalActorSpace
				);
			}
		}
	}

	void ParticleComponent::UpdatePoolActiveCounts(GPUParticlePool& pool) const
	{
		const size_t totalSlots = GetTotalSlotCount();
		pool.slotActiveCounts.assign(totalSlots, 0);

		const size_t scanLimit = (std::min)(pool.highWaterCount, kMaxParticles);
		size_t activeCount = 0;
		size_t maxActiveIdxPlusOne = 0;
		for (size_t i = 0; i < scanLimit; ++i)
		{
			const auto& seed = pool.cpuSeeds[i];
			const float age = pool.simTime - seed.spawnTime;
			if (seed.lifetime > 0.001f && age >= 0.0f && age < seed.lifetime)
			{
				++activeCount;
				maxActiveIdxPlusOne = i + 1;
				if (seed.slotIndex < totalSlots)
				{
					++pool.slotActiveCounts[seed.slotIndex];
				}
			}
		}

		pool.activeCount = activeCount;
		if (activeCount == 0)
		{
			pool.highWaterCount = 0;
			pool.nextCursor = 0;
		}
	}

	void ParticleComponent::LateUpdate(float deltaTime)
	{
		if (!m_owner || !m_owner->IsActive()) return;

		m_gameplayPool.simTime += deltaTime;

		// - Count Active Billboard Particles & Per-Slot Counts
		UpdatePoolActiveCounts(m_gameplayPool);

		// - Ribbon Trail Module LateUpdate (Only active if trail module enabled)
		if (!m_trail.enabled) return;

		RegisterToWielderMessages();

		Actor* wielder = nullptr;
		if (m_actorManager && m_registeredListenID != INVALID_ACTOR_ID)
		{
			wielder = m_actorManager->GetActor(m_registeredListenID);
		}

		if (wielder && wielder->IsHitstopped())
		{
			return;
		}

		bool shouldEmit = m_isTrailEmitting || m_alwaysEmitPreview;
		if (!shouldEmit && s_trailEmitQuery && s_trailEmitQuery(m_owner))
		{
			shouldEmit = true;
		}

		if (!shouldEmit && m_gameplayTrail.count == 0)
		{
			return;
		}

		float effectiveDt = (deltaTime > 0.0f) ? deltaTime : (m_alwaysEmitPreview ? 0.016f : 0.0f);
		m_gameplayTrail.elapsedTime += effectiveDt;

		if (effectiveDt > 0.0f && m_gameplayTrail.count > 0)
		{
			for (size_t i = 0; i < m_gameplayTrail.count; ++i)
			{
				m_gameplayTrail.GetKnot(i).age += effectiveDt;
			}

			while (m_gameplayTrail.count > 0 && m_gameplayTrail.GetKnot(m_gameplayTrail.count - 1).age >= m_trail.lifetime)
			{
				--m_gameplayTrail.count;
			}
		}

		if (!shouldEmit) return;

		if (auto* socketAttach = m_owner->GetComponent<SocketAttachmentComponent>())
		{
			socketAttach->LateUpdate(0.0f);
		}

		auto* transform = m_owner->GetComponent<TransformComponent>();
		if (!transform) return;

		const DirectX::SimpleMath::Matrix worldMat = transform->GetWorldMatrix();
		const DirectX::SimpleMath::Vector3 baseWorld = DirectX::SimpleMath::Vector3::Transform(m_trail.baseOffset, worldMat);
		const DirectX::SimpleMath::Vector3 tipWorld  = DirectX::SimpleMath::Vector3::Transform(m_trail.tipOffset, worldMat);

		if (m_gameplayTrail.count == 0)
		{
			m_gameplayTrail.PushKnot(baseWorld, tipWorld);
			return;
		}

		const float minDistSq = m_trail.minVertexDistance * m_trail.minVertexDistance;
		const float tipDistSq  = DirectX::SimpleMath::Vector3::DistanceSquared(tipWorld, m_gameplayTrail.GetKnot(0).tipWorld);
		const float baseDistSq = DirectX::SimpleMath::Vector3::DistanceSquared(baseWorld, m_gameplayTrail.GetKnot(0).baseWorld);

		if (tipDistSq >= minDistSq || baseDistSq >= minDistSq)
		{
			m_gameplayTrail.PushKnot(baseWorld, tipWorld);
		}
		else
		{
			m_gameplayTrail.GetKnot(0).baseWorld = baseWorld;
			m_gameplayTrail.GetKnot(0).tipWorld  = tipWorld;
			m_gameplayTrail.GetKnot(0).age       = 0.0f;
		}
	}

	static void ComputeRotatedPlaneBasis(
		ParticleOrientationMode orientMode,
		const DirectX::SimpleMath::Vector3& baseDir,
		const DirectX::SimpleMath::Vector3& anchorRight,
		const DirectX::SimpleMath::Vector3& anchorUp,
		const DirectX::SimpleMath::Vector3& anchorFwd,
		const DirectX::SimpleMath::Vector3& eulerDeg,
		DirectX::SimpleMath::Vector3& outPlaneRight,
		DirectX::SimpleMath::Vector3& outPlaneUp,
		DirectX::SimpleMath::Vector3& outEmitForward)
	{
		using namespace DirectX::SimpleMath;
		const bool isWorldFlat = (orientMode == ParticleOrientationMode::WorldFlatXZ);
		const bool hasRot      = (eulerDeg.LengthSquared() > 1e-6f);

		const Matrix rotMat = hasRot
			? Matrix::CreateFromYawPitchRoll(
				DirectX::XMConvertToRadians(eulerDeg.y),
				DirectX::XMConvertToRadians(eulerDeg.x),
				DirectX::XMConvertToRadians(eulerDeg.z))
			: Matrix::Identity;

		if (isWorldFlat)
		{
			outPlaneRight = Vector3::TransformNormal(Vector3::Right, rotMat);
			outPlaneUp    = Vector3::TransformNormal(Vector3::UnitZ, rotMat);
			const Vector3 rotatedNormal = Vector3::TransformNormal(Vector3::Up, rotMat);
			outEmitForward = hasRot ? rotatedNormal : baseDir;
		}
		else
		{
			const Vector3 lx = Vector3::TransformNormal(Vector3::Right, rotMat);
			const Vector3 ly = Vector3::TransformNormal(Vector3::Up,    rotMat);
			const Vector3 lz = Vector3::TransformNormal(Vector3::UnitZ, rotMat);
			outPlaneRight  = anchorRight * lx.x + anchorUp * lx.y + anchorFwd * lx.z;
			outPlaneUp     = anchorRight * ly.x + anchorUp * ly.y + anchorFwd * ly.z;
			outEmitForward = anchorRight * lz.x + anchorUp * lz.y + anchorFwd * lz.z;
		}

		outPlaneRight.Normalize();
		outPlaneUp.Normalize();
		outEmitForward.Normalize();
	}

	ParticleEmitterSlot* ParticleComponent::GetSlotMutable(size_t unifiedIndex) noexcept
	{
		if (unifiedIndex < m_emitters.size())
		{
			return &m_emitters[unifiedIndex];
		}
		const size_t runtimeIdx = unifiedIndex - m_emitters.size();
		if (runtimeIdx < m_runtimeSlots.size())
		{
			return &m_runtimeSlots[runtimeIdx];
		}
		return nullptr;
	}

	const ParticleEmitterSlot* ParticleComponent::GetSlotConst(size_t unifiedIndex) const noexcept
	{
		if (unifiedIndex < m_emitters.size())
		{
			return &m_emitters[unifiedIndex];
		}
		const size_t runtimeIdx = unifiedIndex - m_emitters.size();
		if (runtimeIdx < m_runtimeSlots.size())
		{
			return &m_runtimeSlots[runtimeIdx];
		}
		return nullptr;
	}

	void ParticleComponent::SpawnSlotIntoPool(
		GPUParticlePool& pool,
		size_t slotIndex,
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector3& dir,
		float intensityMultiplier,
		int overrideCount,
		const DirectX::SimpleMath::Vector3& extraRotationDeg,
		bool spawnIsActorLocal)
	{
		ParticleEmitterSlot* slotPtr = GetSlotMutable(slotIndex);
		if (!slotPtr || !slotPtr->enabled) return;
		auto& slot = *slotPtr;

		float clampedIntensity = std::clamp(intensityMultiplier, 0.35f, 3.0f);
		DirectX::SimpleMath::Vector3 baseDir = dir;
		if (baseDir.LengthSquared() < 0.0001f)
		{
			baseDir = DirectX::SimpleMath::Vector3::UnitY;
		}
		baseDir.Normalize();

		const bool isForwardPlane  = (slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane);
		const bool isAttachedLocal = slot.attachToOwner && (&pool == &m_gameplayPool) && (m_owner != nullptr);

		DirectX::SimpleMath::Vector3 emitBasePos = worldPos;
		DirectX::SimpleMath::Vector3 anchorRight = DirectX::SimpleMath::Vector3::Right;
		DirectX::SimpleMath::Vector3 anchorUp    = DirectX::SimpleMath::Vector3::UnitY;
		DirectX::SimpleMath::Vector3 anchorFwd   = DirectX::SimpleMath::Vector3::UnitZ;

		if (isAttachedLocal)
		{
			if (!spawnIsActorLocal)
			{
				DirectX::SimpleMath::Vector3 aPos, aRight, aUp, aFwd;
				ResolveActorRigidAnchor(m_owner, aPos, aRight, aUp, aFwd);
				const DirectX::SimpleMath::Vector3 relPos = worldPos - aPos;
				emitBasePos = DirectX::SimpleMath::Vector3(
					relPos.Dot(aRight),
					relPos.Dot(aUp),
					relPos.Dot(aFwd)
				);
				DirectX::SimpleMath::Vector3 localDir(
					baseDir.Dot(aRight),
					baseDir.Dot(aUp),
					baseDir.Dot(aFwd)
				);
				if (localDir.LengthSquared() > 0.0001f)
				{
					localDir.Normalize();
					baseDir = localDir;
				}
				else
				{
					baseDir = DirectX::SimpleMath::Vector3::UnitZ;
				}
			}

			// Canonical actor-local coordinates map (Right, Up, Fwd) directly through AnchorWorld.
			if ((baseDir - DirectX::SimpleMath::Vector3::UnitZ).LengthSquared() < 0.0001f)
			{
				anchorRight = DirectX::SimpleMath::Vector3::Right;
				anchorUp    = DirectX::SimpleMath::Vector3::UnitY;
				anchorFwd   = DirectX::SimpleMath::Vector3::UnitZ;
			}
			else
			{
				DirectX::SimpleMath::Vector3 upRef = (std::abs(baseDir.y) > 0.95f)
					? DirectX::SimpleMath::Vector3::UnitZ
					: DirectX::SimpleMath::Vector3::UnitY;
				anchorRight = upRef.Cross(baseDir);
				if (anchorRight.LengthSquared() < 0.0001f) anchorRight = DirectX::SimpleMath::Vector3::Right;
				anchorRight.Normalize();
				anchorUp  = baseDir.Cross(anchorRight);
				anchorUp.Normalize();
				anchorFwd = baseDir;
			}
		}
		else
		{
			ComputeOrthonormalBasis(baseDir, anchorRight, anchorUp);
			anchorFwd = baseDir;
		}

		const bool useLocalAxes = isAttachedLocal || isForwardPlane || slot.attachToOwner;
		const DirectX::SimpleMath::Vector3 originWorld = useLocalAxes
			? (emitBasePos + anchorRight * slot.localOffset.x + anchorUp * slot.localOffset.y + anchorFwd * slot.localOffset.z)
			: (emitBasePos + slot.localOffset);

		const DirectX::SimpleMath::Vector3 totalRotDeg = slot.localRotationDeg + extraRotationDeg;
		DirectX::SimpleMath::Vector3 emitFwd = anchorFwd;
		ComputeRotatedPlaneBasis(
			slot.orientationMode,
			baseDir,
			anchorRight,
			anchorUp,
			anchorFwd,
			totalRotDeg,
			slot.runtimeRight,
			slot.runtimeUp,
			emitFwd
		);

		const DirectX::SimpleMath::Vector3& planeU = slot.runtimeRight;
		const DirectX::SimpleMath::Vector3& planeV = slot.runtimeUp;

		static constexpr int kHexAxialCoords[19][2] = {
			{  0,  0 },
			{  1,  0 }, {  0,  1 }, { -1,  1 }, { -1,  0 }, {  0, -1 }, {  1, -1 },
			{  2,  0 }, {  1,  1 }, {  0,  2 }, { -1,  2 }, { -2,  2 }, { -2,  1 },
			{ -2,  0 }, { -1, -1 }, {  0, -2 }, {  1, -2 }, {  2, -2 }, {  2, -1 }
		};

		int spawnCount = (overrideCount > 0) ? overrideCount : static_cast<int>(std::round(slot.burstCount * clampedIntensity));
		spawnCount = std::clamp(spawnCount, 1, static_cast<int>(kMaxParticles / 4));

		float speedScale = std::sqrt(clampedIntensity);
		float sizeScale  = std::sqrt(clampedIntensity);

		for (int i = 0; i < spawnCount; ++i)
		{
			DirectX::SimpleMath::Vector3 offset(
				RandomRange(-slot.spawnRadius, slot.spawnRadius),
				RandomRange(-slot.spawnRadius, slot.spawnRadius),
				RandomRange(-slot.spawnRadius, slot.spawnRadius)
			);
			bool hasInitialVelOverride = false;
			DirectX::SimpleMath::Vector3 initialVelOverride = DirectX::SimpleMath::Vector3::Zero;

			if (slot.shape == ParticleSpawnShape::Point)
			{
				offset = DirectX::SimpleMath::Vector3::Zero;
			}
			else if (slot.shape == ParticleSpawnShape::CircleRing)
			{
				float angle = (spawnCount > 1)
					? (6.2831853f * static_cast<float>(i) / static_cast<float>(spawnCount))
					: 0.0f;
				if (slot.spreadCone > 0.001f)
				{
					angle += RandomRange(-slot.spreadCone * 0.1f, slot.spreadCone * 0.1f);
				}
				offset = (planeU * std::cos(angle) + planeV * std::sin(angle)) * slot.spawnRadius;
			}
			else if (slot.shape == ParticleSpawnShape::HexLattice)
			{
				const int idx = i % 19;
				const int q = kHexAxialCoords[idx][0];
				const int r = kHexAxialCoords[idx][1];
				const float tilePitch = slot.sizeStart * 1.44f * sizeScale;
				const float lx = tilePitch * (static_cast<float>(q) + static_cast<float>(r) * 0.5f);
				const float ly = tilePitch * (static_cast<float>(r) * 0.8660254f);
				const DirectX::SimpleMath::Vector3 targetOffset = planeU * lx + planeV * ly;

				if (slot.spawnRadius > 0.01f && slot.drag > 0.5f)
				{
					DirectX::SimpleMath::Vector3 scatterDir = targetOffset;
					if (scatterDir.LengthSquared() < 0.0001f)
					{
						scatterDir = emitFwd;
					}
					else
					{
						scatterDir.Normalize();
					}
					const float scatterDist = slot.spawnRadius * RandomRange(0.75f, 1.25f);
					const DirectX::SimpleMath::Vector3 scatterVec = scatterDir * scatterDist;
					offset = targetOffset + scatterVec;
					initialVelOverride = -scatterVec * slot.drag;
					hasInitialVelOverride = true;
				}
				else
				{
					offset = targetOffset;
				}
			}

			DirectX::SimpleMath::Vector3 launchDir = emitFwd;
			if (slot.shape == ParticleSpawnShape::Sphere)
			{
				launchDir = DirectX::SimpleMath::Vector3(
					RandomRange(-1.0f, 1.0f),
					RandomRange(-1.0f, 1.0f),
					RandomRange(-1.0f, 1.0f)
				);
			}
			else if (slot.shape == ParticleSpawnShape::Hemisphere)
			{
				launchDir = DirectX::SimpleMath::Vector3(
					RandomRange(-1.0f, 1.0f),
					RandomRange(0.05f, 1.0f),
					RandomRange(-1.0f, 1.0f)
				);
			}
			else if (slot.shape == ParticleSpawnShape::Cone)
			{
				DirectX::SimpleMath::Vector3 jitter(
					RandomRange(-slot.spreadCone, slot.spreadCone),
					RandomRange(-slot.spreadCone * 0.35f, slot.spreadCone),
					RandomRange(-slot.spreadCone, slot.spreadCone)
				);
				launchDir = emitFwd + jitter;
			}

			if (launchDir.LengthSquared() > 0.0001f)
			{
				launchDir.Normalize();
			}

			float speed    = RandomRange(slot.speedMin, slot.speedMax) * speedScale;
			float lifetime = (std::max)(0.04f, RandomRange(slot.lifetimeMin, slot.lifetimeMax));
			float sFactor  = (slot.shape == ParticleSpawnShape::HexLattice || slot.lockShapeRadius)
				? sizeScale
				: (RandomRange(0.75f, 1.25f) * sizeScale);

			DirectX::SimpleMath::Vector3 finalVel = DirectX::SimpleMath::Vector3::Zero;
			if (hasInitialVelOverride)
			{
				finalVel = initialVelOverride;
			}
			else
			{
				finalVel = (slot.shape == ParticleSpawnShape::Point && slot.speedMax <= 0.25f)
					? DirectX::SimpleMath::Vector3::Zero
					: (launchDir * speed);

				if (std::abs(slot.radialVelocity) > 0.001f && offset.LengthSquared() > 0.0001f)
				{
					DirectX::SimpleMath::Vector3 radialDir = offset;
					radialDir.Normalize();
					finalVel += radialDir * (slot.radialVelocity * speedScale);
				}
			}

			GPUParticleSeed seed;
			seed.spawnPos      = originWorld + offset;
			seed.spawnTime     = pool.simTime;
			seed.initialVel    = finalVel;
			seed.lifetime      = lifetime;
			seed.startColor    = slot.startColor;
			seed.endColor      = slot.endColor;
			seed.startSize     = slot.sizeStart * sFactor;
			seed.endSize       = slot.sizeEnd * sFactor;
			seed.drag          = slot.drag;
			seed.gravityScale  = slot.gravity / 9.8f;
			seed.stretchFactor = slot.stretchFactor;
			seed.randomSeed    = RandomRange(0.0f, 1.0f);
			seed.slotIndex     = static_cast<uint32_t>(slotIndex);
			seed.spinSpeed     = DirectX::XMConvertToRadians(slot.rotationSpeedDeg);

			pool.cpuSeeds[pool.nextCursor] = seed;
			pool.highWaterCount = (std::min)(kMaxParticles, (std::max)(pool.highWaterCount, pool.nextCursor + 1));
			pool.nextCursor = (pool.nextCursor + 1) % kMaxParticles;
		}

		pool.gpuDirty = true;
	}

	void ParticleComponent::ResolveActorEmitTransform(
		Actor* owner,
		const DirectX::SimpleMath::Vector3& localOffset,
		bool useActorForward,
		DirectX::SimpleMath::Vector3& outWorldPos,
		DirectX::SimpleMath::Vector3& outEmitDir)
	{
		DirectX::SimpleMath::Vector3 actorPos, actorRight, actorUp, actorFwd;
		ResolveActorRigidAnchor(owner, actorPos, actorRight, actorUp, actorFwd);

		outWorldPos = actorPos
			+ actorRight * localOffset.x
			+ actorUp * localOffset.y
			+ actorFwd * localOffset.z;
		outEmitDir = useActorForward ? actorFwd : DirectX::SimpleMath::Vector3::UnitY;
	}

	std::vector<size_t> ParticleComponent::ResolveRuntimeSlots(
		const std::string& assetPath,
		const std::string& cueName,
		const DirectX::SimpleMath::Vector4* colorOverride)
	{
		const std::string key = MakeRuntimeSlotGroupKey(assetPath, cueName, colorOverride);
		auto it = m_runtimeSlotGroups.find(key);
		if (it != m_runtimeSlotGroups.end())
		{
			return it->second;
		}

		std::vector<size_t> resolvedIndices;
		const std::vector<ParticleEmitterSlot>* sourceSlots = nullptr;
		if (!assetPath.empty())
		{
			sourceSlots = &GetCachedAssetSlots(assetPath);
		}
		else
		{
			sourceSlots = &m_emitters;
		}

		for (size_t i = 0; i < sourceSlots->size(); ++i)
		{
			const auto& src = (*sourceSlots)[i];
			if (!src.enabled) continue;
			if (!cueName.empty() && src.triggerCue != cueName) continue;

			if (assetPath.empty() && !colorOverride)
			{
				resolvedIndices.push_back(i);
			}
			else
			{
				ParticleEmitterSlot copy = src;
				if (colorOverride)
				{
					ApplyColorOverrideToSlot(copy, *colorOverride);
				}
				const size_t unifiedIdx = m_emitters.size() + m_runtimeSlots.size();
				m_runtimeSlots.push_back(std::move(copy));
				resolvedIndices.push_back(unifiedIdx);
			}
		}

		m_runtimeSlotGroups[key] = resolvedIndices;
		return resolvedIndices;
	}

	void ParticleComponent::DispatchSlotListEmission(
		const std::vector<size_t>& slotIndices,
		const PendingSlotEmission& basePending)
	{
		for (size_t unifiedIdx : slotIndices)
		{
			const ParticleEmitterSlot* slotPtr = GetSlotConst(unifiedIdx);
			if (!slotPtr || !slotPtr->enabled) continue;
			const auto& slot = *slotPtr;

			const bool isForwardSlot = (slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane);
			const bool resolveForward = basePending.followOwnerForward || isForwardSlot;
			const bool isAttachedFollow = basePending.followOwnerActor && slot.attachToOwner && (m_owner != nullptr);

			if (slot.startDelay <= 0.001f)
			{
				DirectX::SimpleMath::Vector3 emitPos = basePending.worldPos;
				DirectX::SimpleMath::Vector3 emitDir = basePending.dir;
				bool isLocalActorSpace = false;

				if (isAttachedFollow)
				{
					emitPos = basePending.localOffset;
					emitDir = resolveForward
						? DirectX::SimpleMath::Vector3::UnitZ
						: DirectX::SimpleMath::Vector3::UnitY;
					isLocalActorSpace = true;
				}
				else if (basePending.followOwnerActor && m_owner && isForwardSlot && !basePending.followOwnerForward)
				{
					DirectX::SimpleMath::Vector3 resolvedPos, resolvedDir;
					ResolveActorEmitTransform(m_owner, basePending.localOffset, true, resolvedPos, resolvedDir);
					emitPos = resolvedPos;
					emitDir = resolvedDir;
				}
				else if (!basePending.followOwnerActor && isForwardSlot && m_owner && std::abs(basePending.dir.y) > 0.95f)
				{
					DirectX::SimpleMath::Vector3 aPos, aRight, aUp, aFwd;
					ResolveActorRigidAnchor(m_owner, aPos, aRight, aUp, aFwd);
					emitDir = aFwd;
				}

				SpawnSlotIntoPool(
					m_gameplayPool,
					unifiedIdx,
					emitPos,
					emitDir,
					basePending.intensityMultiplier,
					-1,
					basePending.localRotationDeg,
					isLocalActorSpace
				);
			}
			else
			{
				PendingSlotEmission pending = basePending;
				pending.slotIndex      = unifiedIdx;
				pending.remainingDelay = slot.startDelay;
				if (!pending.followOwnerActor && isForwardSlot && m_owner && std::abs(pending.dir.y) > 0.95f)
				{
					DirectX::SimpleMath::Vector3 aPos, aRight, aUp, aFwd;
					ResolveActorRigidAnchor(m_owner, aPos, aRight, aUp, aFwd);
					pending.dir = aFwd;
				}
				m_pendingGameplayEmissions.push_back(pending);
			}
		}
	}

	void ParticleComponent::DispatchCueEmission(
		const std::string& cueName,
		const PendingSlotEmission& basePending)
	{
		if (cueName.empty()) return;
		std::vector<size_t> indices;
		for (size_t i = 0; i < m_emitters.size(); ++i)
		{
			if (m_emitters[i].enabled && m_emitters[i].triggerCue == cueName)
			{
				indices.push_back(i);
			}
		}
		DispatchSlotListEmission(indices, basePending);
	}

	void ParticleComponent::EmitCue(
		const std::string& cueName,
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector3& impactDir,
		float intensityMultiplier,
		const DirectX::SimpleMath::Vector3& localRotationDeg,
		const DirectX::SimpleMath::Vector4* colorOverride)
	{
		if (colorOverride)
		{
			EmitAssetCue("", cueName, worldPos, impactDir, intensityMultiplier, localRotationDeg, colorOverride);
			return;
		}
		PendingSlotEmission base;
		base.worldPos            = worldPos;
		base.dir                 = impactDir;
		base.localRotationDeg    = localRotationDeg;
		base.followOwnerActor    = false;
		base.intensityMultiplier = intensityMultiplier;
		DispatchCueEmission(cueName, base);
	}

	void ParticleComponent::EmitCueFollowingActor(
		const std::string& cueName,
		const DirectX::SimpleMath::Vector3& localOffset,
		bool useActorForward,
		float intensityMultiplier,
		const DirectX::SimpleMath::Vector3& localRotationDeg,
		const DirectX::SimpleMath::Vector4* colorOverride)
	{
		if (cueName.empty()) return;
		if (colorOverride)
		{
			EmitAssetCueFollowingActor("", cueName, localOffset, useActorForward, intensityMultiplier, localRotationDeg, colorOverride);
			return;
		}

		PendingSlotEmission base;
		ResolveActorEmitTransform(m_owner, localOffset, useActorForward, base.worldPos, base.dir);
		base.localOffset         = localOffset;
		base.localRotationDeg    = localRotationDeg;
		base.followOwnerActor    = true;
		base.followOwnerForward  = useActorForward;
		base.intensityMultiplier = intensityMultiplier;
		DispatchCueEmission(cueName, base);
	}

	void ParticleComponent::EmitAssetCue(
		const std::string& assetPath,
		const std::string& cueName,
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector3& impactDir,
		float intensityMultiplier,
		const DirectX::SimpleMath::Vector3& localRotationDeg,
		const DirectX::SimpleMath::Vector4* colorOverride)
	{
		if (assetPath.empty() && cueName.empty()) return;
		const std::vector<size_t> indices = ResolveRuntimeSlots(assetPath, cueName, colorOverride);
		if (indices.empty()) return;

		PendingSlotEmission base;
		base.worldPos            = worldPos;
		base.dir                 = impactDir;
		base.localRotationDeg    = localRotationDeg;
		base.followOwnerActor    = false;
		base.intensityMultiplier = intensityMultiplier;
		DispatchSlotListEmission(indices, base);
	}

	void ParticleComponent::EmitAssetCueFollowingActor(
		const std::string& assetPath,
		const std::string& cueName,
		const DirectX::SimpleMath::Vector3& localOffset,
		bool useActorForward,
		float intensityMultiplier,
		const DirectX::SimpleMath::Vector3& localRotationDeg,
		const DirectX::SimpleMath::Vector4* colorOverride)
	{
		if (assetPath.empty() && cueName.empty()) return;
		const std::vector<size_t> indices = ResolveRuntimeSlots(assetPath, cueName, colorOverride);
		if (indices.empty()) return;

		PendingSlotEmission base;
		ResolveActorEmitTransform(m_owner, localOffset, useActorForward, base.worldPos, base.dir);
		base.localOffset         = localOffset;
		base.localRotationDeg    = localRotationDeg;
		base.followOwnerActor    = true;
		base.followOwnerForward  = useActorForward;
		base.intensityMultiplier = intensityMultiplier;
		DispatchSlotListEmission(indices, base);
	}

	void ParticleComponent::ClearAdHocCueInstances()
	{
		m_adHocHeadBatches.clear();
	}

	void ParticleComponent::SetAdHocCueInstances(
		const std::string& cueName,
		const std::vector<AdHocParticleInstance>& instances,
		const std::string& assetPath,
		const DirectX::SimpleMath::Vector4* colorOverride)
	{
		if ((cueName.empty() && assetPath.empty()) || instances.empty()) return;

		const std::string normPath = NormalizeVFXAssetPath(assetPath);
		const bool hasOverride = (colorOverride != nullptr);
		for (auto& batch : m_adHocHeadBatches)
		{
			if (batch.cueName == cueName &&
				batch.assetPath == normPath &&
				batch.hasColorOverride == hasOverride &&
				(!hasOverride || batch.colorOverride == *colorOverride))
			{
				batch.instances = instances;
				return;
			}
		}

		AdHocHeadBatch batch;
		batch.assetPath        = normPath;
		batch.cueName          = cueName;
		batch.hasColorOverride = hasOverride;
		if (hasOverride)
		{
			batch.colorOverride = *colorOverride;
		}
		batch.instances = instances;
		m_adHocHeadBatches.push_back(std::move(batch));
	}

	void ParticleComponent::EmitSlot(
		size_t slotIndex,
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector3& impactDir,
		float intensityMultiplier,
		const DirectX::SimpleMath::Vector3& localRotationDeg)
	{
		if (slotIndex < m_emitters.size())
		{
			SpawnSlotIntoPool(m_gameplayPool, slotIndex, worldPos, impactDir, intensityMultiplier, -1, localRotationDeg);
		}
	}

	void ParticleComponent::DrawParticlePool(
		ID3D11Device* device,
		ID3D11DeviceContext* context,
		DirectX::CommonStates& states,
		GPUParticlePool& pool,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj,
		int soloSlotIndex,
		const DirectX::SimpleMath::Vector3& worldWindVel)
	{
		const size_t totalSlots = GetTotalSlotCount();
		if (totalSlots == 0) return;
		if (pool.activeCount == 0 && !pool.gpuDirty) return;

		EnsurePoolGPUResources(device, pool);
		if (!s_universalParticleVS || !pool.structuredBuffer || !pool.structuredSRV || !m_cbParticleFrame)
		{
			return;
		}

		if (pool.gpuDirty)
		{
			D3D11_MAPPED_SUBRESOURCE mappedSB = {};
			if (SUCCEEDED(context->Map(pool.structuredBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedSB)))
			{
				if (pool.highWaterCount > 0)
				{
					std::memcpy(mappedSB.pData, pool.cpuSeeds.data(), sizeof(GPUParticleSeed) * pool.highWaterCount);
				}
				context->Unmap(pool.structuredBuffer.Get(), 0);
			}
			pool.gpuDirty = false;
		}

		if (pool.activeCount == 0) return;

		// - Extract camera basis vectors for billboarding
		DirectX::SimpleMath::Matrix invView = view.Invert();
		DirectX::SimpleMath::Vector3 camRight(invView._11, invView._12, invView._13);
		DirectX::SimpleMath::Vector3 camUp(invView._21, invView._22, invView._23);
		DirectX::SimpleMath::Vector3 camForward(invView._31, invView._32, invView._33);
		camRight.Normalize();
		camUp.Normalize();
		camForward.Normalize();

		DirectX::SimpleMath::Matrix viewProj = view * proj;

		// - Bind Pipeline for SV_VertexID GPU Expansion
		context->IASetInputLayout(nullptr);
		ID3D11Buffer* nullVB = nullptr;
		UINT zeroStride = 0;
		UINT zeroOffset = 0;
		context->IASetVertexBuffers(0, 1, &nullVB, &zeroStride, &zeroOffset);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		context->VSSetShader(s_universalParticleVS.Get(), nullptr, 0);
		context->VSSetConstantBuffers(0, 1, m_cbParticleFrame.GetAddressOf());
		ID3D11ShaderResourceView* vsSRVs[] = { pool.structuredSRV.Get() };
		context->VSSetShaderResources(1, 1, vsSRVs);

		context->PSSetConstantBuffers(0, 1, m_cbParticleFrame.GetAddressOf());
		ID3D11SamplerState* samplers[] = { s_linearWrapSampler.Get(), s_linearClampSampler.Get() };
		context->PSSetSamplers(0, 2, samplers);
		ID3D11ShaderResourceView* proceduralNoiseSRV = s_sharedNoiseSRV.Get();
		context->PSSetShaderResources(2, 1, &proceduralNoiseSRV);

		context->RSSetState(states.CullNone());
		context->OMSetDepthStencilState(states.DepthRead(), 0);

		static_assert(sizeof(CB_ParticleFrame) % 16 == 0, "CB_ParticleFrame must remain 16-byte aligned.");

		for (size_t slotIdx = 0; slotIdx < totalSlots; ++slotIdx)
		{
			if (soloSlotIndex >= 0 && static_cast<int>(slotIdx) != soloSlotIndex)
			{
				continue;
			}
			if (soloSlotIndex < 0 && (slotIdx >= pool.slotActiveCounts.size() || pool.slotActiveCounts[slotIdx] == 0))
			{
				continue;
			}

			const ParticleEmitterSlot* slotPtr = GetSlotConst(slotIdx);
			if (!slotPtr || !slotPtr->enabled) continue;
			const auto& slot = *slotPtr;

			ID3D11PixelShader* ps = ResolvePixelShader(device, slot.shaderName);
			if (!ps) continue;

			ID3D11ShaderResourceView* texSRV = ResolveTextureSRV(device, slot.customTexturePath);
			context->PSSetShaderResources(0, 1, &texSRV);
			context->PSSetShader(ps, nullptr, 0);

			if (slot.blendMode == ParticleBlendMode::Additive)
			{
				context->OMSetBlendState(states.Additive(), nullptr, 0xFFFFFFFF);
			}
			else
			{
				context->OMSetBlendState(states.NonPremultiplied(), nullptr, 0xFFFFFFFF);
			}

			D3D11_MAPPED_SUBRESOURCE mappedCB = {};
			if (SUCCEEDED(context->Map(m_cbParticleFrame.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedCB)))
			{
				const float revStart = std::clamp(slot.imageRevealStart, 0.0f, 0.99f);
				const float revEnd   = (std::max)(revStart + 0.001f, std::clamp(slot.imageRevealEnd, 0.01f, 1.0f));
				auto* cb = static_cast<CB_ParticleFrame*>(mappedCB.pData);
				cb->ViewProj        = DirectX::XMMatrixTranspose(viewProj);
				cb->CameraRight     = camRight;
				cb->CurrentTime     = pool.simTime;
				cb->CameraUp        = camUp;
				cb->TargetSlotIndex = static_cast<float>(slotIdx);
				cb->CameraForward   = camForward;
				cb->GravityAccel    = 9.8f;
				cb->ShaderParams  = DirectX::SimpleMath::Vector4(
					slot.shaderParams.x,
					slot.shaderParams.y,
					slot.shaderParams.z,
					static_cast<float>(slot.proceduralStyle)
				);
				cb->EmitterOrient = DirectX::SimpleMath::Vector4(
					static_cast<float>(slot.orientationMode),
					std::clamp(slot.scaleInPortion, 0.0f, 0.95f),
					slot.lockShapeRadius ? 1.0f : 0.0f,
					std::clamp(slot.fadeOutStart, 0.0f, 0.99f)
				);
				const bool useLiveAnchor = slot.attachToOwner && (&pool == &m_gameplayPool) && (m_owner != nullptr);
				DirectX::SimpleMath::Matrix anchorMat = DirectX::SimpleMath::Matrix::Identity;
				DirectX::SimpleMath::Vector3 liveRight = slot.runtimeRight;
				DirectX::SimpleMath::Vector3 liveUp    = slot.runtimeUp;
				if (useLiveAnchor)
				{
					DirectX::SimpleMath::Vector3 aPos, aRight, aUp, aFwd;
					ResolveActorRigidAnchor(m_owner, aPos, aRight, aUp, aFwd);
					anchorMat = DirectX::SimpleMath::Matrix(
						aRight.x, aRight.y, aRight.z, 0.0f,
						aUp.x,    aUp.y,    aUp.z,    0.0f,
						aFwd.x,   aFwd.y,   aFwd.z,   0.0f,
						aPos.x,   aPos.y,   aPos.z,   1.0f
					);
					liveRight = DirectX::SimpleMath::Vector3::TransformNormal(slot.runtimeRight, anchorMat);
					liveUp    = DirectX::SimpleMath::Vector3::TransformNormal(slot.runtimeUp,    anchorMat);
					if (liveRight.LengthSquared() > 0.0001f) liveRight.Normalize();
					if (liveUp.LengthSquared()    > 0.0001f) liveUp.Normalize();
				}

				cb->PlaneRight     = liveRight;
				cb->VortexStrength = slot.vortexOrbitSpeed;
				cb->PlaneUp        = liveUp;
				cb->UseMidColor    = slot.useMidColor ? 1.0f : 0.0f;
				cb->MidColor       = slot.midColor;
				cb->StyleFlags     = DirectX::SimpleMath::Vector4(
					slot.randomInitialRotation ? 1.0f : 0.0f,
					static_cast<float>(slot.imageAlphaMode),
					slot.imageReverseWipe ? 1.0f : 0.0f,
					useLiveAnchor ? 1.0f : 0.0f
				);
				cb->ImageFxParams0 = DirectX::SimpleMath::Vector4(
					static_cast<float>(slot.imageRevealMode),
					revStart,
					revEnd,
					(std::max)(slot.imageRevealSoftness, 0.002f)
				);
				cb->ImageFxParams1 = DirectX::SimpleMath::Vector4(
					slot.imageRevealAngleDeg / 360.0f,
					(std::max)(slot.imageDissolveStrength, 0.0f),
					(std::max)(slot.imageUVDistort, 0.0f),
					0.0f
				);
				cb->ImageUVParams = DirectX::SimpleMath::Vector4(
					slot.imageUVScale.x,
					slot.imageUVScale.y,
					slot.imageUVScroll.x,
					slot.imageUVScroll.y
				);
				cb->ImageFlipParams = DirectX::SimpleMath::Vector4(
					static_cast<float>((std::max)(1, slot.imageFlipbookCols)),
					static_cast<float>((std::max)(1, slot.imageFlipbookRows)),
					slot.imageFlipbookCycles,
					0.0f
				);
				cb->AnchorWorld = DirectX::XMMatrixTranspose(anchorMat);
				const float windScale = slot.windInfluence * 8.0f;
				cb->WindForce = DirectX::SimpleMath::Vector4(
					worldWindVel.x * windScale,
					worldWindVel.y * windScale,
					worldWindVel.z * windScale,
					slot.windInfluence
				);
				context->Unmap(m_cbParticleFrame.Get(), 0);
			}
			if (pool.highWaterCount > 0)
			{
				context->Draw(static_cast<UINT>(pool.highWaterCount * 6), 0);
			}
		}

		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->VSSetShaderResources(1, 1, &nullSRV);
		context->PSSetShaderResources(0, 1, &nullSRV);
		context->PSSetShaderResources(2, 1, &nullSRV);
	}

	void ParticleComponent::BindAndDrawTrailStream(
		ID3D11Device* device,
		ID3D11DeviceContext* context,
		DirectX::CommonStates& states,
		const ParticleTrailModule& style,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj,
		float elapsedTime,
		size_t vertexCount)
	{
		if (vertexCount < 4) return;
		D3D11_MAPPED_SUBRESOURCE mappedCB = {};
		if (SUCCEEDED(context->Map(m_cbTrail.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedCB)))
		{
			auto* cb = static_cast<CB_TrailParams*>(mappedCB.pData);
			cb->ViewProj             = DirectX::XMMatrixTranspose(view * proj);
			cb->CoreColor            = style.coreColor;
			cb->EdgeColor            = style.edgeColor;
			cb->EmissiveIntensity    = style.emissiveIntensity;
			cb->TipFalloffPower      = style.tipFalloffPower;
			cb->NoiseScale           = style.noiseScale;
			cb->NoiseScrollSpeed     = style.noiseScrollSpeed;
			cb->Time                 = elapsedTime;
			cb->ErosionStrength      = style.erosionStrength;
			cb->LeadingEdgeSharpness = style.leadingEdgeSharpness;
			cb->TrailPadding         = 0.0f;
			context->Unmap(m_cbTrail.Get(), 0);
		}
		UINT stride = sizeof(TrailVertex);
		UINT offset = 0;
		context->IASetVertexBuffers(0, 1, m_trailDynamicVB.GetAddressOf(), &stride, &offset);
		context->IASetInputLayout(s_trailInputLayout.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
		context->VSSetShader(s_universalTrailVS.Get(), nullptr, 0);
		context->VSSetConstantBuffers(0, 1, m_cbTrail.GetAddressOf());
		ID3D11PixelShader* trailPS = ResolvePixelShader(device, style.shaderName);
		// Never bind the particle multi-style pixel shader to a trail/ribbon stream if a custom trail shader is missing.
		if (!trailPS || trailPS == s_multiStyleParticlePS.Get())
		{
			trailPS = s_universalTrailPS.Get();
		}
		context->PSSetShader(trailPS, nullptr, 0);
		context->PSSetConstantBuffers(0, 1, m_cbTrail.GetAddressOf());
		ID3D11ShaderResourceView* noiseSRV = s_sharedNoiseSRV.Get();
		context->PSSetShaderResources(0, 1, &noiseSRV);
		ID3D11SamplerState* samplers[] = { s_linearWrapSampler.Get() };
		context->PSSetSamplers(0, 1, samplers);
		context->RSSetState(states.CullNone());
		context->OMSetDepthStencilState(states.DepthRead(), 0);
		if (style.blendMode == ParticleBlendMode::Additive)
		{
			context->OMSetBlendState(states.Additive(), nullptr, 0xFFFFFFFF);
		}
		else
		{
			context->OMSetBlendState(states.NonPremultiplied(), nullptr, 0xFFFFFFFF);
		}
		context->Draw(static_cast<UINT>(vertexCount), 0);
		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->PSSetShaderResources(0, 1, &nullSRV);
	}

	void ParticleComponent::DrawTrailBuffer(
		ID3D11Device* device,
		ID3D11DeviceContext* context,
		DirectX::CommonStates& states,
		const TrailRingBuffer& trailBuf,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj,
		bool /*allowPhase2Check*/)
	{
		if (trailBuf.count < 2) return;

		EnsureTrailGPUResources(device);
		if (!m_trailDynamicVB || !m_cbTrail || !s_universalTrailVS || !s_universalTrailPS || !s_trailInputLayout)
		{
			return;
		}

		D3D11_MAPPED_SUBRESOURCE mappedVB = {};
		if (FAILED(context->Map(m_trailDynamicVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedVB)))
		{
			return;
		}

		auto* outVerts = static_cast<TrailVertex*>(mappedVB.pData);
		size_t vertexCount = 0;

		const int subdivs = std::clamp(m_trail.subdivisions, 1, kMaxTrailSubdivs);
		const float invSubdivs = 1.0f / static_cast<float>(subdivs);
		const float invLifetime = 1.0f / (std::max)(0.01f, m_trail.lifetime);

		for (size_t i = 0; i < trailBuf.count - 1; ++i)
		{
			const auto& k0 = trailBuf.GetKnot((i == 0) ? 0 : (i - 1));
			const auto& k1 = trailBuf.GetKnot(i);
			const auto& k2 = trailBuf.GetKnot(i + 1);
			const auto& k3 = trailBuf.GetKnot((i + 2 < trailBuf.count) ? (i + 2) : (trailBuf.count - 1));

			const float len1 = (k1.tipWorld - k1.baseWorld).Length();
			const float len2 = (k2.tipWorld - k2.baseWorld).Length();

			const int steps = (i == trailBuf.count - 2) ? subdivs : (subdivs - 1);
			for (int s = 0; s <= steps; ++s)
			{
				if (vertexCount + 2 > kMaxTrailVertices) break;

				const float t = static_cast<float>(s) * invSubdivs;

				DirectX::SimpleMath::Vector3 interpBase = DirectX::SimpleMath::Vector3::CatmullRom(
					k0.baseWorld, k1.baseWorld, k2.baseWorld, k3.baseWorld, t
				);
				DirectX::SimpleMath::Vector3 interpTip = DirectX::SimpleMath::Vector3::CatmullRom(
					k0.tipWorld, k1.tipWorld, k2.tipWorld, k3.tipWorld, t
				);

				DirectX::SimpleMath::Vector3 bladeVec = interpTip - interpBase;
				const float currentLenSq = bladeVec.LengthSquared();
				const float targetLen = len1 + (len2 - len1) * t;
				if (currentLenSq > 0.0001f && targetLen > 0.001f)
				{
					const float invCurLen = 1.0f / std::sqrt(currentLenSq);
					const DirectX::SimpleMath::Vector3 bladeDir = bladeVec * invCurLen;
					interpTip = interpBase + bladeDir * targetLen;
				}

				const float knotAge = k1.age + (k2.age - k1.age) * t;
				const float normAge = std::clamp(knotAge * invLifetime, 0.0f, 1.0f);
				const float trailAlpha = std::pow(1.0f - normAge, m_trail.tipFalloffPower);

				const float uCoord = normAge;

				outVerts[vertexCount].pos   = interpBase;
				outVerts[vertexCount].uv    = DirectX::SimpleMath::Vector2(uCoord, 0.0f);
				outVerts[vertexCount].color = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, trailAlpha);
				++vertexCount;

				outVerts[vertexCount].pos   = interpTip;
				outVerts[vertexCount].uv    = DirectX::SimpleMath::Vector2(uCoord, 1.0f);
				outVerts[vertexCount].color = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, trailAlpha);
				++vertexCount;
			}
		}
		context->Unmap(m_trailDynamicVB.Get(), 0);
		BindAndDrawTrailStream(device, context, states, m_trail, view, proj, trailBuf.elapsedTime, vertexCount);
	}

	void ParticleComponent::QueueArcRibbon(
		const DirectX::SimpleMath::Vector3& startWorld,
		const DirectX::SimpleMath::Vector3& endWorld,
		float arcLift,
		float width,
		int segments,
		const std::string& assetPath,
		const DirectX::SimpleMath::Vector4* coreColorOverride,
		const DirectX::SimpleMath::Vector4* edgeColorOverride,
		float emissiveMultiplier)
	{
		m_externalArcRibbon.active = true;
		m_externalArcRibbon.startWorld = startWorld;
		m_externalArcRibbon.endWorld = endWorld;
		m_externalArcRibbon.arcLift = arcLift;
		m_externalArcRibbon.width = (std::max)(0.05f, width);
		m_externalArcRibbon.segments = std::clamp(segments, 2, static_cast<int>(kMaxTrailSlices - 1));
		m_externalArcRibbon.assetPath = assetPath;
		m_externalArcRibbon.hasCoreColorOverride = (coreColorOverride != nullptr);
		if (coreColorOverride) m_externalArcRibbon.coreColorOverride = *coreColorOverride;
		m_externalArcRibbon.hasEdgeColorOverride = (edgeColorOverride != nullptr);
		if (edgeColorOverride) m_externalArcRibbon.edgeColorOverride = *edgeColorOverride;
		m_externalArcRibbon.emissiveMultiplier = (std::max)(0.0f, emissiveMultiplier);
	}

	void ParticleComponent::DrawArcRibbon(
		ID3D11Device* device,
		ID3D11DeviceContext* context,
		DirectX::CommonStates& states,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj)
	{
		if (!m_externalArcRibbon.active) return;

		EnsureTrailGPUResources(device);
		if (!m_trailDynamicVB || !m_cbTrail || !s_universalTrailVS || !s_universalTrailPS || !s_trailInputLayout)
		{
			return;
		}

		// Extract world-space camera position from inverse view matrix to billboard each ribbon slice.
		const DirectX::SimpleMath::Matrix invView = view.Invert();
		const DirectX::SimpleMath::Vector3 cameraPos = invView.Translation();

		ParticleTrailModule style = m_trail;
		if (!m_externalArcRibbon.assetPath.empty())
		{
			if (const ParticleTrailModule* assetTrail = GetCachedAssetTrail(m_externalArcRibbon.assetPath))
			{
				style = *assetTrail;
			}
		}
		if (m_externalArcRibbon.hasCoreColorOverride) style.coreColor = m_externalArcRibbon.coreColorOverride;
		if (m_externalArcRibbon.hasEdgeColorOverride) style.edgeColor = m_externalArcRibbon.edgeColorOverride;
		style.emissiveIntensity *= m_externalArcRibbon.emissiveMultiplier;

		D3D11_MAPPED_SUBRESOURCE mappedVB = {};
		if (FAILED(context->Map(m_trailDynamicVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedVB)))
		{
			return;
		}

		auto* outVerts = static_cast<TrailVertex*>(mappedVB.pData);
		size_t vertexCount = 0;

		const int segs = m_externalArcRibbon.segments;
		const float halfWidth = m_externalArcRibbon.width * 0.5f;
		const DirectX::SimpleMath::Vector3& p0 = m_externalArcRibbon.startWorld;
		const DirectX::SimpleMath::Vector3& p1 = m_externalArcRibbon.endWorld;
		const float lift = m_externalArcRibbon.arcLift;

		auto evalArc = [&](float u) -> DirectX::SimpleMath::Vector3
		{
			DirectX::SimpleMath::Vector3 p = DirectX::SimpleMath::Vector3::Lerp(p0, p1, u);
			p.y += std::sin(u * DirectX::XM_PI) * lift;
			return p;
		};

		for (int i = 0; i <= segs; ++i)
		{
			if (vertexCount + 2 > kMaxTrailVertices) break;

			const float u = static_cast<float>(i) / static_cast<float>(segs);
			const DirectX::SimpleMath::Vector3 pos = evalArc(u);
			const float uPrev = (std::max)(0.0f, u - 0.02f);
			const float uNext = (std::min)(1.0f, u + 0.02f);

			DirectX::SimpleMath::Vector3 tangent = evalArc(uNext) - evalArc(uPrev);
			if (tangent.LengthSquared() < 1e-6f) tangent = DirectX::SimpleMath::Vector3::UnitZ;
			tangent.Normalize();

			DirectX::SimpleMath::Vector3 toCam = cameraPos - pos;
			DirectX::SimpleMath::Vector3 side = tangent.Cross(toCam);
			if (side.LengthSquared() < 1e-6f) side = DirectX::SimpleMath::Vector3::UnitX;
			side.Normalize();

			const DirectX::SimpleMath::Vector4 vColor(1.0f, 1.0f, 1.0f, 1.0f);
			outVerts[vertexCount].pos   = pos - side * halfWidth;
			outVerts[vertexCount].uv    = DirectX::SimpleMath::Vector2(u, 0.0f);
			outVerts[vertexCount].color = vColor;
			++vertexCount;

			outVerts[vertexCount].pos   = pos + side * halfWidth;
			outVerts[vertexCount].uv    = DirectX::SimpleMath::Vector2(u, 1.0f);
			outVerts[vertexCount].color = vColor;
			++vertexCount;
		}
		context->Unmap(m_trailDynamicVB.Get(), 0);
		BindAndDrawTrailStream(device, context, states, style, view, proj, m_gameplayPool.simTime, vertexCount);
	}

	void ParticleComponent::DrawTransparent(
		GameContext& gameContext,
		const DirectX::SimpleMath::Matrix& world,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj)
	{
		if (!m_owner || !m_owner->IsVisible() || !m_owner->IsActive()) return;

		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!device || !context) return;

		// - Draw Blade Debug Line in Editor Scene View when colliders are shown
		if (gameContext.isEditorMode && gameContext.showColliders && m_trail.showDebugBladeLine && m_trail.enabled && gameContext.debugCollisionRenderer)
		{
			const DirectX::SimpleMath::Vector3 dbgBase = DirectX::SimpleMath::Vector3::Transform(m_trail.baseOffset, world);
			const DirectX::SimpleMath::Vector3 dbgTip  = DirectX::SimpleMath::Vector3::Transform(m_trail.tipOffset, world);
			gameContext.debugCollisionRenderer->QueueLine(dbgBase, dbgTip, DirectX::SimpleMath::Color(0.0f, 1.0f, 1.0f, 1.0f));
		}

		// - Sample shared engine wind field at emitter world position for wind-coupled slots
		DirectX::SimpleMath::Vector3 sampledWind = DirectX::SimpleMath::Vector3::Zero;
		if (gameContext.windFieldSystem != nullptr)
		{
			sampledWind = gameContext.windFieldSystem->SampleWindCPU(world.Translation());
		}

		// - Render GPU Billboard Emitters
		DrawParticlePool(device, context, gameContext.commonStates, m_gameplayPool, view, proj, -1, sampledWind);

		// - Render Live-Tracked Ad-Hoc Particle Head Batches (e.g. Projectile Heads)
		if (!m_adHocHeadBatches.empty())
		{
			size_t seedCount = 0;
			std::vector<size_t> activeSlots;
			m_adHocPool.simTime = m_gameplayPool.simTime;

			for (const auto& batch : m_adHocHeadBatches)
			{
				const DirectX::SimpleMath::Vector4* tintPtr = batch.hasColorOverride ? &batch.colorOverride : nullptr;
				const std::vector<size_t> matchingSlots = ResolveRuntimeSlots(batch.assetPath, batch.cueName, tintPtr);
				for (size_t slotIdx : matchingSlots)
				{
					ParticleEmitterSlot* slotPtr = GetSlotMutable(slotIdx);
					if (!slotPtr || !slotPtr->enabled) continue;
					auto& slot = *slotPtr;

					if (std::find(activeSlots.begin(), activeSlots.end(), slotIdx) == activeSlots.end())
					{
						activeSlots.push_back(slotIdx);
					}

					const DirectX::SimpleMath::Vector3 baseDir = DirectX::SimpleMath::Vector3::UnitZ;
					DirectX::SimpleMath::Vector3 anchorRight, anchorUp;
					ComputeOrthonormalBasis(baseDir, anchorRight, anchorUp);
					DirectX::SimpleMath::Vector3 emitFwd = baseDir;
					ComputeRotatedPlaneBasis(
						slot.orientationMode,
						baseDir,
						anchorRight,
						anchorUp,
						baseDir,
						slot.localRotationDeg,
						slot.runtimeRight,
						slot.runtimeUp,
						emitFwd
					);

					for (const auto& inst : batch.instances)
					{
						if (seedCount >= kMaxParticles) break;

						const float age = std::fmod((std::max)(0.0f, inst.elapsedAge), 50.0f);
						GPUParticleSeed seed;
						seed.spawnPos      = inst.position - inst.velocity * age;
						seed.spawnTime     = m_adHocPool.simTime - age;
						seed.initialVel    = inst.velocity;
						seed.lifetime      = 60.0f;
						seed.startColor    = slot.startColor;
						seed.endColor      = slot.endColor;
						seed.startSize     = slot.sizeStart * inst.sizeScale;
						seed.endSize       = slot.sizeEnd * inst.sizeScale;
						seed.drag          = 0.0f;
						seed.gravityScale  = 0.0f;
						seed.stretchFactor = slot.stretchFactor;
						seed.randomSeed    = inst.randomSeed;
						seed.slotIndex     = static_cast<uint32_t>(slotIdx);
						seed.spinSpeed     = DirectX::XMConvertToRadians(slot.rotationSpeedDeg);

						m_adHocPool.cpuSeeds[seedCount++] = seed;
					}
				}
			}

			if (seedCount > 0)
			{
				m_adHocPool.highWaterCount = seedCount;
				m_adHocPool.activeCount    = seedCount;
				m_adHocPool.gpuDirty       = true;
				m_adHocPool.slotActiveCounts.assign(GetTotalSlotCount(), 0);
				for (size_t slotIdx : activeSlots)
				{
					if (slotIdx < m_adHocPool.slotActiveCounts.size())
					{
						m_adHocPool.slotActiveCounts[slotIdx] = 1;
					}
					DrawParticlePool(device, context, gameContext.commonStates, m_adHocPool, view, proj, static_cast<int>(slotIdx), sampledWind);
				}
			}
		}

		// - Render Ribbon Trail
		if (m_trail.enabled)
		{
			DrawTrailBuffer(device, context, gameContext.commonStates, m_gameplayTrail, view, proj, m_trail.enablePhase2Boost);
		}
		if (m_externalArcRibbon.active)
		{
			DrawArcRibbon(device, context, gameContext.commonStates, view, proj);
		}
	}

	void ParticleComponent::AutoFitOffsetsFromWeapon()
	{
		if (!m_owner) return;

		// - Blade segment = collider's longest axis; endpoint nearest the grip (local origin) is the base
		auto fitFromBox = [this](const DirectX::SimpleMath::Vector3& center, const DirectX::SimpleMath::Vector3& extents)
		{
			DirectX::SimpleMath::Vector3 halfAxis;
			if (extents.y >= extents.x && extents.y >= extents.z)      halfAxis = DirectX::SimpleMath::Vector3(0.0f, extents.y, 0.0f);
			else if (extents.z >= extents.x && extents.z >= extents.y) halfAxis = DirectX::SimpleMath::Vector3(0.0f, 0.0f, extents.z);
			else                                                       halfAxis = DirectX::SimpleMath::Vector3(extents.x, 0.0f, 0.0f);

			const DirectX::SimpleMath::Vector3 pA = center - halfAxis;
			const DirectX::SimpleMath::Vector3 pB = center + halfAxis;
			const bool aIsBase = pA.LengthSquared() <= pB.LengthSquared();
			m_trail.baseOffset = aIsBase ? pA : pB;
			m_trail.tipOffset  = aIsBase ? pB : pA;
			m_trail.hasCustomOffsets = true;
		};

		if (auto* obb = m_owner->GetComponent<OBBColliderComponent>())
		{
			fitFromBox(obb->GetOffset(), obb->GetExtents());
			return;
		}

		if (auto* aabb = m_owner->GetComponent<AABBColliderComponent>())
		{
			fitFromBox(aabb->GetOffset(), aabb->GetExtents());
			return;
		}

		if (auto* cap = m_owner->GetComponent<CapsuleColliderComponent>())
		{
			const float halfH = cap->GetHeight() * 0.5f;
			fitFromBox(cap->GetOffset(), DirectX::SimpleMath::Vector3(0.0f, halfH, 0.0f));
			return;
		}

		m_trail.baseOffset = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -0.8f);
		m_trail.tipOffset  = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -5.8f);
		m_trail.hasCustomOffsets = true;
	}

	void ParticleComponent::ApplyStagedMagicCirclePreset()
	{
		m_assetPath.clear();
		m_emitters.clear();
		m_impactHeightOffset = 0.1f;

		ParticleEmitterSlot outerRing;
		outerRing.slotName        = "MagicCircle_OuterRing";
		outerRing.triggerCue      = "CastSigil";
		outerRing.proceduralStyle = ParticleProceduralStyle::ShockRing;
		outerRing.blendMode       = ParticleBlendMode::Additive;
		outerRing.shape           = ParticleSpawnShape::Point;
		outerRing.orientationMode = ParticleOrientationMode::WorldFlatXZ;
		outerRing.startDelay      = 0.0f;
		outerRing.lockShapeRadius = true;
		outerRing.scaleInPortion  = 0.14f;
		outerRing.fadeOutStart    = 0.72f;
		outerRing.rotationSpeedDeg = 32.0f;
		outerRing.burstCount      = 1;
		outerRing.localOffset     = DirectX::SimpleMath::Vector3(0.0f, 0.12f, 0.0f);
		outerRing.speedMin        = 0.0f;
		outerRing.speedMax        = 0.0f;
		outerRing.lifetimeMin     = 1.50f;
		outerRing.lifetimeMax     = 1.50f;
		outerRing.gravity         = 0.0f;
		outerRing.sizeStart       = 3.1f;
		outerRing.sizeEnd         = 3.1f;
		outerRing.startColor      = DirectX::SimpleMath::Vector4(0.18f, 0.72f, 1.0f, 0.95f);
		outerRing.useMidColor     = true;
		outerRing.midColor        = DirectX::SimpleMath::Vector4(0.55f, 0.95f, 1.0f, 0.95f);
		outerRing.endColor        = DirectX::SimpleMath::Vector4(0.10f, 0.45f, 1.0f, 0.0f);
		outerRing.shaderParams    = DirectX::SimpleMath::Vector4(2.4f, 2.5f, 0.08f, 3.0f);
		m_emitters.push_back(outerRing);

		ParticleEmitterSlot innerHex = outerRing;
		innerHex.slotName         = "MagicCircle_InnerHex";
		innerHex.proceduralStyle  = ParticleProceduralStyle::Hexagon;
		innerHex.startDelay       = 0.14f;
		innerHex.rotationSpeedDeg = -48.0f;
		innerHex.localOffset      = DirectX::SimpleMath::Vector3(0.0f, 0.14f, 0.0f);
		innerHex.lifetimeMin      = 1.36f;
		innerHex.lifetimeMax      = 1.36f;
		innerHex.sizeStart        = 2.35f;
		innerHex.sizeEnd          = 2.35f;
		innerHex.shaderParams     = DirectX::SimpleMath::Vector4(2.2f, 2.2f, 0.05f, 10.0f);
		m_emitters.push_back(innerHex);

		ParticleEmitterSlot triSigil = outerRing;
		triSigil.slotName         = "MagicCircle_TriangleSigil";
		triSigil.proceduralStyle  = ParticleProceduralStyle::Triangle;
		triSigil.startDelay       = 0.28f;
		triSigil.rotationSpeedDeg = 72.0f;
		triSigil.localOffset      = DirectX::SimpleMath::Vector3(0.0f, 0.16f, 0.0f);
		triSigil.lifetimeMin      = 1.22f;
		triSigil.lifetimeMax      = 1.22f;
		triSigil.sizeStart        = 1.75f;
		triSigil.sizeEnd          = 1.75f;
		triSigil.shaderParams     = DirectX::SimpleMath::Vector4(2.6f, 2.0f, 0.04f, 11.0f);
		m_emitters.push_back(triSigil);

		ParticleEmitterSlot coreStar = outerRing;
		coreStar.slotName         = "MagicCircle_CoreStar";
		coreStar.proceduralStyle  = ParticleProceduralStyle::FourPointStar;
		coreStar.startDelay       = 0.42f;
		coreStar.rotationSpeedDeg = -110.0f;
		coreStar.localOffset      = DirectX::SimpleMath::Vector3(0.0f, 0.18f, 0.0f);
		coreStar.lifetimeMin      = 1.08f;
		coreStar.lifetimeMax      = 1.08f;
		coreStar.sizeStart        = 0.95f;
		coreStar.sizeEnd          = 1.15f;
		coreStar.shaderParams     = DirectX::SimpleMath::Vector4(3.2f, 1.8f, 0.25f, 8.0f);
		m_emitters.push_back(coreStar);

		ParticleEmitterSlot risingEmbers;
		risingEmbers.slotName         = "MagicCircle_RisingWisps";
		risingEmbers.triggerCue       = "CastSigil";
		risingEmbers.proceduralStyle  = ParticleProceduralStyle::SoftWisp;
		risingEmbers.blendMode        = ParticleBlendMode::Additive;
		risingEmbers.shape            = ParticleSpawnShape::CircleRing;
		risingEmbers.orientationMode  = ParticleOrientationMode::BillboardCamera;
		risingEmbers.startDelay       = 0.18f;
		risingEmbers.burstCount       = 24;
		risingEmbers.spawnRadius      = 2.35f;
		risingEmbers.spreadCone       = 0.6f;
		risingEmbers.speedMin         = 1.8f;
		risingEmbers.speedMax         = 4.2f;
		risingEmbers.lifetimeMin      = 0.70f;
		risingEmbers.lifetimeMax      = 1.15f;
		risingEmbers.drag             = 1.2f;
		risingEmbers.gravity          = -1.5f;
		risingEmbers.vortexOrbitSpeed = 2.0f;
		risingEmbers.sizeStart        = 0.22f;
		risingEmbers.sizeEnd          = 0.04f;
		risingEmbers.startColor       = DirectX::SimpleMath::Vector4(0.45f, 0.90f, 1.0f, 0.9f);
		risingEmbers.endColor         = DirectX::SimpleMath::Vector4(0.15f, 0.40f, 1.0f, 0.0f);
		risingEmbers.shaderParams     = DirectX::SimpleMath::Vector4(2.8f, 2.0f, 0.6f, 2.0f);
		m_emitters.push_back(risingEmbers);
	}

	void ParticleComponent::ApplyHexShieldPreset()
	{
		m_assetPath.clear();
		m_emitters.clear();

		ParticleEmitterSlot hexGrid;
		hexGrid.slotName        = "HexShield_LatticeCombine";
		hexGrid.triggerCue      = "OnBlock";
		hexGrid.proceduralStyle = ParticleProceduralStyle::Hexagon;
		hexGrid.blendMode       = ParticleBlendMode::Additive;
		hexGrid.shape           = ParticleSpawnShape::HexLattice;
		hexGrid.orientationMode = ParticleOrientationMode::EmitterForwardPlane;
		hexGrid.startDelay      = 0.0f;
		hexGrid.lockShapeRadius = true;
		hexGrid.scaleInPortion  = 0.14f;
		hexGrid.fadeOutStart    = 0.68f;
		hexGrid.burstCount      = 19;
		hexGrid.spawnRadius     = 1.35f;
		hexGrid.localOffset     = DirectX::SimpleMath::Vector3(0.0f, 1.45f, 1.40f);
		hexGrid.drag            = 10.5f;
		hexGrid.gravity         = 0.0f;
		hexGrid.lifetimeMin     = 0.85f;
		hexGrid.lifetimeMax     = 0.85f;
		hexGrid.sizeStart       = 0.42f;
		hexGrid.sizeEnd         = 0.42f;
		hexGrid.startColor      = DirectX::SimpleMath::Vector4(0.25f, 0.85f, 1.0f, 0.90f);
		hexGrid.useMidColor     = true;
		hexGrid.midColor        = DirectX::SimpleMath::Vector4(0.65f, 0.98f, 1.0f, 0.85f);
		hexGrid.endColor        = DirectX::SimpleMath::Vector4(0.10f, 0.45f, 1.0f, 0.0f);
		hexGrid.shaderParams    = DirectX::SimpleMath::Vector4(2.6f, 2.4f, 0.32f, 10.0f);
		m_emitters.push_back(hexGrid);

		ParticleEmitterSlot rimRing;
		rimRing.slotName         = "HexShield_RimHalo";
		rimRing.triggerCue       = "OnBlock";
		rimRing.proceduralStyle  = ParticleProceduralStyle::ShockRing;
		rimRing.blendMode        = ParticleBlendMode::Additive;
		rimRing.shape            = ParticleSpawnShape::Point;
		rimRing.orientationMode  = ParticleOrientationMode::EmitterForwardPlane;
		rimRing.startDelay       = 0.14f;
		rimRing.lockShapeRadius  = true;
		rimRing.scaleInPortion   = 0.12f;
		rimRing.fadeOutStart     = 0.70f;
		rimRing.rotationSpeedDeg = 40.0f;
		rimRing.burstCount       = 1;
		rimRing.localOffset      = DirectX::SimpleMath::Vector3(0.0f, 1.45f, 1.42f);
		rimRing.speedMin         = 0.0f;
		rimRing.speedMax         = 0.0f;
		rimRing.gravity          = 0.0f;
		rimRing.lifetimeMin      = 0.72f;
		rimRing.lifetimeMax      = 0.72f;
		rimRing.sizeStart        = 1.80f;
		rimRing.sizeEnd          = 1.92f;
		rimRing.startColor       = DirectX::SimpleMath::Vector4(0.45f, 0.95f, 1.0f, 0.95f);
		rimRing.endColor         = DirectX::SimpleMath::Vector4(0.15f, 0.55f, 1.0f, 0.0f);
		rimRing.shaderParams     = DirectX::SimpleMath::Vector4(2.8f, 2.0f, 0.06f, 3.0f);
		m_emitters.push_back(rimRing);
	}

	void ParticleComponent::ApplyMeteorVFXPreset()
	{
		m_assetPath.clear();
		m_emitters.clear();

		ParticleEmitterSlot flameTrail;
		flameTrail.slotName              = "Meteor_FlameTrail";
		flameTrail.triggerCue            = "MeteorTrail";
		flameTrail.proceduralStyle       = ParticleProceduralStyle::SoftWisp;
		flameTrail.blendMode             = ParticleBlendMode::Additive;
		flameTrail.shape                 = ParticleSpawnShape::Sphere;
		flameTrail.orientationMode       = ParticleOrientationMode::VelocityStretched;
		flameTrail.randomInitialRotation = true;
		flameTrail.burstCount            = 5;
		flameTrail.spawnRadius           = 0.55f;
		flameTrail.speedMin              = 2.0f;
		flameTrail.speedMax              = 6.5f;
		flameTrail.lifetimeMin           = 0.25f;
		flameTrail.lifetimeMax           = 0.45f;
		flameTrail.drag                  = 2.0f;
		flameTrail.gravity               = -3.5f;
		flameTrail.stretchFactor         = 0.04f;
		flameTrail.sizeStart             = 0.95f;
		flameTrail.sizeEnd               = 0.20f;
		flameTrail.startColor            = DirectX::SimpleMath::Vector4(1.0f, 0.85f, 0.25f, 0.95f);
		flameTrail.useMidColor           = true;
		flameTrail.midColor              = DirectX::SimpleMath::Vector4(1.0f, 0.35f, 0.06f, 0.75f);
		flameTrail.endColor              = DirectX::SimpleMath::Vector4(0.30f, 0.05f, 0.02f, 0.0f);
		flameTrail.shaderParams          = DirectX::SimpleMath::Vector4(3.0f, 2.2f, 0.65f, 2.0f);
		m_emitters.push_back(flameTrail);

		ParticleEmitterSlot smokeTrail = flameTrail;
		smokeTrail.slotName        = "Meteor_DarkSmoke";
		smokeTrail.proceduralStyle = ParticleProceduralStyle::ErodedDroplet;
		smokeTrail.blendMode       = ParticleBlendMode::AlphaBlend;
		smokeTrail.orientationMode = ParticleOrientationMode::BillboardCamera;
		smokeTrail.burstCount      = 3;
		smokeTrail.spawnRadius     = 0.65f;
		smokeTrail.speedMin        = 1.0f;
		smokeTrail.speedMax        = 3.5f;
		smokeTrail.lifetimeMin     = 0.45f;
		smokeTrail.lifetimeMax     = 0.80f;
		smokeTrail.sizeStart       = 0.85f;
		smokeTrail.sizeEnd         = 1.45f;
		smokeTrail.useMidColor     = false;
		smokeTrail.startColor      = DirectX::SimpleMath::Vector4(0.18f, 0.14f, 0.14f, 0.70f);
		smokeTrail.endColor        = DirectX::SimpleMath::Vector4(0.08f, 0.08f, 0.09f, 0.0f);
		smokeTrail.shaderParams    = DirectX::SimpleMath::Vector4(0.9f, 2.0f, 0.75f, 0.0f);
		m_emitters.push_back(smokeTrail);

		ParticleEmitterSlot shockwave;
		shockwave.slotName        = "Meteor_ImpactRing";
		shockwave.triggerCue      = "MeteorImpact";
		shockwave.proceduralStyle = ParticleProceduralStyle::ShockRing;
		shockwave.blendMode       = ParticleBlendMode::Additive;
		shockwave.shape           = ParticleSpawnShape::Point;
		shockwave.orientationMode = ParticleOrientationMode::WorldFlatXZ;
		shockwave.burstCount      = 1;
		shockwave.localOffset     = DirectX::SimpleMath::Vector3(0.0f, 0.25f, 0.0f);
		shockwave.speedMin        = 0.0f;
		shockwave.speedMax        = 0.0f;
		shockwave.gravity         = 0.0f;
		shockwave.lifetimeMin     = 0.55f;
		shockwave.lifetimeMax     = 0.55f;
		shockwave.sizeStart       = 1.5f;
		shockwave.sizeEnd         = 7.5f;
		shockwave.startColor      = DirectX::SimpleMath::Vector4(1.0f, 0.60f, 0.15f, 1.0f);
		shockwave.endColor        = DirectX::SimpleMath::Vector4(0.8f, 0.15f, 0.04f, 0.0f);
		shockwave.shaderParams    = DirectX::SimpleMath::Vector4(3.2f, 2.4f, 0.15f, 3.0f);
		m_emitters.push_back(shockwave);

		ParticleEmitterSlot blastDebris;
		blastDebris.slotName              = "Meteor_ImpactDebris";
		blastDebris.triggerCue            = "MeteorImpact";
		blastDebris.proceduralStyle       = ParticleProceduralStyle::StreakSpark;
		blastDebris.blendMode             = ParticleBlendMode::Additive;
		blastDebris.shape                 = ParticleSpawnShape::Hemisphere;
		blastDebris.orientationMode       = ParticleOrientationMode::VelocityStretched;
		blastDebris.randomInitialRotation = false;
		blastDebris.burstCount            = 36;
		blastDebris.spawnRadius           = 0.8f;
		blastDebris.speedMin              = 10.0f;
		blastDebris.speedMax              = 28.0f;
		blastDebris.lifetimeMin           = 0.35f;
		blastDebris.lifetimeMax           = 0.75f;
		blastDebris.drag                  = 2.6f;
		blastDebris.gravity               = 28.0f;
		blastDebris.stretchFactor         = 0.06f;
		blastDebris.sizeStart             = 0.55f;
		blastDebris.sizeEnd               = 0.12f;
		blastDebris.startColor            = DirectX::SimpleMath::Vector4(1.0f, 0.75f, 0.20f, 1.0f);
		blastDebris.endColor              = DirectX::SimpleMath::Vector4(0.95f, 0.22f, 0.05f, 0.0f);
		blastDebris.shaderParams          = DirectX::SimpleMath::Vector4(3.4f, 1.8f, 0.5f, 1.0f);
		m_emitters.push_back(blastDebris);
	}

	void ParticleComponent::OnCombatImpact(const CombatImpactDesc& impact)
	{
		std::string targetCue = "OnDamage";
		switch (impact.impactType)
		{
		case CombatImpactType::Parry:
			targetCue = "OnParry";
			break;
		case CombatImpactType::Block:
			targetCue = "OnBlock";
			break;
		case CombatImpactType::GuardBreak:
			targetCue = "OnGuardBreak";
			break;
		case CombatImpactType::Damage:
		default:
			targetCue = "OnDamage";
			break;
		}

		EmitCue(targetCue, impact.contactPoint, impact.contactNormal, impact.intensity);
	}

	bool ParticleComponent::LoadAsset(const std::string& assetPath)
	{
		const std::string resolved = AssetRegistry::ResolvePath(assetPath);
		std::ifstream file(resolved);
		if (!file.is_open() && resolved != assetPath)
		{
			file.open(assetPath);
		}
		if (!file.is_open())
		{
			return false;
		}

		try
		{
			nlohmann::json j;
			file >> j;
			m_assetPath = NormalizeVFXAssetPath(assetPath);
			DeserializeData(j);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool ParticleComponent::SaveAsset(const std::string& assetPath)
	{
		const std::string normalizedPath = NormalizeVFXAssetPath(assetPath);
		if (normalizedPath.empty())
		{
			return false;
		}

		nlohmann::json j;
		j["AssetType"] = "VFXAsset";
		j["Version"]   = 2;
		SerializeData(j);

		const std::string targetPath = AssetRegistry::ResolveWritePath(normalizedPath);
		std::error_code ec;
		std::filesystem::create_directories(std::filesystem::path(targetPath).parent_path(), ec);

		std::ofstream file(targetPath);
		if (file.is_open())
		{
			file << j.dump(4);
			file.close();
			m_assetPath = normalizedPath;
			InvalidateCachedVFXAsset(normalizedPath);
			if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
			{
				registry->GetOrRegisterPath(normalizedPath);
			}
			return true;
		}
		return false;
	}

	nlohmann::json ParticleComponent::Serialize()
	{
		nlohmann::json j;
		j["Type"] = "ParticleComponent";
		if (!m_assetPath.empty())
		{
			j["AssetPath"] = m_assetPath;
			j["HasCustomOffsets"] = m_trail.hasCustomOffsets;
			if (m_trail.hasCustomOffsets)
			{
				j["BaseOffset"] = { m_trail.baseOffset.x, m_trail.baseOffset.y, m_trail.baseOffset.z };
				j["TipOffset"]  = { m_trail.tipOffset.x, m_trail.tipOffset.y, m_trail.tipOffset.z };
			}
			return j;
		}

		SerializeData(j);
		return j;
	}

	void ParticleComponent::SerializeData(nlohmann::json& j) const
	{
		j["ImpactHeightOffset"] = m_impactHeightOffset;

		// - Serialize Emitter Slots
		nlohmann::json emittersArray = nlohmann::json::array();
		for (const auto& slot : m_emitters)
		{
			nlohmann::json s;
			s["SlotName"]          = slot.slotName;
			s["TriggerCue"]        = slot.triggerCue;
			s["ShaderName"]        = slot.shaderName;
			s["CustomTexturePath"] = slot.customTexturePath;
			s["BlendMode"]         = static_cast<int>(slot.blendMode);
			s["Shape"]             = static_cast<int>(slot.shape);
			s["Enabled"]           = slot.enabled;
			s["Looping"]           = slot.looping;
			s["RateOverTime"]      = slot.rateOverTime;
			s["BurstCount"]        = slot.burstCount;
			s["SpreadCone"]        = slot.spreadCone;
			s["SpawnRadius"]       = slot.spawnRadius;
			s["LocalOffset"]       = { slot.localOffset.x, slot.localOffset.y, slot.localOffset.z };
			s["SpeedMin"]          = slot.speedMin;
			s["SpeedMax"]          = slot.speedMax;
			s["LifetimeMin"]       = slot.lifetimeMin;
			s["LifetimeMax"]       = slot.lifetimeMax;
			s["Drag"]              = slot.drag;
			s["Gravity"]           = slot.gravity;
			s["StretchFactor"]     = slot.stretchFactor;
			s["SizeStart"]         = slot.sizeStart;
			s["SizeEnd"]           = slot.sizeEnd;
			s["StartColor"]        = { slot.startColor.x, slot.startColor.y, slot.startColor.z, slot.startColor.w };
			s["EndColor"]          = { slot.endColor.x, slot.endColor.y, slot.endColor.z, slot.endColor.w };
			s["ShaderParams"]          = { slot.shaderParams.x, slot.shaderParams.y, slot.shaderParams.z, slot.shaderParams.w };
			s["ProceduralStyle"]       = static_cast<int>(slot.proceduralStyle);
			s["OrientationMode"]       = static_cast<int>(slot.orientationMode);
			s["AttachToOwner"]         = slot.attachToOwner;
			s["LocalRotationDeg"]      = { slot.localRotationDeg.x, slot.localRotationDeg.y, slot.localRotationDeg.z };
			s["StartDelay"]            = slot.startDelay;
			s["LockShapeRadius"]       = slot.lockShapeRadius;
			s["ScaleInPortion"]        = slot.scaleInPortion;
			s["FadeOutStart"]          = slot.fadeOutStart;
			s["RotationSpeedDeg"]      = slot.rotationSpeedDeg;
			s["RandomInitialRotation"] = slot.randomInitialRotation;
			s["RadialVelocity"]        = slot.radialVelocity;
			s["VortexOrbitSpeed"]      = slot.vortexOrbitSpeed;
			s["WindInfluence"]         = slot.windInfluence;
			s["UseMidColor"]           = slot.useMidColor;
			s["MidColor"]              = { slot.midColor.x, slot.midColor.y, slot.midColor.z, slot.midColor.w };
			s["ImageRevealMode"]       = static_cast<int>(slot.imageRevealMode);
			s["ImageAlphaMode"]        = static_cast<int>(slot.imageAlphaMode);
			s["ImageReverseWipe"]      = slot.imageReverseWipe;
			s["ImageRevealStart"]      = slot.imageRevealStart;
			s["ImageRevealEnd"]        = slot.imageRevealEnd;
			s["ImageRevealSoftness"]   = slot.imageRevealSoftness;
			s["ImageRevealAngleDeg"]   = slot.imageRevealAngleDeg;
			s["ImageDissolveStrength"] = slot.imageDissolveStrength;
			s["ImageUVDistort"]        = slot.imageUVDistort;
			s["ImageUVScale"]          = { slot.imageUVScale.x, slot.imageUVScale.y };
			s["ImageUVScroll"]         = { slot.imageUVScroll.x, slot.imageUVScroll.y };
			s["ImageFlipbookCols"]     = slot.imageFlipbookCols;
			s["ImageFlipbookRows"]     = slot.imageFlipbookRows;
			s["ImageFlipbookCycles"]   = slot.imageFlipbookCycles;
			emittersArray.push_back(s);
		}
		j["Emitters"] = emittersArray;

		// - Serialize Ribbon Trail Module
		nlohmann::json trailJson;
		trailJson["Enabled"]              = m_trail.enabled;
		trailJson["HasCustomOffsets"]     = m_trail.hasCustomOffsets;
		trailJson["ShowDebugBladeLine"]   = m_trail.showDebugBladeLine;
		trailJson["EnablePhase2Boost"]    = m_trail.enablePhase2Boost;
		trailJson["ShaderName"]           = m_trail.shaderName;
		trailJson["BlendMode"]            = static_cast<int>(m_trail.blendMode);
		trailJson["BaseOffset"]           = { m_trail.baseOffset.x, m_trail.baseOffset.y, m_trail.baseOffset.z };
		trailJson["TipOffset"]            = { m_trail.tipOffset.x, m_trail.tipOffset.y, m_trail.tipOffset.z };
		trailJson["Lifetime"]             = m_trail.lifetime;
		trailJson["Subdivisions"]         = m_trail.subdivisions;
		trailJson["MinVertexDistance"]    = m_trail.minVertexDistance;
		trailJson["CoreColor"]            = { m_trail.coreColor.x, m_trail.coreColor.y, m_trail.coreColor.z, m_trail.coreColor.w };
		trailJson["EdgeColor"]            = { m_trail.edgeColor.x, m_trail.edgeColor.y, m_trail.edgeColor.z, m_trail.edgeColor.w };
		trailJson["EmissiveIntensity"]    = m_trail.emissiveIntensity;
		trailJson["TipFalloffPower"]      = m_trail.tipFalloffPower;
		trailJson["NoiseScale"]           = m_trail.noiseScale;
		trailJson["NoiseScrollSpeed"]     = m_trail.noiseScrollSpeed;
		trailJson["ErosionStrength"]      = m_trail.erosionStrength;
		trailJson["LeadingEdgeSharpness"] = m_trail.leadingEdgeSharpness;
		j["TrailModule"]                  = trailJson;
	}

	void ParticleComponent::Deserialize(const nlohmann::json& data)
	{
		if (data.contains("AssetPath") && data["AssetPath"].is_string() && !data["AssetPath"].get<std::string>().empty())
		{
			m_assetPath = data["AssetPath"].get<std::string>();
			LoadAsset(m_assetPath);

			// - Apply per-actor geometric overrides if defined in actor data
			if (data.contains("HasCustomOffsets") && data["HasCustomOffsets"].is_boolean())
			{
				m_trail.hasCustomOffsets = data["HasCustomOffsets"].get<bool>();
			}
			if (data.contains("BaseOffset") && data["BaseOffset"].is_array() && data["BaseOffset"].size() >= 3)
			{
				m_trail.baseOffset = DirectX::SimpleMath::Vector3(
					data["BaseOffset"][0].is_number() ? data["BaseOffset"][0].get<float>() : 0.0f,
					data["BaseOffset"][1].is_number() ? data["BaseOffset"][1].get<float>() : 0.0f,
					data["BaseOffset"][2].is_number() ? data["BaseOffset"][2].get<float>() : 0.0f
				);
			}
			if (data.contains("TipOffset") && data["TipOffset"].is_array() && data["TipOffset"].size() >= 3)
			{
				m_trail.tipOffset = DirectX::SimpleMath::Vector3(
					data["TipOffset"][0].is_number() ? data["TipOffset"][0].get<float>() : 0.0f,
					data["TipOffset"][1].is_number() ? data["TipOffset"][1].get<float>() : 0.0f,
					data["TipOffset"][2].is_number() ? data["TipOffset"][2].get<float>() : 0.0f
				);
			}
			return;
		}

		DeserializeData(data);
	}

	static void ParseEmittersFromJSON(const nlohmann::json& data, std::vector<ParticleEmitterSlot>& outEmitters)
	{
		if (!data.contains("Emitters") || !data["Emitters"].is_array())
		{
			return;
		}

		outEmitters.clear();
		for (const auto& s : data["Emitters"])
		{
			if (!s.is_object()) continue;
			ParticleEmitterSlot slot;
			if (s.contains("SlotName") && s["SlotName"].is_string()) slot.slotName = s["SlotName"].get<std::string>();
			if (s.contains("TriggerCue") && s["TriggerCue"].is_string()) slot.triggerCue = s["TriggerCue"].get<std::string>();
			if (s.contains("ShaderName") && s["ShaderName"].is_string()) slot.shaderName = s["ShaderName"].get<std::string>();
			else if (s.contains("PixelShaderName") && s["PixelShaderName"].is_string()) slot.shaderName = s["PixelShaderName"].get<std::string>();
			if (s.contains("CustomTexturePath") && s["CustomTexturePath"].is_string()) slot.customTexturePath = s["CustomTexturePath"].get<std::string>();
			if (s.contains("BlendMode") && s["BlendMode"].is_number()) slot.blendMode = static_cast<ParticleBlendMode>(s["BlendMode"].get<int>());
			if (s.contains("Shape") && s["Shape"].is_number()) slot.shape = static_cast<ParticleSpawnShape>(s["Shape"].get<int>());
			if (s.contains("Enabled") && s["Enabled"].is_boolean()) slot.enabled = s["Enabled"].get<bool>();
			if (s.contains("Looping") && s["Looping"].is_boolean()) slot.looping = s["Looping"].get<bool>();
			if (s.contains("RateOverTime") && s["RateOverTime"].is_number()) slot.rateOverTime = s["RateOverTime"].get<float>();
			if (s.contains("BurstCount") && s["BurstCount"].is_number()) slot.burstCount = s["BurstCount"].get<int>();
			if (s.contains("SpreadCone") && s["SpreadCone"].is_number()) slot.spreadCone = s["SpreadCone"].get<float>();
			if (s.contains("SpawnRadius") && s["SpawnRadius"].is_number()) slot.spawnRadius = s["SpawnRadius"].get<float>();
			if (s.contains("LocalOffset") && s["LocalOffset"].is_array() && s["LocalOffset"].size() >= 3)
			{
				slot.localOffset = DirectX::SimpleMath::Vector3(
					s["LocalOffset"][0].is_number() ? s["LocalOffset"][0].get<float>() : 0.0f,
					s["LocalOffset"][1].is_number() ? s["LocalOffset"][1].get<float>() : 0.0f,
					s["LocalOffset"][2].is_number() ? s["LocalOffset"][2].get<float>() : 0.0f
				);
			}
			if (s.contains("SpeedMin") && s["SpeedMin"].is_number()) slot.speedMin = s["SpeedMin"].get<float>();
			if (s.contains("SpeedMax") && s["SpeedMax"].is_number()) slot.speedMax = s["SpeedMax"].get<float>();
			if (s.contains("LifetimeMin") && s["LifetimeMin"].is_number()) slot.lifetimeMin = s["LifetimeMin"].get<float>();
			if (s.contains("LifetimeMax") && s["LifetimeMax"].is_number()) slot.lifetimeMax = s["LifetimeMax"].get<float>();
			if (s.contains("Drag") && s["Drag"].is_number()) slot.drag = s["Drag"].get<float>();
			if (s.contains("Gravity"))
			{
				if (s["Gravity"].is_number())
				{
					slot.gravity = s["Gravity"].get<float>();
				}
				else if (s["Gravity"].is_array() && s["Gravity"].size() >= 2)
				{
					float gy = s["Gravity"][1].is_number() ? s["Gravity"][1].get<float>() : 0.0f;
					slot.gravity = (gy < 0.0f) ? -gy : gy;
				}
			}
			if (s.contains("StretchFactor") && s["StretchFactor"].is_number()) slot.stretchFactor = s["StretchFactor"].get<float>();
			if (s.contains("SizeStart") && s["SizeStart"].is_number()) slot.sizeStart = s["SizeStart"].get<float>();
			if (s.contains("SizeEnd") && s["SizeEnd"].is_number()) slot.sizeEnd = s["SizeEnd"].get<float>();

			// - Support both StartColor and legacy ColorStart
			if (s.contains("StartColor") && s["StartColor"].is_array() && s["StartColor"].size() >= 4)
			{
				slot.startColor = DirectX::SimpleMath::Vector4(
					s["StartColor"][0].is_number() ? s["StartColor"][0].get<float>() : 1.0f,
					s["StartColor"][1].is_number() ? s["StartColor"][1].get<float>() : 1.0f,
					s["StartColor"][2].is_number() ? s["StartColor"][2].get<float>() : 1.0f,
					s["StartColor"][3].is_number() ? s["StartColor"][3].get<float>() : 1.0f
				);
			}
			else if (s.contains("ColorStart") && s["ColorStart"].is_array() && s["ColorStart"].size() >= 4)
			{
				slot.startColor = DirectX::SimpleMath::Vector4(
					s["ColorStart"][0].is_number() ? s["ColorStart"][0].get<float>() : 1.0f,
					s["ColorStart"][1].is_number() ? s["ColorStart"][1].get<float>() : 1.0f,
					s["ColorStart"][2].is_number() ? s["ColorStart"][2].get<float>() : 1.0f,
					s["ColorStart"][3].is_number() ? s["ColorStart"][3].get<float>() : 1.0f
				);
			}

			// - Support both EndColor and legacy ColorEnd
			if (s.contains("EndColor") && s["EndColor"].is_array() && s["EndColor"].size() >= 4)
			{
				slot.endColor = DirectX::SimpleMath::Vector4(
					s["EndColor"][0].is_number() ? s["EndColor"][0].get<float>() : 1.0f,
					s["EndColor"][1].is_number() ? s["EndColor"][1].get<float>() : 1.0f,
					s["EndColor"][2].is_number() ? s["EndColor"][2].get<float>() : 1.0f,
					s["EndColor"][3].is_number() ? s["EndColor"][3].get<float>() : 0.0f
				);
			}
			else if (s.contains("ColorEnd") && s["ColorEnd"].is_array() && s["ColorEnd"].size() >= 4)
			{
				slot.endColor = DirectX::SimpleMath::Vector4(
					s["ColorEnd"][0].is_number() ? s["ColorEnd"][0].get<float>() : 1.0f,
					s["ColorEnd"][1].is_number() ? s["ColorEnd"][1].get<float>() : 1.0f,
					s["ColorEnd"][2].is_number() ? s["ColorEnd"][2].get<float>() : 1.0f,
					s["ColorEnd"][3].is_number() ? s["ColorEnd"][3].get<float>() : 0.0f
				);
			}

			if (s.contains("ShaderParams") && s["ShaderParams"].is_array() && s["ShaderParams"].size() >= 4)
			{
				slot.shaderParams = DirectX::SimpleMath::Vector4(
					s["ShaderParams"][0].is_number() ? s["ShaderParams"][0].get<float>() : 1.0f,
					s["ShaderParams"][1].is_number() ? s["ShaderParams"][1].get<float>() : 1.0f,
					s["ShaderParams"][2].is_number() ? s["ShaderParams"][2].get<float>() : 1.0f,
					s["ShaderParams"][3].is_number() ? s["ShaderParams"][3].get<float>() : 0.0f
				);
			}

			if (s.contains("ProceduralStyle") && s["ProceduralStyle"].is_number())
			{
				slot.proceduralStyle = static_cast<ParticleProceduralStyle>(s["ProceduralStyle"].get<int>());
			}
			if (s.contains("OrientationMode") && s["OrientationMode"].is_number())
			{
				slot.orientationMode = static_cast<ParticleOrientationMode>(s["OrientationMode"].get<int>());
			}
			if (s.contains("AttachToOwner") && s["AttachToOwner"].is_boolean())
			{
				slot.attachToOwner = s["AttachToOwner"].get<bool>();
			}
			auto readJsonVec2 = [&](const char* key, DirectX::SimpleMath::Vector2& dst)
			{
				if (s.contains(key) && s[key].is_array() && s[key].size() >= 2)
				{
					dst.x = s[key][0].is_number() ? s[key][0].get<float>() : dst.x;
					dst.y = s[key][1].is_number() ? s[key][1].get<float>() : dst.y;
				}
			};
			if (s.contains("LocalRotationDeg") && s["LocalRotationDeg"].is_array() && s["LocalRotationDeg"].size() >= 3)
			{
				slot.localRotationDeg.x = s["LocalRotationDeg"][0].is_number() ? s["LocalRotationDeg"][0].get<float>() : slot.localRotationDeg.x;
				slot.localRotationDeg.y = s["LocalRotationDeg"][1].is_number() ? s["LocalRotationDeg"][1].get<float>() : slot.localRotationDeg.y;
				slot.localRotationDeg.z = s["LocalRotationDeg"][2].is_number() ? s["LocalRotationDeg"][2].get<float>() : slot.localRotationDeg.z;
			}
			if (s.contains("StartDelay") && s["StartDelay"].is_number()) slot.startDelay = s["StartDelay"].get<float>();
			if (s.contains("LockShapeRadius") && s["LockShapeRadius"].is_boolean()) slot.lockShapeRadius = s["LockShapeRadius"].get<bool>();
			if (s.contains("ScaleInPortion") && s["ScaleInPortion"].is_number()) slot.scaleInPortion = s["ScaleInPortion"].get<float>();
			if (s.contains("FadeOutStart") && s["FadeOutStart"].is_number()) slot.fadeOutStart = s["FadeOutStart"].get<float>();
			if (s.contains("RotationSpeedDeg") && s["RotationSpeedDeg"].is_number()) slot.rotationSpeedDeg = s["RotationSpeedDeg"].get<float>();
			if (s.contains("RandomInitialRotation") && s["RandomInitialRotation"].is_boolean()) slot.randomInitialRotation = s["RandomInitialRotation"].get<bool>();
			if (s.contains("RadialVelocity") && s["RadialVelocity"].is_number()) slot.radialVelocity = s["RadialVelocity"].get<float>();
			if (s.contains("VortexOrbitSpeed") && s["VortexOrbitSpeed"].is_number()) slot.vortexOrbitSpeed = s["VortexOrbitSpeed"].get<float>();
			if (s.contains("WindInfluence") && s["WindInfluence"].is_number()) slot.windInfluence = s["WindInfluence"].get<float>();
			if (s.contains("UseMidColor") && s["UseMidColor"].is_boolean()) slot.useMidColor = s["UseMidColor"].get<bool>();
			if (s.contains("MidColor") && s["MidColor"].is_array() && s["MidColor"].size() >= 4)
			{
				slot.midColor = DirectX::SimpleMath::Vector4(
					s["MidColor"][0].is_number() ? s["MidColor"][0].get<float>() : 1.0f,
					s["MidColor"][1].is_number() ? s["MidColor"][1].get<float>() : 1.0f,
					s["MidColor"][2].is_number() ? s["MidColor"][2].get<float>() : 1.0f,
					s["MidColor"][3].is_number() ? s["MidColor"][3].get<float>() : 1.0f
				);
			}
			if (s.contains("ImageRevealMode") && s["ImageRevealMode"].is_number())
			{
				int rm = std::clamp(s["ImageRevealMode"].get<int>(), 0, static_cast<int>(ParticleImageRevealMode::NoiseDissolve));
				slot.imageRevealMode = static_cast<ParticleImageRevealMode>(rm);
			}
			if (s.contains("ImageAlphaMode") && s["ImageAlphaMode"].is_number())
			{
				int am = std::clamp(s["ImageAlphaMode"].get<int>(), 0, static_cast<int>(ParticleImageAlphaMode::LuminanceAsAlpha));
				slot.imageAlphaMode = static_cast<ParticleImageAlphaMode>(am);
			}
			if (s.contains("ImageReverseWipe") && s["ImageReverseWipe"].is_boolean()) slot.imageReverseWipe = s["ImageReverseWipe"].get<bool>();
			if (s.contains("ImageRevealStart") && s["ImageRevealStart"].is_number()) slot.imageRevealStart = s["ImageRevealStart"].get<float>();
			if (s.contains("ImageRevealEnd") && s["ImageRevealEnd"].is_number()) slot.imageRevealEnd = s["ImageRevealEnd"].get<float>();
			if (s.contains("ImageRevealSoftness") && s["ImageRevealSoftness"].is_number()) slot.imageRevealSoftness = s["ImageRevealSoftness"].get<float>();
			if (s.contains("ImageRevealAngleDeg") && s["ImageRevealAngleDeg"].is_number()) slot.imageRevealAngleDeg = s["ImageRevealAngleDeg"].get<float>();
			if (s.contains("ImageDissolveStrength") && s["ImageDissolveStrength"].is_number()) slot.imageDissolveStrength = s["ImageDissolveStrength"].get<float>();
			if (s.contains("ImageUVDistort") && s["ImageUVDistort"].is_number()) slot.imageUVDistort = s["ImageUVDistort"].get<float>();
			readJsonVec2("ImageUVScale", slot.imageUVScale);
			readJsonVec2("ImageUVScroll", slot.imageUVScroll);
			if (s.contains("ImageFlipbookCols") && s["ImageFlipbookCols"].is_number()) slot.imageFlipbookCols = (std::max)(1, s["ImageFlipbookCols"].get<int>());
			if (s.contains("ImageFlipbookRows") && s["ImageFlipbookRows"].is_number()) slot.imageFlipbookRows = (std::max)(1, s["ImageFlipbookRows"].get<int>());
			if (s.contains("ImageFlipbookCycles") && s["ImageFlipbookCycles"].is_number()) slot.imageFlipbookCycles = s["ImageFlipbookCycles"].get<float>();
			outEmitters.push_back(slot);
		}
	}

	const std::vector<ParticleEmitterSlot>& ParticleComponent::GetCachedAssetSlots(const std::string& assetPath)
	{
		static const std::vector<ParticleEmitterSlot> s_emptySlots;
		const std::string normPath = NormalizeVFXAssetPath(assetPath);
		if (normPath.empty())
		{
			return s_emptySlots;
		}

		auto cacheIt = s_vfxAssetCache.find(normPath);
		if (cacheIt != s_vfxAssetCache.end())
		{
			return cacheIt->second;
		}

		const std::string resolved = AssetRegistry::ResolvePath(normPath);
		std::ifstream file(resolved);
		if (!file.is_open() && resolved != normPath)
		{
			file.open(normPath);
		}
		if (!file.is_open())
		{
			return s_emptySlots;
		}

		try
		{
			nlohmann::json j;
			file >> j;
			std::vector<ParticleEmitterSlot> parsedSlots;
			ParseEmittersFromJSON(j, parsedSlots);
			auto [insertedIt, _] = s_vfxAssetCache.emplace(normPath, std::move(parsedSlots));
			return insertedIt->second;
		}
		catch (...)
		{
			return s_emptySlots;
		}
	}

	std::vector<std::string> ParticleComponent::GetCueNamesInAsset(const std::string& assetPath)
	{
		std::vector<std::string> cues;
		const auto& slots = GetCachedAssetSlots(assetPath);
		for (const auto& slot : slots)
		{
			if (!slot.triggerCue.empty() &&
				std::find(cues.begin(), cues.end(), slot.triggerCue) == cues.end())
			{
				cues.push_back(slot.triggerCue);
			}
		}
		return cues;
	}

	std::vector<std::string> ParticleComponent::ListAvailableVFXAssets()
	{
		std::vector<std::string> assets;
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			for (const AssetMetadata* meta : registry->GetAssetsByType(AssetType::VFX))
			{
				if (meta)
				{
					assets.push_back(meta->virtualPath);
				}
			}
			std::sort(assets.begin(), assets.end());
			return assets;
		}

		std::error_code ec;
		const std::filesystem::path vfxDir = StringUtils::Utf8ToPath(AssetRegistry::ResolvePath("Resources/Data/VFX"));
		if (std::filesystem::exists(vfxDir, ec) && std::filesystem::is_directory(vfxDir, ec))
		{
			for (const auto& entry : std::filesystem::directory_iterator(vfxDir, ec))
			{
				if (ec || !entry.is_regular_file()) continue;
				if (entry.path().extension() == L".json")
				{
					assets.push_back("Resources/Data/VFX/" + StringUtils::PathToUtf8(entry.path().filename()));
				}
			}
		}

		std::sort(assets.begin(), assets.end());
		return assets;
	}

	static void ParseTrailModuleFromJSON(const nlohmann::json& t, ParticleTrailModule& outTrail)
	{
		if (t.contains("Enabled") && t["Enabled"].is_boolean()) outTrail.enabled = t["Enabled"].get<bool>();
		if (t.contains("HasCustomOffsets") && t["HasCustomOffsets"].is_boolean()) outTrail.hasCustomOffsets = t["HasCustomOffsets"].get<bool>();
		if (t.contains("ShowDebugBladeLine") && t["ShowDebugBladeLine"].is_boolean()) outTrail.showDebugBladeLine = t["ShowDebugBladeLine"].get<bool>();
		if (t.contains("EnablePhase2Boost") && t["EnablePhase2Boost"].is_boolean()) outTrail.enablePhase2Boost = t["EnablePhase2Boost"].get<bool>();
		if (t.contains("ShaderName") && t["ShaderName"].is_string()) outTrail.shaderName = t["ShaderName"].get<std::string>();
		if (t.contains("BlendMode") && t["BlendMode"].is_number()) outTrail.blendMode = static_cast<ParticleBlendMode>(t["BlendMode"].get<int>());
		if (t.contains("Lifetime") && t["Lifetime"].is_number()) outTrail.lifetime = t["Lifetime"].get<float>();
		if (t.contains("Subdivisions") && t["Subdivisions"].is_number()) outTrail.subdivisions = t["Subdivisions"].get<int>();
		if (t.contains("MinVertexDistance") && t["MinVertexDistance"].is_number()) outTrail.minVertexDistance = t["MinVertexDistance"].get<float>();
		if (t.contains("EmissiveIntensity") && t["EmissiveIntensity"].is_number()) outTrail.emissiveIntensity = t["EmissiveIntensity"].get<float>();
		if (t.contains("TipFalloffPower") && t["TipFalloffPower"].is_number()) outTrail.tipFalloffPower = t["TipFalloffPower"].get<float>();
		if (t.contains("NoiseScale") && t["NoiseScale"].is_number()) outTrail.noiseScale = t["NoiseScale"].get<float>();
		if (t.contains("NoiseScrollSpeed") && t["NoiseScrollSpeed"].is_number()) outTrail.noiseScrollSpeed = t["NoiseScrollSpeed"].get<float>();
		if (t.contains("ErosionStrength") && t["ErosionStrength"].is_number()) outTrail.erosionStrength = t["ErosionStrength"].get<float>();
		if (t.contains("LeadingEdgeSharpness") && t["LeadingEdgeSharpness"].is_number()) outTrail.leadingEdgeSharpness = t["LeadingEdgeSharpness"].get<float>();
		if (t.contains("BaseOffset") && t["BaseOffset"].is_array() && t["BaseOffset"].size() >= 3)
		{
			outTrail.baseOffset = DirectX::SimpleMath::Vector3(
				t["BaseOffset"][0].is_number() ? t["BaseOffset"][0].get<float>() : 0.0f,
				t["BaseOffset"][1].is_number() ? t["BaseOffset"][1].get<float>() : 0.0f,
				t["BaseOffset"][2].is_number() ? t["BaseOffset"][2].get<float>() : 0.0f
			);
		}
		if (t.contains("TipOffset") && t["TipOffset"].is_array() && t["TipOffset"].size() >= 3)
		{
			outTrail.tipOffset = DirectX::SimpleMath::Vector3(
				t["TipOffset"][0].is_number() ? t["TipOffset"][0].get<float>() : 0.0f,
				t["TipOffset"][1].is_number() ? t["TipOffset"][1].get<float>() : 0.0f,
				t["TipOffset"][2].is_number() ? t["TipOffset"][2].get<float>() : 0.0f
			);
		}
		if (t.contains("CoreColor") && t["CoreColor"].is_array() && t["CoreColor"].size() >= 4)
		{
			outTrail.coreColor = DirectX::SimpleMath::Vector4(
				t["CoreColor"][0].is_number() ? t["CoreColor"][0].get<float>() : 1.0f,
				t["CoreColor"][1].is_number() ? t["CoreColor"][1].get<float>() : 1.0f,
				t["CoreColor"][2].is_number() ? t["CoreColor"][2].get<float>() : 1.0f,
				t["CoreColor"][3].is_number() ? t["CoreColor"][3].get<float>() : 1.0f
			);
		}
		if (t.contains("EdgeColor") && t["EdgeColor"].is_array() && t["EdgeColor"].size() >= 4)
		{
			outTrail.edgeColor = DirectX::SimpleMath::Vector4(
				t["EdgeColor"][0].is_number() ? t["EdgeColor"][0].get<float>() : 1.0f,
				t["EdgeColor"][1].is_number() ? t["EdgeColor"][1].get<float>() : 1.0f,
				t["EdgeColor"][2].is_number() ? t["EdgeColor"][2].get<float>() : 1.0f,
				t["EdgeColor"][3].is_number() ? t["EdgeColor"][3].get<float>() : 1.0f
			);
		}
	}

	const ParticleTrailModule* ParticleComponent::GetCachedAssetTrail(const std::string& assetPath)
	{
		const std::string normPath = NormalizeVFXAssetPath(assetPath);
		if (normPath.empty()) return nullptr;
		auto cacheIt = s_vfxTrailCache.find(normPath);
		if (cacheIt != s_vfxTrailCache.end())
		{
			return &cacheIt->second;
		}
		const std::string resolved = AssetRegistry::ResolvePath(normPath);
		std::ifstream file(resolved);
		if (!file.is_open() && resolved != normPath) file.open(normPath);
		if (!file.is_open()) return nullptr;
		try
		{
			nlohmann::json j;
			file >> j;
			if (j.contains("TrailModule") && j["TrailModule"].is_object())
			{
				ParticleTrailModule parsedTrail;
				ParseTrailModuleFromJSON(j["TrailModule"], parsedTrail);
				auto [insertedIt, _] = s_vfxTrailCache.emplace(normPath, std::move(parsedTrail));
				return &insertedIt->second;
			}
		}
		catch (...) {}
		return nullptr;
	}

	void ParticleComponent::InvalidateCachedVFXAsset(const std::string& assetPath)
	{
		if (assetPath.empty())
		{
			s_vfxAssetCache.clear();
			s_vfxTrailCache.clear();
		}
		else
		{
			const std::string norm = NormalizeVFXAssetPath(assetPath);
			s_vfxAssetCache.erase(norm);
			s_vfxTrailCache.erase(norm);
		}
	}

	void ParticleComponent::DeserializeData(const nlohmann::json& data)
	{
		m_runtimeSlots.clear();
		m_runtimeSlotGroups.clear();

		if (data.contains("ImpactHeightOffset") && data["ImpactHeightOffset"].is_number())
		{
			m_impactHeightOffset = data["ImpactHeightOffset"].get<float>();
		}

		// - Deserialize Emitters
		ParseEmittersFromJSON(data, m_emitters);

		// - Deserialize Trail Module
		const nlohmann::json* trailSrc = nullptr;
		if (data.contains("TrailModule") && data["TrailModule"].is_object())
		{
			trailSrc = &data["TrailModule"];
		}
		else if (data.contains("Type") && data["Type"] == "WeaponTrailComponent")
		{
			trailSrc = &data;
			m_trail.enabled = true;
		}

		if (trailSrc)
		{
			ParseTrailModuleFromJSON(*trailSrc, m_trail);
		}

#if HEIN_WITH_EDITOR
		SyncPreviewCueSelection();
#endif
	}

#if HEIN_WITH_EDITOR
	void ParticleComponent::DrawVFXAssetToolbarUI(GameContext& gameContext)
	{
		static std::vector<std::string> s_availableAssets;
		static bool s_assetsInitialized = false;
		if (!s_assetsInitialized)
		{
			s_availableAssets = ListAvailableVFXAssets();
			s_assetsInitialized = true;
		}

		char assetPathBuf[256];
		strncpy_s(assetPathBuf, m_assetPath.c_str(), sizeof(assetPathBuf) - 1);
		if (ImGui::InputText("VFX Asset Path", assetPathBuf, sizeof(assetPathBuf)))
		{
			m_assetPath = assetPathBuf;
		}
		ImGui::SameLine();
		if (ImGui::Button("Browse##AssetPath"))
		{
			HWND windowHandle = gameContext.deviceResources.GetWindow();
			std::wstring file = HEIN::EditorUtils::OpenFileDialog(
				L"JSON Files\0*.json\0All Files\0*.*\0", windowHandle);
			if (!file.empty())
			{
				std::wstring rel = HEIN::EditorUtils::MakeRelativePath(file);
				std::string relStr = StringUtils::ToString(rel);
				std::replace(relStr.begin(), relStr.end(), '\\', '/');
				m_assetPath = NormalizeVFXAssetPath(relStr);
			}
		}
		if (ImGui::Button("Load VFX Asset"))
		{
			InvalidateCachedVFXAsset(m_assetPath);
			if (LoadAsset(m_assetPath))
			{
				AutoDetectProjectilePreviewCues();
				ClearPreviewPool();
				TriggerEditorPreviewBurst();
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Save VFX Asset"))
		{
			if (SaveAsset(m_assetPath))
			{
				s_availableAssets = ListAvailableVFXAssets();
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Refresh"))
		{
			InvalidateCachedVFXAsset("");
			s_availableAssets = ListAvailableVFXAssets();
		}

		const std::string normalizedCurrent = NormalizeVFXAssetPath(m_assetPath);
		const char* comboPreview = normalizedCurrent.empty() ? "<Select VFX Asset>" : normalizedCurrent.c_str();
		if (ImGui::BeginCombo("Available VFX Assets", comboPreview))
		{
			for (const auto& assetPath : s_availableAssets)
			{
				const bool isSelected = (assetPath == normalizedCurrent);
				if (ImGui::Selectable(assetPath.c_str(), isSelected))
				{
					m_assetPath = assetPath;
					if (LoadAsset(m_assetPath))
					{
						AutoDetectProjectilePreviewCues();
						ClearPreviewPool();
						TriggerEditorPreviewBurst();
					}
				}
				if (isSelected)
				{
					ImGui::SetItemDefaultFocus();
				}
			}
			ImGui::EndCombo();
		}

		static char s_newAssetName[128] = "NewVFX";
		auto sanitizeAssetName = [](const char* rawInput, const char* fallbackName) -> std::string
		{
			std::string rawName = rawInput ? rawInput : "";
			std::string cleanName;
			cleanName.reserve(rawName.size());
			for (char ch : rawName)
			{
				if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')
				{
					cleanName.push_back(ch);
				}
			}
			return cleanName.empty() ? std::string(fallbackName) : cleanName;
		};

		ImGui::SetNextItemWidth(160.0f);
		ImGui::InputText("##NewVFXName", s_newAssetName, sizeof(s_newAssetName));
		ImGui::SameLine();
		if (ImGui::Button("+ New VFX"))
		{
			const std::string cleanName = sanitizeAssetName(s_newAssetName, "NewVFX");
			const std::string newAssetPath = "Resources/Data/VFX/" + cleanName + ".json";
			m_assetPath = newAssetPath;
			m_emitters.clear();

			ParticleEmitterSlot defaultSlot;
			defaultSlot.slotName   = cleanName + "_Core";
			defaultSlot.triggerCue = "Default";
			defaultSlot.burstCount = 1;
			defaultSlot.lifetimeMin = 0.8f;
			defaultSlot.lifetimeMax = 1.0f;
			defaultSlot.sizeStart   = 1.2f;
			defaultSlot.sizeEnd     = 1.5f;
			defaultSlot.startColor  = DirectX::SimpleMath::Vector4(1.0f, 0.55f, 0.15f, 1.0f);
			defaultSlot.endColor    = DirectX::SimpleMath::Vector4(0.95f, 0.25f, 0.05f, 0.0f);
			m_emitters.push_back(defaultSlot);

			m_selectedSlotIndex = 0;
			m_previewCueFilter  = "Default";
			m_studioSoloMode    = ParticleStudioSoloMode::CueFilter;
			SaveAsset(newAssetPath);
			s_availableAssets = ListAvailableVFXAssets();
			SyncPreviewCueSelection();
			ClearPreviewPool();
			TriggerEditorPreviewBurst();
		}
		ImGui::SameLine();
		if (ImGui::Button("+ New Projectile VFX"))
		{
			const std::string rawStr(s_newAssetName);
			const std::string cleanName = (rawStr == "NewVFX")
				? std::string("NewProjectile")
				: sanitizeAssetName(s_newAssetName, "NewProjectile");
			const std::string newAssetPath = "Resources/Data/VFX/" + cleanName + ".json";
			m_assetPath = newAssetPath;
			m_emitters.clear();

			const std::string headCue   = cleanName + "Head";
			const std::string trailCue  = cleanName + "Trail";
			const std::string impactCue = cleanName + "Impact";

			ParticleEmitterSlot headCore;
			headCore.slotName         = cleanName + "Head_Core";
			headCore.triggerCue       = headCue;
			headCore.proceduralStyle  = ParticleProceduralStyle::SoftWisp;
			headCore.blendMode        = ParticleBlendMode::Additive;
			headCore.shape            = ParticleSpawnShape::Cone;
			headCore.orientationMode  = ParticleOrientationMode::BillboardCamera;
			headCore.burstCount       = 1;
			headCore.spreadCone       = 0.0f;
			headCore.spawnRadius      = 0.0f;
			headCore.speedMin         = 0.0f;
			headCore.speedMax         = 0.0f;
			headCore.gravity          = 0.0f;
			headCore.drag             = 0.0f;
			headCore.lifetimeMin      = 1.0f;
			headCore.lifetimeMax      = 1.0f;
			headCore.sizeStart        = 3.0f;
			headCore.sizeEnd          = 3.0f;
			headCore.fadeOutStart     = 0.95f;
			headCore.rotationSpeedDeg = 160.0f;
			headCore.startColor       = DirectX::SimpleMath::Vector4(0.55f, 0.90f, 1.0f, 1.0f);
			headCore.endColor         = DirectX::SimpleMath::Vector4(0.15f, 0.45f, 1.0f, 0.0f);
			headCore.shaderParams     = DirectX::SimpleMath::Vector4(3.6f, 2.2f, 0.25f, 2.0f);
			m_emitters.push_back(headCore);

			ParticleEmitterSlot headAura;
			headAura.slotName         = cleanName + "Head_Aura";
			headAura.triggerCue       = headCue;
			headAura.proceduralStyle  = ParticleProceduralStyle::ShockRing;
			headAura.blendMode        = ParticleBlendMode::Additive;
			headAura.shape            = ParticleSpawnShape::Cone;
			headAura.orientationMode  = ParticleOrientationMode::BillboardCamera;
			headAura.lockShapeRadius  = true;
			headAura.burstCount       = 1;
			headAura.spreadCone       = 0.0f;
			headAura.spawnRadius      = 0.0f;
			headAura.speedMin         = 0.0f;
			headAura.speedMax         = 0.0f;
			headAura.gravity          = 0.0f;
			headAura.drag             = 0.0f;
			headAura.lifetimeMin      = 1.0f;
			headAura.lifetimeMax      = 1.0f;
			headAura.sizeStart        = 3.5f;
			headAura.sizeEnd          = 3.5f;
			headAura.fadeOutStart     = 0.95f;
			headAura.rotationSpeedDeg = -200.0f;
			headAura.startColor       = DirectX::SimpleMath::Vector4(0.25f, 0.72f, 1.0f, 0.90f);
			headAura.endColor         = DirectX::SimpleMath::Vector4(0.10f, 0.35f, 0.95f, 0.0f);
			headAura.shaderParams     = DirectX::SimpleMath::Vector4(3.0f, 2.4f, 0.20f, 3.0f);
			m_emitters.push_back(headAura);

			ParticleEmitterSlot trailSlot;
			trailSlot.slotName              = cleanName + "Trail_Wisp";
			trailSlot.triggerCue            = trailCue;
			trailSlot.proceduralStyle       = ParticleProceduralStyle::SoftWisp;
			trailSlot.blendMode             = ParticleBlendMode::Additive;
			trailSlot.shape                 = ParticleSpawnShape::Sphere;
			trailSlot.orientationMode       = ParticleOrientationMode::BillboardCamera;
			trailSlot.burstCount            = 4;
			trailSlot.spreadCone            = 0.55f;
			trailSlot.spawnRadius           = 0.75f;
			trailSlot.speedMin              = 2.0f;
			trailSlot.speedMax              = 6.5f;
			trailSlot.gravity               = 0.0f;
			trailSlot.drag                  = 1.8f;
			trailSlot.lifetimeMin           = 0.20f;
			trailSlot.lifetimeMax           = 0.38f;
			trailSlot.sizeStart             = 2.0f;
			trailSlot.sizeEnd               = 0.35f;
			trailSlot.scaleInPortion        = 0.05f;
			trailSlot.fadeOutStart          = 0.42f;
			trailSlot.randomInitialRotation = true;
			trailSlot.rotationSpeedDeg      = 75.0f;
			trailSlot.startColor            = DirectX::SimpleMath::Vector4(0.45f, 0.88f, 1.0f, 0.95f);
			trailSlot.useMidColor           = true;
			trailSlot.midColor              = DirectX::SimpleMath::Vector4(0.20f, 0.55f, 1.0f, 0.85f);
			trailSlot.endColor              = DirectX::SimpleMath::Vector4(0.08f, 0.20f, 0.65f, 0.0f);
			trailSlot.shaderParams          = DirectX::SimpleMath::Vector4(3.2f, 2.2f, 0.65f, 2.0f);
			m_emitters.push_back(trailSlot);

			ParticleEmitterSlot impactRing;
			impactRing.slotName        = cleanName + "Impact_Ring";
			impactRing.triggerCue      = impactCue;
			impactRing.proceduralStyle = ParticleProceduralStyle::ShockRing;
			impactRing.blendMode       = ParticleBlendMode::Additive;
			impactRing.shape           = ParticleSpawnShape::Cone;
			impactRing.orientationMode = ParticleOrientationMode::BillboardCamera;
			impactRing.burstCount      = 1;
			impactRing.spreadCone      = 0.0f;
			impactRing.spawnRadius     = 0.0f;
			impactRing.speedMin        = 0.0f;
			impactRing.speedMax        = 0.0f;
			impactRing.gravity         = 0.0f;
			impactRing.drag            = 0.0f;
			impactRing.lifetimeMin     = 0.38f;
			impactRing.lifetimeMax     = 0.38f;
			impactRing.sizeStart       = 2.2f;
			impactRing.sizeEnd         = 12.5f;
			impactRing.scaleInPortion  = 0.05f;
			impactRing.fadeOutStart    = 0.45f;
			impactRing.startColor      = DirectX::SimpleMath::Vector4(0.55f, 0.92f, 1.0f, 1.0f);
			impactRing.useMidColor     = true;
			impactRing.midColor        = DirectX::SimpleMath::Vector4(0.20f, 0.60f, 1.0f, 0.85f);
			impactRing.endColor        = DirectX::SimpleMath::Vector4(0.08f, 0.25f, 0.85f, 0.0f);
			impactRing.shaderParams    = DirectX::SimpleMath::Vector4(3.4f, 2.2f, 0.16f, 3.0f);
			m_emitters.push_back(impactRing);

			ParticleEmitterSlot impactSparks;
			impactSparks.slotName        = cleanName + "Impact_Sparks";
			impactSparks.triggerCue      = impactCue;
			impactSparks.proceduralStyle = ParticleProceduralStyle::StreakSpark;
			impactSparks.blendMode       = ParticleBlendMode::Additive;
			impactSparks.shape           = ParticleSpawnShape::Sphere;
			impactSparks.orientationMode = ParticleOrientationMode::VelocityStretched;
			impactSparks.burstCount      = 24;
			impactSparks.spreadCone      = 1.0f;
			impactSparks.spawnRadius     = 0.75f;
			impactSparks.speedMin        = 10.0f;
			impactSparks.speedMax        = 26.0f;
			impactSparks.gravity         = 18.0f;
			impactSparks.drag            = 2.0f;
			impactSparks.stretchFactor   = 0.05f;
			impactSparks.lifetimeMin     = 0.26f;
			impactSparks.lifetimeMax     = 0.56f;
			impactSparks.sizeStart       = 0.85f;
			impactSparks.sizeEnd         = 0.14f;
			impactSparks.scaleInPortion  = 0.04f;
			impactSparks.fadeOutStart    = 0.42f;
			impactSparks.startColor      = DirectX::SimpleMath::Vector4(0.65f, 0.95f, 1.0f, 1.0f);
			impactSparks.useMidColor     = true;
			impactSparks.midColor        = DirectX::SimpleMath::Vector4(0.25f, 0.65f, 1.0f, 0.90f);
			impactSparks.endColor        = DirectX::SimpleMath::Vector4(0.10f, 0.25f, 0.80f, 0.0f);
			impactSparks.shaderParams    = DirectX::SimpleMath::Vector4(3.5f, 1.8f, 0.50f, 1.0f);
			m_emitters.push_back(impactSparks);

			m_selectedSlotIndex    = 0;
			m_previewProjHeadCue   = headCue;
			m_previewProjTrailCue  = trailCue;
			m_previewProjImpactCue = impactCue;
			m_studioSoloMode       = ParticleStudioSoloMode::ProjectileSim;
			SaveAsset(newAssetPath);
			s_availableAssets = ListAvailableVFXAssets();
			ClearPreviewPool();
			TriggerEditorPreviewBurst();
		}

		ImGui::TextDisabled("Procedural Templates:");
		if (ImGui::SmallButton("Magic Circle")) { ApplyStagedMagicCirclePreset(); m_previewCueFilter = "CastSigil"; SyncPreviewCueSelection(); TriggerEditorPreviewBurst(); }
		ImGui::SameLine();
		if (ImGui::SmallButton("Hex Shield")) { ApplyHexShieldPreset(); m_previewCueFilter = "OnBlock"; SyncPreviewCueSelection(); TriggerEditorPreviewBurst(); }
		ImGui::SameLine();
		if (ImGui::SmallButton("Meteor VFX")) { ApplyMeteorVFXPreset(); m_previewCueFilter = "MeteorTrail"; SyncPreviewCueSelection(); TriggerEditorPreviewBurst(); }
	}

	void ParticleComponent::DuplicateEmitterSlot(size_t index)
	{
		if (index >= m_emitters.size()) return;
		ParticleEmitterSlot copy = m_emitters[index];
		copy.slotName += "_Copy";
		m_emitters.insert(m_emitters.begin() + static_cast<ptrdiff_t>(index + 1), copy);
		m_selectedSlotIndex = static_cast<int>(index + 1);
		ClearPreviewPool();
		TriggerEditorPreviewBurst();
	}

	void ParticleComponent::DeleteEmitterSlot(size_t index)
	{
		if (index >= m_emitters.size()) return;
		m_emitters.erase(m_emitters.begin() + static_cast<ptrdiff_t>(index));
		if (m_emitters.empty())
		{
			m_selectedSlotIndex = -1;
		}
		else if (m_selectedSlotIndex >= static_cast<int>(m_emitters.size()))
		{
			m_selectedSlotIndex = static_cast<int>(m_emitters.size()) - 1;
		}
		else if (m_selectedSlotIndex > static_cast<int>(index))
		{
			--m_selectedSlotIndex;
		}
		ClearPreviewPool();
		TriggerEditorPreviewBurst();
	}

	bool ParticleComponent::DrawSingleEmitterSlotInspectorUI(GameContext& gameContext, size_t i)
	{
		if (i >= m_emitters.size()) return true;
		auto& slot = m_emitters[i];
		ImGui::PushID(static_cast<int>(i));

		char nameBuf[64];
		strncpy_s(nameBuf, slot.slotName.c_str(), sizeof(nameBuf) - 1);
		if (ImGui::InputText("Slot Name", nameBuf, sizeof(nameBuf)))
		{
			slot.slotName = nameBuf;
		}

		char cueBuf[64];
		strncpy_s(cueBuf, slot.triggerCue.c_str(), sizeof(cueBuf) - 1);
		if (ImGui::InputText("Trigger Cue", cueBuf, sizeof(cueBuf)))
		{
			slot.triggerCue = cueBuf;
		}
		if (ImGui::SmallButton("OnDamage")) slot.triggerCue = "OnDamage";
		ImGui::SameLine();
		if (ImGui::SmallButton("OnBlock")) slot.triggerCue = "OnBlock";
		ImGui::SameLine();
		if (ImGui::SmallButton("OnParry")) slot.triggerCue = "OnParry";
		ImGui::SameLine();
		if (ImGui::SmallButton("CastSigil")) slot.triggerCue = "CastSigil";
		ImGui::SameLine();
		if (ImGui::SmallButton("MeteorTrail")) slot.triggerCue = "MeteorTrail";
		ImGui::SameLine();
		if (ImGui::SmallButton("MeteorImpact")) slot.triggerCue = "MeteorImpact";

		ImGui::Checkbox("Enabled", &slot.enabled);
		ImGui::SameLine();
		ImGui::Checkbox("Looping", &slot.looping);
		ImGui::DragFloat("Start Delay", &slot.startDelay, 0.02f, 0.0f, 5.0f, "%.2fs");
		if (slot.looping)
		{
			ImGui::DragFloat("Rate Over Time", &slot.rateOverTime, 0.5f, 0.0f, 200.0f, "%.1f /s");
		}

		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "Rendering & Orientation");
		char shaderBuf[64];
		strncpy_s(shaderBuf, slot.shaderName.c_str(), sizeof(shaderBuf) - 1);
		if (ImGui::InputText("Pixel Shader (.cso)", shaderBuf, sizeof(shaderBuf)))
		{
			slot.shaderName = shaderBuf;
		}
		ImGui::SameLine();
		if (ImGui::Button("Browse##Shader"))
		{
			HWND windowHandle = gameContext.deviceResources.GetWindow();
			std::wstring file = HEIN::EditorUtils::OpenFileDialog(
				L"Shader Files\0*.cso;*.hlsl\0All Files\0*.*\0", windowHandle);
			if (!file.empty())
			{
				std::wstring rel = HEIN::EditorUtils::MakeRelativePath(file);
				std::string relStr = StringUtils::ToString(rel);
				std::replace(relStr.begin(), relStr.end(), '\\', '/');
				size_t lastSlash = relStr.find_last_of("/\\");
				slot.shaderName = (lastSlash != std::string::npos) ? relStr.substr(lastSlash + 1) : relStr;
			}
		}

		int styleIdx = static_cast<int>(slot.proceduralStyle);
		const char* styleNames[] = {
			"Eroded Droplet (Blood / Mud / Debris)",
			"Streak Spark (Sparks / Clash / Lightning)",
			"Soft Wisp (Fire / Souls / Embers)",
			"Shock Ring (Parry / Magic Circle Ring)",
			"Sharp Quad (Geometric)",
			"Textured Sprite (Custom RGBA)",
			"Diamond Shape",
			"Octagon (8-Sided Shockwave / Seal)",
			"4-Point Parry Star / Hit Spark",
			"Expanding Cross / Plus Sign",
			"Hexagon (6-Sided Magic Barrier / Tile)",
			"Triangle (3-Sided Rune / Sigil)"
		};
		if (ImGui::Combo("Procedural Style", &styleIdx, styleNames, IM_ARRAYSIZE(styleNames)))
		{
			slot.proceduralStyle = static_cast<ParticleProceduralStyle>(styleIdx);
		}

		if (slot.proceduralStyle == ParticleProceduralStyle::TexturedSprite)
		{
			ImGui::TextColored(ImVec4(0.35f, 0.9f, 1.0f, 1.0f), "Sprite Texture File (.png / .dds / .jpg):");
			char texBuf[256];
			strncpy_s(texBuf, slot.customTexturePath.c_str(), sizeof(texBuf) - 1);
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 145.0f);
			if (ImGui::InputText("##CustomSpriteTex", texBuf, sizeof(texBuf)))
			{
				slot.customTexturePath = texBuf;
				std::replace(slot.customTexturePath.begin(), slot.customTexturePath.end(), '\\', '/');
				if (ID3D11Device* device = gameContext.deviceResources.GetD3DDevice())
				{
					if (!slot.customTexturePath.empty()) ResolveTextureSRV(device, slot.customTexturePath);
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse##SpriteTex"))
			{
				HWND windowHandle = gameContext.deviceResources.GetWindow();
				std::wstring file = HEIN::EditorUtils::OpenFileDialog(
					L"Texture Files\0*.png;*.dds;*.jpg;*.jpeg;*.bmp;*.tga\0All Files\0*.*\0", windowHandle);
				if (!file.empty())
				{
					std::wstring rel = HEIN::EditorUtils::MakeRelativePath(file);
					std::string relStr = StringUtils::ToString(rel);
					std::replace(relStr.begin(), relStr.end(), '\\', '/');
					slot.customTexturePath = relStr;
					if (ID3D11Device* device = gameContext.deviceResources.GetD3DDevice())
					{
						ResolveTextureSRV(device, slot.customTexturePath);
					}
				}
			}
			if (!slot.customTexturePath.empty())
			{
				ImGui::SameLine();
				if (ImGui::Button("Clear##SpriteTex")) slot.customTexturePath.clear();
				if (ID3D11Device* device = gameContext.deviceResources.GetD3DDevice())
				{
					if (ID3D11ShaderResourceView* srv = ResolveTextureSRV(device, slot.customTexturePath))
					{
						ImGui::SameLine();
						ImGui::Image(reinterpret_cast<ImTextureID>(srv), ImVec2(20.0f, 20.0f));
					}
				}
			}

			ImGui::Separator();
			ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "Image VFX Techniques (Reveal / UV / Flipbook)");

			int revealIdx = static_cast<int>(slot.imageRevealMode);
			const char* revealNames[] = {
				"None (Full Image)",
				"Clockwise Sweep (0->360)",
				"Anti-Clockwise Sweep (360->0)",
				"Symmetric Dual-Arc Sweep",
				"Radial Iris (Center-Out)",
				"Radial Contract (Edge-In)",
				"Linear Wipe (Left->Right)",
				"Linear Wipe (Bottom->Top)",
				"Noise Dissolve"
			};
			if (ImGui::Combo("Reveal Technique", &revealIdx, revealNames, IM_ARRAYSIZE(revealNames)))
			{
				slot.imageRevealMode = static_cast<ParticleImageRevealMode>(revealIdx);
			}

			int alphaIdx = static_cast<int>(slot.imageAlphaMode);
			const char* alphaNames[] = {
				"Texture RGBA Alpha",
				"Brightness / Luminance (Black BG)"
			};
			if (ImGui::Combo("Alpha Source", &alphaIdx, alphaNames, IM_ARRAYSIZE(alphaNames)))
			{
				slot.imageAlphaMode = static_cast<ParticleImageAlphaMode>(alphaIdx);
			}

			if (slot.imageRevealMode != ParticleImageRevealMode::None)
			{
				ImGui::Checkbox("Reverse / Erase Wipe", &slot.imageReverseWipe);
				ImGui::SliderFloat("Reveal Start Age", &slot.imageRevealStart, 0.0f, 0.98f, "%.2f");
				if (ImGui::SliderFloat("Reveal End Age", &slot.imageRevealEnd, 0.01f, 1.0f, "%.2f"))
				{
					if (slot.imageRevealEnd < slot.imageRevealStart + 0.01f)
					{
						slot.imageRevealEnd = (std::min)(1.0f, slot.imageRevealStart + 0.01f);
					}
				}
				ImGui::SliderFloat("Reveal Softness", &slot.imageRevealSoftness, 0.005f, 0.35f, "%.3f");
				if (slot.imageRevealMode == ParticleImageRevealMode::Clockwise ||
					slot.imageRevealMode == ParticleImageRevealMode::AntiClockwise ||
					slot.imageRevealMode == ParticleImageRevealMode::DualArcSymmetry)
				{
					ImGui::DragFloat("Start Angle (deg)", &slot.imageRevealAngleDeg, 2.0f, -360.0f, 360.0f, "%.0f deg");
				}
			}

			ImGui::SliderFloat("End Noise Dissolve", &slot.imageDissolveStrength, 0.0f, 1.5f, "%.2f");
			ImGui::SliderFloat("Noise UV Distort", &slot.imageUVDistort, 0.0f, 0.35f, "%.3f");
			ImGui::DragFloat2("UV Scale / Tile", &slot.imageUVScale.x, 0.05f, 0.1f, 16.0f, "%.2f");
			ImGui::DragFloat2("UV Scroll Speed", &slot.imageUVScroll.x, 0.05f, -10.0f, 10.0f, "%.2f");

			int flipGrid[2] = { slot.imageFlipbookCols, slot.imageFlipbookRows };
			if (ImGui::DragInt2("Flipbook Grid (Cols x Rows)", flipGrid, 0.1f, 1, 16))
			{
				slot.imageFlipbookCols = (std::max)(1, flipGrid[0]);
				slot.imageFlipbookRows = (std::max)(1, flipGrid[1]);
			}
			if (slot.imageFlipbookCols * slot.imageFlipbookRows > 1)
			{
				ImGui::DragFloat("Flipbook Cycles", &slot.imageFlipbookCycles, 0.05f, 0.1f, 16.0f, "%.2f");
			}
		}
		else if (ImGui::TreeNode("Optional: Custom Noise Texture Override"))
		{
			char texBuf[256];
			strncpy_s(texBuf, slot.customTexturePath.c_str(), sizeof(texBuf) - 1);
			if (ImGui::InputText("Noise Texture", texBuf, sizeof(texBuf)))
			{
				slot.customTexturePath = texBuf;
				std::replace(slot.customTexturePath.begin(), slot.customTexturePath.end(), '\\', '/');
				if (ID3D11Device* device = gameContext.deviceResources.GetD3DDevice())
				{
					if (!slot.customTexturePath.empty()) ResolveTextureSRV(device, slot.customTexturePath);
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse##CustomNoiseTex"))
			{
				HWND windowHandle = gameContext.deviceResources.GetWindow();
				std::wstring file = HEIN::EditorUtils::OpenFileDialog(
					L"Texture Files\0*.png;*.dds;*.jpg;*.jpeg;*.bmp;*.tga\0All Files\0*.*\0", windowHandle);
				if (!file.empty())
				{
					std::wstring rel = HEIN::EditorUtils::MakeRelativePath(file);
					std::string relStr = StringUtils::ToString(rel);
					std::replace(relStr.begin(), relStr.end(), '\\', '/');
					slot.customTexturePath = relStr;
					if (ID3D11Device* device = gameContext.deviceResources.GetD3DDevice())
					{
						ResolveTextureSRV(device, slot.customTexturePath);
					}
				}
			}
			if (!slot.customTexturePath.empty())
			{
				ImGui::SameLine();
				if (ImGui::Button("Clear##CustomNoiseTex")) slot.customTexturePath.clear();
			}
			ImGui::TreePop();
		}

		int blendIdx = static_cast<int>(slot.blendMode);
		const char* blendNames[] = { "AlphaBlend (Eroded / Debris)", "Additive (Sparks / Glow / Runes)" };
		if (ImGui::Combo("Blend Mode", &blendIdx, blendNames, 2))
		{
			slot.blendMode = static_cast<ParticleBlendMode>(blendIdx);
		}

		int orientIdx = static_cast<int>(slot.orientationMode);
		const char* orientNames[] = {
			"Billboard Camera",
			"Velocity Stretched",
			"World Flat XZ (Ground Circle)",
			"Emitter Forward Plane (Shield / Sigil)"
		};
		if (ImGui::Combo("Orientation Mode", &orientIdx, orientNames, 4))
		{
			slot.orientationMode = static_cast<ParticleOrientationMode>(orientIdx);
		}
		ImGui::Checkbox("Attach To Owner", &slot.attachToOwner);
		ImGui::DragFloat3("Local Rotation (deg)", &slot.localRotationDeg.x, 1.0f, -180.0f, 180.0f, "%.1f deg");

		ImGui::Checkbox("Lock Shape Radius (Steady Rune / Hex)", &slot.lockShapeRadius);
		ImGui::DragFloat("Spin Speed (deg/s)", &slot.rotationSpeedDeg, 2.0f, -720.0f, 720.0f, "%.0f deg/s");
		ImGui::Checkbox("Random Initial Roll", &slot.randomInitialRotation);

		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "Emission & Shape");
		int shapeIdx = static_cast<int>(slot.shape);
		const char* shapeNames[] = {
			"Cone (Directional)",
			"Sphere (3D Burst)",
			"Hemisphere (Upward)",
			"Point (Flash / Ring)",
			"Circle Ring (Perimeter)",
			"Hex Lattice (Honeycomb Combine)"
		};
		if (ImGui::Combo("Emission Shape", &shapeIdx, shapeNames, IM_ARRAYSIZE(shapeNames)))
		{
			slot.shape = static_cast<ParticleSpawnShape>(shapeIdx);
		}

		ImGui::DragInt("Burst Count", &slot.burstCount, 1, 1, 128);
		ImGui::DragFloat("Spread Cone", &slot.spreadCone, 0.05f, 0.0f, 3.14f, "%.2f rad");
		ImGui::DragFloat("Spawn Radius / Scatter", &slot.spawnRadius, 0.05f, 0.0f, 10.0f, "%.2f m");
		ImGui::DragFloat3("Local Offset", &slot.localOffset.x, 0.05f);

		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "Kinematics (Evaluated on GPU)");
		ImGui::DragFloatRange2("Speed Min / Max", &slot.speedMin, &slot.speedMax, 0.5f, 0.0f, 150.0f, "Min: %.1f", "Max: %.1f");
		ImGui::DragFloatRange2("Lifetime Min / Max", &slot.lifetimeMin, &slot.lifetimeMax, 0.02f, 0.02f, 10.0f, "Min: %.2fs", "Max: %.2fs");
		ImGui::DragFloat("Air Drag (k)", &slot.drag, 0.1f, 0.0f, 30.0f, "%.1f");
		ImGui::DragFloat("Gravity Accel", &slot.gravity, 0.5f, -50.0f, 150.0f, "%.1f m/s2");
		ImGui::DragFloat("Velocity Stretch", &slot.stretchFactor, 0.005f, 0.0f, 0.5f, "%.3f");
		ImGui::DragFloat("Radial Velocity", &slot.radialVelocity, 0.25f, -50.0f, 50.0f, "%.2f m/s");
		ImGui::DragFloat("Vortex Orbit Speed", &slot.vortexOrbitSpeed, 0.1f, -20.0f, 20.0f, "%.2f rad/s");
		ImGui::SliderFloat("Wind Field Influence", &slot.windInfluence, 0.0f, 3.0f, "%.2f");

		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "Over Lifetime & Shader Parameters");
		ImGui::SliderFloat("Scale-In Portion", &slot.scaleInPortion, 0.0f, 0.90f, "%.2f");
		ImGui::SliderFloat("Fade-Out Start", &slot.fadeOutStart, 0.0f, 0.98f, "%.2f");
		ImGui::DragFloat("Size Start", &slot.sizeStart, 0.02f, 0.01f, 15.0f, "%.2f");
		ImGui::DragFloat("Size End", &slot.sizeEnd, 0.02f, 0.0f, 15.0f, "%.2f");
		ImGui::ColorEdit4("Start Color", &slot.startColor.x, ImGuiColorEditFlags_Float);
		ImGui::Checkbox("Use Mid Color (3-Stop Gradient)", &slot.useMidColor);
		if (slot.useMidColor)
		{
			ImGui::ColorEdit4("Mid Color", &slot.midColor.x, ImGuiColorEditFlags_Float);
		}
		ImGui::ColorEdit4("End Color", &slot.endColor.x, ImGuiColorEditFlags_Float);
		ImGui::DragFloat("Emissive Intensity", &slot.shaderParams.x, 0.1f, 0.1f, 10.0f, "%.1f");
		if (slot.proceduralStyle == ParticleProceduralStyle::TexturedSprite)
		{
			ImGui::DragFloat("Noise Scale (Distort / Dissolve)", &slot.shaderParams.y, 0.05f, 0.1f, 10.0f, "%.2f");
			ImGui::TextColored(ImVec4(0.4f, 0.85f, 0.4f, 1.0f), "Sprite Modulation: Start/Mid/End Color modulates texture RGBA");
		}
		else if (slot.proceduralStyle == ParticleProceduralStyle::Square ||
			slot.proceduralStyle == ParticleProceduralStyle::ShockRing ||
			slot.proceduralStyle == ParticleProceduralStyle::Diamond ||
			slot.proceduralStyle == ParticleProceduralStyle::FourPointStar ||
			slot.proceduralStyle == ParticleProceduralStyle::Octagon ||
			slot.proceduralStyle == ParticleProceduralStyle::Cross ||
			slot.proceduralStyle == ParticleProceduralStyle::Hexagon ||
			slot.proceduralStyle == ParticleProceduralStyle::Triangle)
		{
			ImGui::DragFloat("Noise Scale", &slot.shaderParams.y, 0.05f, 0.1f, 10.0f, "%.2f");
			ImGui::SliderFloat("Shape Fill (0=Hollow, 1=Solid)", &slot.shaderParams.z, 0.0f, 1.0f, "%.2f");
		}
		else
		{
			ImGui::DragFloat("Noise Scale", &slot.shaderParams.y, 0.05f, 0.1f, 10.0f, "%.2f");
			ImGui::DragFloat("Erosion / Ring Sharpness", &slot.shaderParams.z, 0.05f, 0.0f, 5.0f, "%.2f");
		}

		if (ImGui::Button("Test Emit (Scene)"))
		{
			DirectX::SimpleMath::Vector3 origin = DirectX::SimpleMath::Vector3::Zero;
			if (m_owner)
			{
				if (auto* transform = m_owner->GetComponent<TransformComponent>())
				{
					origin = transform->GetWorldMatrix().Translation();
				}
			}
			origin.y += m_impactHeightOffset;
			EmitSlot(i, origin, DirectX::SimpleMath::Vector3::UnitZ, 1.0f);
		}
		ImGui::SameLine();
		if (ImGui::Button("Duplicate"))
		{
			DuplicateEmitterSlot(i);
			ImGui::PopID();
			return false;
		}
		ImGui::SameLine();
		if (ImGui::Button("Delete Slot"))
		{
			DeleteEmitterSlot(i);
			ImGui::PopID();
			return false;
		}

		ImGui::PopID();
		return true;
	}
#endif

	void ParticleComponent::OnInspectorGUI(GameContext& gameContext)
	{
#if HEIN_WITH_EDITOR
		ImGui::PushID(this);

		ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f), "Unified Modular Particle & Trail System");
		ImGui::Separator();

		DrawVFXAssetToolbarUI(gameContext);
		ImGui::Separator();

		ImGui::DragFloat("Impact Height Offset", &m_impactHeightOffset, 0.1f, -20.0f, 50.0f, "%.2f m");
		ImGui::Text("Active Billboard Particles: %zu / %zu", m_gameplayPool.activeCount, kMaxParticles);

		// - Module A: GPU Billboard Emitters Section
		if (ImGui::CollapsingHeader("GPU Billboard Emitters", ImGuiTreeNodeFlags_DefaultOpen))
		{
			if (ImGui::Button("+ Add Emitter Slot"))
			{
				ParticleEmitterSlot newSlot;
				newSlot.slotName = "Emitter_" + std::to_string(m_emitters.size() + 1);
				m_emitters.push_back(newSlot);
			}

			for (size_t i = 0; i < m_emitters.size(); ++i)
			{
				std::string headerName = m_emitters[i].slotName + " [" + m_emitters[i].triggerCue + "]###Slot_" + std::to_string(i);
				if (ImGui::TreeNode(headerName.c_str()))
				{
					bool kept = DrawSingleEmitterSlotInspectorUI(gameContext, i);
					ImGui::TreePop();
					if (!kept) break;
				}
			}
		}

		// - Module B: Ribbon / Weapon Trail Section
		if (ImGui::CollapsingHeader("Ribbon / Weapon Trail Module", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Enable Ribbon Trail", &m_trail.enabled);
			if (m_trail.enabled)
			{
				ImGui::Checkbox("Always Emit (Editor Preview)", &m_alwaysEmitPreview);
				if (AssetPickerWidget::DrawAssetSlot("Trail VFX Asset", m_assetPath, AssetType::VFX, gameContext))
				{
					if (!m_assetPath.empty())
					{
						LoadAsset(m_assetPath);
					}
				}

				if (ImGui::Checkbox("Use Custom Offsets Override", &m_trail.hasCustomOffsets))
				{
					if (!m_trail.hasCustomOffsets)
					{
						AutoFitOffsetsFromWeapon();
					}
				}
				ImGui::SameLine();
				if (ImGui::Button("Auto-Calibrate Offsets from Weapon Collider"))
				{
					m_trail.hasCustomOffsets = false;
					AutoFitOffsetsFromWeapon();
				}

				if (ImGui::DragFloat3("Base Span Offset", &m_trail.baseOffset.x, 0.05f) ||
					ImGui::DragFloat3("Tip Span Offset", &m_trail.tipOffset.x, 0.05f))
				{
					m_trail.hasCustomOffsets = true;
				}
				ImGui::Checkbox("Show Blade Line in Scene View", &m_trail.showDebugBladeLine);
				ImGui::Checkbox("Enable Phase 2 Intensity Boost", &m_trail.enablePhase2Boost);

				int trailBlendIdx = static_cast<int>(m_trail.blendMode);
				const char* trailBlendNames[] = { "AlphaBlend (Black Flame)", "Additive (Holy / Cold / Bloodflame)" };
				if (ImGui::Combo("Trail Blend Mode", &trailBlendIdx, trailBlendNames, 2))
				{
					m_trail.blendMode = static_cast<ParticleBlendMode>(trailBlendIdx);
				}

				char trailShaderBuf[64];
				strncpy_s(trailShaderBuf, m_trail.shaderName.c_str(), sizeof(trailShaderBuf) - 1);
				if (ImGui::InputText("Trail Pixel Shader", trailShaderBuf, sizeof(trailShaderBuf)))
				{
					m_trail.shaderName = trailShaderBuf;
				}
				ImGui::SameLine();
				if (ImGui::Button("Browse##TrailShader"))
				{
					HWND windowHandle = gameContext.deviceResources.GetWindow();
					std::wstring file = HEIN::EditorUtils::OpenFileDialog(
						L"Shader Files\0*.cso;*.hlsl\0All Files\0*.*\0", windowHandle);
					if (!file.empty())
					{
						std::wstring rel = HEIN::EditorUtils::MakeRelativePath(file);
						std::string relStr = StringUtils::ToString(rel);
						std::replace(relStr.begin(), relStr.end(), '\\', '/');
						size_t lastSlash = relStr.find_last_of("/\\");
						m_trail.shaderName = (lastSlash != std::string::npos) ? relStr.substr(lastSlash + 1) : relStr;
					}
				}

				ImGui::DragFloat("Trail Lifetime", &m_trail.lifetime, 0.01f, 0.05f, 1.5f, "%.2f s");
				ImGui::SliderInt("Spline Subdivisions", &m_trail.subdivisions, 1, kMaxTrailSubdivs);
				ImGui::DragFloat("Min Vertex Distance", &m_trail.minVertexDistance, 0.02f, 0.02f, 1.0f, "%.2f m");

				ImGui::ColorEdit4("Core Glow Color", &m_trail.coreColor.x, ImGuiColorEditFlags_Float);
				ImGui::ColorEdit4("Edge Dissolve Color", &m_trail.edgeColor.x, ImGuiColorEditFlags_Float);
				ImGui::DragFloat("Emissive Multiplier", &m_trail.emissiveIntensity, 0.1f, 0.5f, 10.0f, "%.1f");
				ImGui::DragFloat("Tip Falloff Power", &m_trail.tipFalloffPower, 0.05f, 0.5f, 5.0f, "%.2f");
				ImGui::DragFloat("Noise Scale", &m_trail.noiseScale, 0.1f, 0.2f, 10.0f, "%.1f");
				ImGui::DragFloat("Noise Scroll Speed", &m_trail.noiseScrollSpeed, 0.1f, 0.0f, 15.0f, "%.1f");
				ImGui::DragFloat("Erosion Strength", &m_trail.erosionStrength, 0.02f, 0.0f, 1.0f, "%.2f");
				ImGui::DragFloat("Leading Edge Sharpness", &m_trail.leadingEdgeSharpness, 0.2f, 1.0f, 20.0f, "%.1f");
			}
		}

		ImGui::Separator();
		if (ImGui::Button("Trigger Cue: OnDamage"))
		{
			DirectX::SimpleMath::Vector3 pos = (m_owner && m_owner->GetComponent<TransformComponent>()) ? m_owner->GetComponent<TransformComponent>()->GetWorldMatrix().Translation() : DirectX::SimpleMath::Vector3::Zero;
			pos.y += m_impactHeightOffset;
			EmitCue("OnDamage", pos, DirectX::SimpleMath::Vector3::UnitY, 1.0f);
		}
		ImGui::SameLine();
		if (ImGui::Button("Trigger Cue: OnBlock"))
		{
			DirectX::SimpleMath::Vector3 pos = (m_owner && m_owner->GetComponent<TransformComponent>()) ? m_owner->GetComponent<TransformComponent>()->GetWorldMatrix().Translation() : DirectX::SimpleMath::Vector3::Zero;
			pos.y += m_impactHeightOffset;
			EmitCue("OnBlock", pos, DirectX::SimpleMath::Vector3::UnitY, 1.0f);
		}
		ImGui::SameLine();
		if (ImGui::Button("Trigger Cue: OnParry"))
		{
			DirectX::SimpleMath::Vector3 pos = (m_owner && m_owner->GetComponent<TransformComponent>()) ? m_owner->GetComponent<TransformComponent>()->GetWorldMatrix().Translation() : DirectX::SimpleMath::Vector3::Zero;
			pos.y += m_impactHeightOffset;
			EmitCue("OnParry", pos, DirectX::SimpleMath::Vector3::UnitY, 1.0f);
		}

		ImGui::PopID();
#else
		(void)gameContext;
#endif
	}

#if HEIN_WITH_EDITOR
	void ParticleComponent::QueuePreviewSlotEmission(size_t slotIndex, const DirectX::SimpleMath::Vector3& baseDir)
	{
		if (slotIndex >= m_emitters.size() || !m_emitters[slotIndex].enabled) return;

		const auto& slot = m_emitters[slotIndex];
		const bool anchoredToGround =
			(slot.orientationMode == ParticleOrientationMode::WorldFlatXZ ||
			 slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane ||
			 slot.attachToOwner);
		const DirectX::SimpleMath::Vector3 studioOrigin = anchoredToGround
			? DirectX::SimpleMath::Vector3(0.0f, 0.0f, 0.0f)
			: DirectX::SimpleMath::Vector3(0.0f, 2.0f, 0.0f);
		const DirectX::SimpleMath::Vector3 emitDir = (slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane)
			? DirectX::SimpleMath::Vector3::UnitZ
			: baseDir;

		if (slot.startDelay <= 0.001f)
		{
			SpawnSlotIntoPool(m_previewPool, slotIndex, studioOrigin, emitDir, m_previewIntensity);
		}
		else
		{
			PendingSlotEmission pending;
			pending.slotIndex           = slotIndex;
			pending.remainingDelay      = slot.startDelay;
			pending.worldPos            = studioOrigin;
			pending.dir                 = emitDir;
			pending.followOwnerActor    = false;
			pending.intensityMultiplier = m_previewIntensity;
			m_pendingPreviewEmissions.push_back(pending);
		}
	}

	void ParticleComponent::ClearPreviewPool()
	{
		m_previewPool.Reset();
		m_previewAdHocPool.Reset();
		m_previewTrail.Clear();
		m_pendingPreviewEmissions.clear();
	}

	void ParticleComponent::AutoDetectProjectilePreviewCues()
	{
		std::vector<std::string> uniqueCues;
		for (const auto& slot : m_emitters)
		{
			if (!slot.triggerCue.empty() &&
				std::find(uniqueCues.begin(), uniqueCues.end(), slot.triggerCue) == uniqueCues.end())
			{
				uniqueCues.push_back(slot.triggerCue);
			}
		}

		auto containsInsensitive = [](const std::string& haystack, const char* needle) -> bool
		{
			const size_t nLen = std::strlen(needle);
			if (nLen == 0 || haystack.size() < nLen) return false;
			return std::search(
				haystack.begin(), haystack.end(),
				needle, needle + nLen,
				[](char a, char b)
				{
					return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
				}
			) != haystack.end();
		};

		auto startsWithInsensitive = [](const std::string& haystack, const std::string& prefix) -> bool
		{
			if (prefix.empty() || haystack.size() < prefix.size()) return false;
			for (size_t i = 0; i < prefix.size(); ++i)
			{
				if (std::tolower(static_cast<unsigned char>(haystack[i])) != std::tolower(static_cast<unsigned char>(prefix[i])))
				{
					return false;
				}
			}
			return true;
		};

		auto hasCue = [&](const std::string& cue) -> bool
		{
			return !cue.empty() && std::find(uniqueCues.begin(), uniqueCues.end(), cue) != uniqueCues.end();
		};

		if (!hasCue(m_previewProjHeadCue))
		{
			m_previewProjHeadCue.clear();
			for (const auto& cue : uniqueCues)
			{
				if (containsInsensitive(cue, "head"))
				{
					m_previewProjHeadCue = cue;
					break;
				}
			}
		}

		// Derive prefix from selected head cue (e.g. "ArcaneBoltHead" -> "ArcaneBolt") to pair matching Trail/Impact cues
		std::string cuePrefix;
		if (!m_previewProjHeadCue.empty())
		{
			const char* headStr = "head";
			auto it = std::search(
				m_previewProjHeadCue.begin(), m_previewProjHeadCue.end(),
				headStr, headStr + 4,
				[](char a, char b)
				{
					return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
				}
			);
			if (it != m_previewProjHeadCue.end())
			{
				cuePrefix.assign(m_previewProjHeadCue.begin(), it);
			}
		}

		if (!hasCue(m_previewProjTrailCue))
		{
			m_previewProjTrailCue.clear();
			if (!cuePrefix.empty())
			{
				for (const auto& cue : uniqueCues)
				{
					if (startsWithInsensitive(cue, cuePrefix) &&
						(containsInsensitive(cue, "trail") || containsInsensitive(cue, "flight")))
					{
						m_previewProjTrailCue = cue;
						break;
					}
				}
			}
			if (m_previewProjTrailCue.empty())
			{
				for (const auto& cue : uniqueCues)
				{
					if (containsInsensitive(cue, "trail") || containsInsensitive(cue, "flight"))
					{
						m_previewProjTrailCue = cue;
						break;
					}
				}
			}
		}

		if (!hasCue(m_previewProjImpactCue))
		{
			m_previewProjImpactCue.clear();
			if (!cuePrefix.empty())
			{
				for (const auto& cue : uniqueCues)
				{
					if (startsWithInsensitive(cue, cuePrefix) &&
						(containsInsensitive(cue, "impact") || containsInsensitive(cue, "explosion")))
					{
						m_previewProjImpactCue = cue;
						break;
					}
				}
			}
			if (m_previewProjImpactCue.empty())
			{
				for (const auto& cue : uniqueCues)
				{
					if (containsInsensitive(cue, "impact") || containsInsensitive(cue, "explosion") || containsInsensitive(cue, "ondamage"))
					{
						m_previewProjImpactCue = cue;
						break;
					}
				}
			}
		}
	}

	void ParticleComponent::SpawnPreviewCue(
		const std::string& cueName,
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector3& dir,
		float intensityMultiplier)
	{
		if (cueName.empty()) return;
		const float scaledIntensity = intensityMultiplier * m_previewIntensity;
		for (size_t i = 0; i < m_emitters.size(); ++i)
		{
			const auto& slot = m_emitters[i];
			if (!slot.enabled || slot.triggerCue != cueName) continue;
			if (slot.startDelay <= 0.001f)
			{
				SpawnSlotIntoPool(m_previewPool, i, worldPos, dir, scaledIntensity);
			}
			else
			{
				PendingSlotEmission pending;
				pending.slotIndex           = i;
				pending.remainingDelay      = slot.startDelay;
				pending.worldPos            = worldPos;
				pending.dir                 = dir;
				pending.followOwnerActor    = false;
				pending.intensityMultiplier = scaledIntensity;
				m_pendingPreviewEmissions.push_back(pending);
			}
		}
	}

	void ParticleComponent::ResetProjectilePreview()
	{
		m_previewAdHocPool.Reset();
		m_previewProjFlightAge       = 0.0f;
		m_previewProjTrailAccum      = 0.0f;
		m_previewProjOrbitAngle      = 0.0f;
		m_previewProjImpacted        = false;
		m_previewProjPostImpactTimer = 0.0f;

		const float speed = (std::max)(1.0f, m_previewProjSpeed);
		if (m_previewProjPath == ParticleStudioProjectilePath::StraightImpact)
		{
			const float halfDist = (std::max)(4.0f, m_previewProjFlightDist) * 0.5f;
			m_previewProjPos = DirectX::SimpleMath::Vector3(-halfDist, 2.0f, 0.0f);
			m_previewProjVel = DirectX::SimpleMath::Vector3(speed, 0.0f, 0.0f);
		}
		else
		{
			const float orbitR = (std::max)(1.5f, m_previewProjOrbitRadius);
			m_previewProjPos = DirectX::SimpleMath::Vector3(orbitR, 2.0f, 0.0f);
			m_previewProjVel = DirectX::SimpleMath::Vector3(0.0f, 0.0f, speed);
		}

		DirectX::SimpleMath::Vector3 trailDir = -m_previewProjVel;
		if (trailDir.LengthSquared() > 1e-4f) trailDir.Normalize();
		else trailDir = DirectX::SimpleMath::Vector3::UnitY;
		SpawnPreviewCue(m_previewProjTrailCue, m_previewProjPos, trailDir, std::clamp(m_previewProjRadius * 0.45f, 0.7f, 2.0f));
	}

	void ParticleComponent::SyncPreviewCueSelection()
	{
		std::vector<std::string> uniqueCues;
		for (const auto& slot : m_emitters)
		{
			if (!slot.triggerCue.empty() &&
				std::find(uniqueCues.begin(), uniqueCues.end(), slot.triggerCue) == uniqueCues.end())
			{
				uniqueCues.push_back(slot.triggerCue);
			}
		}

		if (uniqueCues.size() > 1)
		{
			if (std::find(uniqueCues.begin(), uniqueCues.end(), m_previewCueFilter) == uniqueCues.end())
			{
				m_previewCueFilter = uniqueCues.front();
			}
			if (m_studioSoloMode == ParticleStudioSoloMode::Auto)
			{
				m_studioSoloMode = ParticleStudioSoloMode::CueFilter;
			}
		}
		else if (uniqueCues.size() == 1)
		{
			m_previewCueFilter = uniqueCues.front();
		}

		AutoDetectProjectilePreviewCues();
		ClearPreviewPool();
	}

	void ParticleComponent::TriggerEditorPreviewBurst()
	{
		DirectX::SimpleMath::Vector3 studioDir(0.0f, 0.45f, 1.0f);
		studioDir.Normalize();
		m_pendingPreviewEmissions.clear();

		if (m_studioSoloMode == ParticleStudioSoloMode::SelectedSlot)
		{
			if (m_selectedSlotIndex >= 0 && m_selectedSlotIndex < static_cast<int>(m_emitters.size()))
			{
				QueuePreviewSlotEmission(static_cast<size_t>(m_selectedSlotIndex), studioDir);
			}
		}
		else if (m_studioSoloMode == ParticleStudioSoloMode::CueFilter)
		{
			for (size_t i = 0; i < m_emitters.size(); ++i)
			{
				if (m_emitters[i].enabled && m_emitters[i].triggerCue == m_previewCueFilter)
				{
					QueuePreviewSlotEmission(i, studioDir);
				}
			}
		}
		else if (m_studioSoloMode == ParticleStudioSoloMode::RibbonTrail)
		{
			m_previewSlashPhase = 0.0f;
		}
		else if (m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim)
		{
			AutoDetectProjectilePreviewCues();
			ResetProjectilePreview();
		}
		else
		{
			for (size_t i = 0; i < m_emitters.size(); ++i)
			{
				if (m_emitters[i].enabled)
				{
					QueuePreviewSlotEmission(i, studioDir);
				}
			}
			m_previewSlashPhase = 0.0f;
		}
	}

	void ParticleComponent::UpdateEditorPreview(float unscaledDeltaTime)
	{
		if (m_previewPaused) return;

		float dt = unscaledDeltaTime * m_previewTimeScale;
		m_previewPool.simTime += dt;

		ProcessPendingEmissions(m_pendingPreviewEmissions, m_previewPool, dt);

		if (m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim)
		{
			const float trailInterval = (std::max)(0.008f, m_previewProjTrailInterval);
			const float trailScale = std::clamp(m_previewProjRadius * 0.45f, 0.7f, 2.0f);

			if (m_previewProjPath == ParticleStudioProjectilePath::CircularOrbit)
			{
				const float orbitR = (std::max)(1.5f, m_previewProjOrbitRadius);
				const float speed  = (std::max)(1.0f, m_previewProjSpeed);
				const float omega  = speed / orbitR;
				m_previewProjOrbitAngle += omega * dt;
				m_previewProjFlightAge  += dt;
				m_previewProjTrailAccum += dt;

				const float c = std::cos(m_previewProjOrbitAngle);
				const float s = std::sin(m_previewProjOrbitAngle);
				m_previewProjPos = DirectX::SimpleMath::Vector3(c * orbitR, 2.0f, s * orbitR);
				m_previewProjVel = DirectX::SimpleMath::Vector3(-s * speed, 0.0f, c * speed);

				while (m_previewProjTrailAccum >= trailInterval)
				{
					m_previewProjTrailAccum -= trailInterval;
					DirectX::SimpleMath::Vector3 trailDir = -m_previewProjVel;
					if (trailDir.LengthSquared() > 1e-4f) trailDir.Normalize();
					else trailDir = DirectX::SimpleMath::Vector3::UnitY;
					SpawnPreviewCue(m_previewProjTrailCue, m_previewProjPos, trailDir, trailScale);
				}
			}
			else
			{
				if (!m_previewProjImpacted)
				{
					m_previewProjFlightAge  += dt;
					m_previewProjTrailAccum += dt;
					if (std::abs(m_previewProjGravity) > 1e-4f)
					{
						m_previewProjVel.y -= 9.8f * m_previewProjGravity * dt;
					}
					m_previewProjPos += m_previewProjVel * dt;

					while (m_previewProjTrailAccum >= trailInterval)
					{
						m_previewProjTrailAccum -= trailInterval;
						DirectX::SimpleMath::Vector3 trailDir = -m_previewProjVel;
						if (trailDir.LengthSquared() > 1e-4f) trailDir.Normalize();
						else trailDir = DirectX::SimpleMath::Vector3::UnitY;
						SpawnPreviewCue(m_previewProjTrailCue, m_previewProjPos, trailDir, trailScale);
					}

					const float flightDist = (std::max)(4.0f, m_previewProjFlightDist);
					const float flightDur  = flightDist / (std::max)(1.0f, m_previewProjSpeed);
					if (m_previewProjFlightAge >= flightDur)
					{
						m_previewProjImpacted        = true;
						m_previewProjPostImpactTimer = 0.0f;
						SpawnPreviewCue(m_previewProjImpactCue, m_previewProjPos, DirectX::SimpleMath::Vector3::UnitY, 1.25f);
					}
				}
				else if (m_previewAutoLoop)
				{
					m_previewProjPostImpactTimer += dt;
					if (m_previewProjPostImpactTimer >= m_previewLoopInterval)
					{
						ResetProjectilePreview();
					}
				}
			}
			UpdatePoolActiveCounts(m_previewPool);
			return;
		}

		// - Update Active Preview Billboard Particle Counts & High-Water Mark
		UpdatePoolActiveCounts(m_previewPool);

		// - Auto-looping burst timer
		if (m_previewAutoLoop)
		{
			m_previewLoopTimer += dt;
			if (m_previewLoopTimer >= m_previewLoopInterval)
			{
				m_previewLoopTimer = 0.0f;
				TriggerEditorPreviewBurst();
			}
		}

		// - Update Preview Ribbon Trail (Simulate dynamic 3D slash arc at studio origin)
		if (m_trail.enabled)
		{
			m_previewTrail.elapsedTime += dt;

			if (dt > 0.0f && m_previewTrail.count > 0)
			{
				for (size_t i = 0; i < m_previewTrail.count; ++i)
				{
					m_previewTrail.GetKnot(i).age += dt;
				}

				while (m_previewTrail.count > 0 && m_previewTrail.GetKnot(m_previewTrail.count - 1).age >= m_trail.lifetime)
				{
					--m_previewTrail.count;
				}
			}

			m_previewSlashPhase += dt * 4.5f;
			float angle = m_previewSlashPhase;

			float bladeRadius = 2.4f;
			DirectX::SimpleMath::Vector3 center(0.0f, 2.0f, 0.0f);
			DirectX::SimpleMath::Vector3 basePos = center + DirectX::SimpleMath::Vector3(std::cos(angle) * 0.4f, std::sin(angle * 1.5f) * 0.2f, std::sin(angle) * 0.4f);
			DirectX::SimpleMath::Vector3 tipPos  = center + DirectX::SimpleMath::Vector3(std::cos(angle) * bladeRadius, std::sin(angle * 1.5f) * 0.8f, std::sin(angle) * bladeRadius);

			m_previewTrail.PushKnot(basePos, tipPos);
		}
	}

	void ParticleComponent::RenderEditorPreviewPass(
		GameContext& gameContext,
		const DirectX::SimpleMath::Matrix& previewView,
		const DirectX::SimpleMath::Matrix& previewProj)
	{
		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!device || !context) return;

		UpdateEditorPreview(gameContext.timer.GetElapsedSeconds() > 0.0 ? static_cast<float>(gameContext.timer.GetElapsedSeconds()) : 0.016f);

		if (m_previewShowRefMesh && gameContext.debugRenderer)
		{
			gameContext.debugRenderer->Begin(previewView, previewProj);
			DirectX::BoundingSphere refBody(DirectX::SimpleMath::Vector3(0.0f, 1.4f, 0.0f), 1.0f);
			gameContext.debugRenderer->DrawSphere(refBody, DirectX::XMVectorSet(0.25f, 0.65f, 0.85f, 0.55f));
			gameContext.debugRenderer->DrawRing(
				DirectX::SimpleMath::Vector3(0.0f, 0.05f, 0.0f),
				DirectX::SimpleMath::Vector3(3.0f, 0.0f, 0.0f),
				DirectX::SimpleMath::Vector3(0.0f, 0.0f, 3.0f),
				DirectX::XMVectorSet(0.35f, 0.75f, 0.90f, 0.45f)
			);
			gameContext.debugRenderer->End();
		}

		if (m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim && gameContext.debugRenderer)
		{
			gameContext.debugRenderer->Begin(previewView, previewProj);
			if (m_previewProjPath == ParticleStudioProjectilePath::StraightImpact)
			{
				const float halfDist = (std::max)(4.0f, m_previewProjFlightDist) * 0.5f;
				const DirectX::SimpleMath::Vector3 targetCenter(halfDist, 2.0f, 0.0f);
				gameContext.debugRenderer->DrawRing(
					targetCenter,
					DirectX::SimpleMath::Vector3(0.0f, 1.5f, 0.0f),
					DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.5f),
					DirectX::XMVectorSet(1.0f, 0.55f, 0.25f, 0.45f)
				);
			}
			else
			{
				const float orbitR = (std::max)(1.5f, m_previewProjOrbitRadius);
				gameContext.debugRenderer->DrawRing(
					DirectX::SimpleMath::Vector3(0.0f, 2.0f, 0.0f),
					DirectX::SimpleMath::Vector3(orbitR, 0.0f, 0.0f),
					DirectX::SimpleMath::Vector3(0.0f, 0.0f, orbitR),
					DirectX::XMVectorSet(0.30f, 0.75f, 1.0f, 0.28f)
				);
			}
			gameContext.debugRenderer->End();
		}

		// - Draw Billboard Emitters
		if (m_studioSoloMode != ParticleStudioSoloMode::RibbonTrail)
		{
			int soloSlot = (m_studioSoloMode == ParticleStudioSoloMode::SelectedSlot) ? m_selectedSlotIndex : -1;
			DrawParticlePool(device, context, gameContext.commonStates, m_previewPool, previewView, previewProj, soloSlot);
		}

		// - Draw Live-Tracked Projectile Head in Studio ProjectileSim Mode
		if (m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim && !m_previewProjImpacted && !m_previewProjHeadCue.empty())
		{
			size_t headSeedCount = 0;
			std::vector<size_t> activeHeadSlots;
			m_previewAdHocPool.simTime = m_previewPool.simTime;

			DirectX::SimpleMath::Vector3 baseDir = m_previewProjVel;
			if (baseDir.LengthSquared() > 1e-5f) baseDir.Normalize();
			else baseDir = DirectX::SimpleMath::Vector3::UnitZ;

			DirectX::SimpleMath::Vector3 anchorRight, anchorUp;
			ComputeOrthonormalBasis(baseDir, anchorRight, anchorUp);

			const float age = std::fmod((std::max)(0.0f, m_previewProjFlightAge), 50.0f);
			const float sizeScale = (std::max)(0.5f, m_previewProjRadius * 0.5f) * m_previewIntensity;

			for (size_t slotIdx = 0; slotIdx < m_emitters.size(); ++slotIdx)
			{
				auto& slot = m_emitters[slotIdx];
				if (!slot.enabled || slot.triggerCue != m_previewProjHeadCue) continue;
				if (headSeedCount >= kMaxParticles) break;

				DirectX::SimpleMath::Vector3 emitFwd = baseDir;
				ComputeRotatedPlaneBasis(
					slot.orientationMode,
					baseDir,
					anchorRight,
					anchorUp,
					baseDir,
					slot.localRotationDeg,
					slot.runtimeRight,
					slot.runtimeUp,
					emitFwd
				);

				GPUParticleSeed seed;
				seed.spawnPos      = m_previewProjPos - m_previewProjVel * age;
				seed.spawnTime     = m_previewAdHocPool.simTime - age;
				seed.initialVel    = m_previewProjVel;
				seed.lifetime      = 60.0f;
				seed.startColor    = slot.startColor;
				seed.endColor      = slot.endColor;
				seed.startSize     = slot.sizeStart * sizeScale;
				seed.endSize       = slot.sizeEnd * sizeScale;
				seed.drag          = 0.0f;
				seed.gravityScale  = 0.0f;
				seed.stretchFactor = slot.stretchFactor;
				seed.randomSeed    = 0.0f;
				seed.slotIndex     = static_cast<uint32_t>(slotIdx);
				seed.spinSpeed     = DirectX::XMConvertToRadians(slot.rotationSpeedDeg);

				m_previewAdHocPool.cpuSeeds[headSeedCount++] = seed;
				activeHeadSlots.push_back(slotIdx);
			}

			if (headSeedCount > 0)
			{
				m_previewAdHocPool.highWaterCount = headSeedCount;
				m_previewAdHocPool.activeCount    = headSeedCount;
				m_previewAdHocPool.gpuDirty       = true;
				m_previewAdHocPool.slotActiveCounts.assign(GetTotalSlotCount(), 0);
				for (size_t slotIdx : activeHeadSlots)
				{
					if (slotIdx < m_previewAdHocPool.slotActiveCounts.size())
					{
						m_previewAdHocPool.slotActiveCounts[slotIdx] = 1;
					}
					DrawParticlePool(device, context, gameContext.commonStates, m_previewAdHocPool, previewView, previewProj, static_cast<int>(slotIdx));
				}
			}
		}

		// - Draw Ribbon Trail
		if (m_trail.enabled && (m_studioSoloMode == ParticleStudioSoloMode::RibbonTrail || m_studioSoloMode == ParticleStudioSoloMode::Auto))
		{
			DrawTrailBuffer(device, context, gameContext.commonStates, m_previewTrail, previewView, previewProj, m_trail.enablePhase2Boost);
		}
	}

	void ParticleComponent::ResetPreviewCamera()
	{
		m_previewCamYaw    = 0.45f;
		m_previewCamPitch  = 0.30f;
		m_previewCamDist   = 24.0f;
		m_previewCamTarget = DirectX::SimpleMath::Vector3(0.0f, 2.0f, 0.0f);
	}

	void ParticleComponent::DrawParticleViewportOverlayUI(GameContext& /*gameContext*/, const ImVec2& contentPos, const ImVec2& contentSize)
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();

		// - Top Banner Strip
		float bannerH = 26.0f;
		dl->AddRectFilled(contentPos, ImVec2(contentPos.x + contentSize.x, contentPos.y + bannerH), IM_COL32(16, 20, 26, 220));
		dl->AddText(ImVec2(contentPos.x + 10.0f, contentPos.y + 5.0f), IM_COL32(100, 215, 255, 255), "[ Particle Studio Viewport ]");

		// - Interactive Camera Orbit & Pan on Viewport Drag
		ImGui::SetCursorScreenPos(contentPos);
		ImGui::InvisibleButton("ParticleViewportCanvas", contentSize);
		bool isHovered = ImGui::IsItemHovered();
		bool isActive  = ImGui::IsItemActive();

		if (isActive && ImGui::IsMouseDragging(ImGuiMouseButton_Right))
		{
			ImVec2 delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Right);
			ImGui::ResetMouseDragDelta(ImGuiMouseButton_Right);
			m_previewCamYaw   += delta.x * 0.008f;
			m_previewCamPitch  = std::clamp(m_previewCamPitch + delta.y * 0.008f, -1.45f, 1.45f);
		}
		if (isActive && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
		{
			ImVec2 delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Middle);
			ImGui::ResetMouseDragDelta(ImGuiMouseButton_Middle);
			m_previewCamTarget.y += delta.y * 0.02f;
		}
		if (isHovered)
		{
			float wheel = ImGui::GetIO().MouseWheel;
			if (std::abs(wheel) > 0.01f)
			{
				m_previewCamDist = std::clamp(m_previewCamDist - wheel * 1.5f, 2.0f, 80.0f);
			}
		}

		// - Compact Playback Control Strip (Top Left)
		ImVec2 ctrlPos(contentPos.x + 10.0f, contentPos.y + bannerH + 8.0f);
		ImGui::SetCursorScreenPos(ctrlPos);
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.10f, 0.14f, 0.78f));
		if (ImGui::BeginChild("ParticleOverlayControls", ImVec2(320.0f, 118.0f), true, ImGuiWindowFlags_NoScrollbar))
		{
			if (ImGui::Button("Replay"))
			{
				m_previewLoopTimer = 0.0f;
				TriggerEditorPreviewBurst();
			}
			ImGui::SameLine();
			if (ImGui::Button(m_previewPaused ? "Play" : "Pause"))
			{
				m_previewPaused = !m_previewPaused;
			}
			ImGui::SameLine();
			ImGui::Checkbox("Loop", &m_previewAutoLoop);
			ImGui::SameLine();
			if (ImGui::SmallButton("Reset Cam"))
			{
				ResetPreviewCamera();
			}

			int soloModeIdx = static_cast<int>(m_studioSoloMode);
			const char* soloModeNames[] = { "Auto (All)", "Solo Selected", "Cue Filter", "Ribbon Trail", "Projectile" };
			if (ImGui::Combo("Mode", &soloModeIdx, soloModeNames, 5))
			{
				m_studioSoloMode = static_cast<ParticleStudioSoloMode>(soloModeIdx);
				ClearPreviewPool();
				m_previewLoopTimer = 0.0f;
				TriggerEditorPreviewBurst();
			}

			ImGui::SliderFloat("Speed", &m_previewTimeScale, 0.05f, 2.0f, "%.2fx");
			ImGui::SliderFloat("Interval", &m_previewLoopInterval, 0.2f, 4.0f, "%.2fs");
		}
		ImGui::EndChild();
		ImGui::PopStyleColor();

		// - Bottom Navigation Hint
		const char* hint = "RMB: Orbit | MMB: Pan Y | Wheel: Zoom | Active Preview: %zu";
		char hintBuf[128];
		snprintf(hintBuf, sizeof(hintBuf), hint, m_previewPool.activeCount);
		ImVec2 hintSize = ImGui::CalcTextSize(hintBuf);
		dl->AddText(ImVec2(contentPos.x + contentSize.x - hintSize.x - 12.0f, contentPos.y + contentSize.y - hintSize.y - 6.0f), IM_COL32(175, 175, 175, 210), hintBuf);
	}

	void ParticleComponent::DrawParticleStudioEditorUI(GameContext& gameContext)
	{
		ImGui::PushID(this);

		ImGui::TextColored(ImVec4(0.45f, 0.88f, 1.0f, 1.0f), "Particle VFX Studio");
		ImGui::Separator();

		if (ImGui::CollapsingHeader("VFX Asset & Presets", ImGuiTreeNodeFlags_DefaultOpen))
		{
			DrawVFXAssetToolbarUI(gameContext);
		}

		std::vector<std::string> uniqueCues;
		for (const auto& slot : m_emitters)
		{
			if (!slot.triggerCue.empty() &&
				std::find(uniqueCues.begin(), uniqueCues.end(), slot.triggerCue) == uniqueCues.end())
			{
				uniqueCues.push_back(slot.triggerCue);
			}
		}

		if (ImGui::CollapsingHeader("Studio Playback & Cues", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Grid", &m_previewShowGrid);
			ImGui::SameLine();
			ImGui::Checkbox("Ref Sphere (2m)", &m_previewShowRefMesh);
			ImGui::ColorEdit3("Studio BG", m_previewBgColor, ImGuiColorEditFlags_NoInputs);
			ImGui::Checkbox("Filter Layers to Active Cue", &m_studioFilterLayerList);

			ImGui::TextDisabled("Studio Mode:");
			struct ModeButtonEntry
			{
				const char* label;
				ParticleStudioSoloMode mode;
			};
			const ModeButtonEntry modeButtons[] = {
				{ "All", ParticleStudioSoloMode::Auto },
				{ "Layer", ParticleStudioSoloMode::SelectedSlot },
				{ "Cue", ParticleStudioSoloMode::CueFilter },
				{ "Ribbon", ParticleStudioSoloMode::RibbonTrail },
				{ "Projectile", ParticleStudioSoloMode::ProjectileSim }
			};
			for (size_t m = 0; m < std::size(modeButtons); ++m)
			{
				const bool isModeActive = (m_studioSoloMode == modeButtons[m].mode);
				if (isModeActive) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.62f, 0.88f, 1.0f));
				if (ImGui::SmallButton(modeButtons[m].label))
				{
					m_studioSoloMode   = modeButtons[m].mode;
					m_previewLoopTimer = 0.0f;
					ClearPreviewPool();
					TriggerEditorPreviewBurst();
				}
				if (isModeActive) ImGui::PopStyleColor();
				if (m + 1 < std::size(modeButtons)) ImGui::SameLine();
			}

			// Detect paired Projectile Bundles (e.g. ArcaneBoltHead/Trail/Impact, FireballHead/Trail/Impact)
			struct ProjectileBundle
			{
				std::string name;
				std::string headCue;
				std::string trailCue;
				std::string impactCue;
			};
			std::vector<ProjectileBundle> projBundles;
			auto findSuffixSplit = [](const std::string& cue, const char* suffix) -> std::string
			{
				const size_t sLen = std::strlen(suffix);
				if (cue.size() <= sLen) return {};
				const size_t offset = cue.size() - sLen;
				for (size_t i = 0; i < sLen; ++i)
				{
					if (std::tolower(static_cast<unsigned char>(cue[offset + i])) != std::tolower(static_cast<unsigned char>(suffix[i])))
					{
						return {};
					}
				}
				return cue.substr(0, offset);
			};
			auto findOrAddBundle = [&](const std::string& prefix) -> ProjectileBundle&
			{
				for (auto& b : projBundles)
				{
					if (b.name == prefix) return b;
				}
				projBundles.push_back({ prefix, "", "", "" });
				return projBundles.back();
			};
			for (const auto& cue : uniqueCues)
			{
				if (std::string p = findSuffixSplit(cue, "Head"); !p.empty())
				{
					findOrAddBundle(p).headCue = cue;
				}
				else if (std::string pt = findSuffixSplit(cue, "Trail"); !pt.empty())
				{
					findOrAddBundle(pt).trailCue = cue;
				}
				else if (std::string pf = findSuffixSplit(cue, "Flight"); !pf.empty())
				{
					findOrAddBundle(pf).trailCue = cue;
				}
				else if (std::string pi = findSuffixSplit(cue, "Impact"); !pi.empty())
				{
					findOrAddBundle(pi).impactCue = cue;
				}
			}

			std::vector<ProjectileBundle> validBundles;
			for (const auto& b : projBundles)
			{
				const int roleCount = (!b.headCue.empty() ? 1 : 0) + (!b.trailCue.empty() ? 1 : 0) + (!b.impactCue.empty() ? 1 : 0);
				if (roleCount >= 2)
				{
					validBundles.push_back(b);
				}
			}

			if (!validBundles.empty())
			{
				ImGui::TextDisabled("Projectile Bundles (Head + Trail + Impact):");
				for (size_t b = 0; b < validBundles.size(); ++b)
				{
					const auto& bundle = validBundles[b];
					const bool isSelectedBundle = (m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim &&
						m_previewProjHeadCue == bundle.headCue &&
						m_previewProjTrailCue == bundle.trailCue &&
						m_previewProjImpactCue == bundle.impactCue);
					if (isSelectedBundle) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.45f, 0.15f, 1.0f));
					std::string btnLabel = "[Proj] " + bundle.name;
					if (ImGui::SmallButton(btnLabel.c_str()))
					{
						m_previewProjHeadCue   = bundle.headCue;
						m_previewProjTrailCue  = bundle.trailCue;
						m_previewProjImpactCue = bundle.impactCue;
						m_studioSoloMode       = ParticleStudioSoloMode::ProjectileSim;
						ClearPreviewPool();
						ResetProjectilePreview();
					}
					if (isSelectedBundle) ImGui::PopStyleColor();
					if (b + 1 < validBundles.size() && (b % 3) != 2) ImGui::SameLine();
				}
			}

			if (!uniqueCues.empty())
			{
				ImGui::TextDisabled("Preview Cue:");
				for (size_t c = 0; c < uniqueCues.size(); ++c)
				{
					bool isSelectedCue = (m_studioSoloMode == ParticleStudioSoloMode::CueFilter && m_previewCueFilter == uniqueCues[c]);
					if (isSelectedCue) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.55f, 0.85f, 1.0f));
					if (ImGui::SmallButton(uniqueCues[c].c_str()))
					{
						m_previewCueFilter = uniqueCues[c];
						m_studioSoloMode   = ParticleStudioSoloMode::CueFilter;
						m_previewLoopTimer = 0.0f;
						ClearPreviewPool();
						TriggerEditorPreviewBurst();
					}
					if (isSelectedCue) ImGui::PopStyleColor();
					if (c + 1 < uniqueCues.size() && (c % 3) != 2) ImGui::SameLine();
				}
			}

			if (m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim)
			{
				ImGui::Separator();
				ImGui::TextColored(ImVec4(0.55f, 0.90f, 1.0f, 1.0f), "Projectile Preview Simulation");
				if (m_previewProjHeadCue.empty() && m_previewProjTrailCue.empty())
				{
					ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "No Head/Trail cues in current asset. Pick Fireball/Mage_SpellVFX or click '+ New Projectile VFX'.");
				}

				int pathIdx = static_cast<int>(m_previewProjPath);
				const char* pathNames[] = { "Straight + Impact", "Circular Orbit" };
				if (ImGui::Combo("Path", &pathIdx, pathNames, 2))
				{
					m_previewProjPath = static_cast<ParticleStudioProjectilePath>(pathIdx);
					ClearPreviewPool();
					ResetProjectilePreview();
				}

				auto editCueDropdown = [&](const char* label, std::string& targetCue)
				{
					const char* preview = targetCue.empty() ? "<None>" : targetCue.c_str();
					if (ImGui::BeginCombo(label, preview))
					{
						if (ImGui::Selectable("<None>", targetCue.empty()))
						{
							targetCue.clear();
						}
						for (const auto& cue : uniqueCues)
						{
							const bool isSel = (targetCue == cue);
							if (ImGui::Selectable(cue.c_str(), isSel))
							{
								targetCue = cue;
							}
							if (isSel) ImGui::SetItemDefaultFocus();
						}
						ImGui::EndCombo();
					}
				};

				editCueDropdown("Head Cue", m_previewProjHeadCue);
				editCueDropdown("Trail Cue", m_previewProjTrailCue);
				editCueDropdown("Impact Cue", m_previewProjImpactCue);

				ImGui::DragFloat("Proj Speed", &m_previewProjSpeed, 1.0f, 5.0f, 150.0f, "%.1f");
				if (m_previewProjPath == ParticleStudioProjectilePath::StraightImpact)
				{
					ImGui::DragFloat("Flight Distance", &m_previewProjFlightDist, 0.5f, 6.0f, 80.0f, "%.1f m");
					ImGui::DragFloat("Gravity Scale", &m_previewProjGravity, 0.05f, -2.0f, 5.0f, "%.2f");
				}
				else
				{
					ImGui::DragFloat("Orbit Radius", &m_previewProjOrbitRadius, 0.25f, 2.0f, 25.0f, "%.1f m");
					if (ImGui::SmallButton("Test Impact Burst"))
					{
						SpawnPreviewCue(m_previewProjImpactCue, m_previewProjPos, DirectX::SimpleMath::Vector3::UnitY, 1.25f);
					}
				}
				ImGui::DragFloat("Trail Interval", &m_previewProjTrailInterval, 0.005f, 0.01f, 0.25f, "%.3fs");
				ImGui::DragFloat("Proj Radius", &m_previewProjRadius, 0.1f, 0.4f, 10.0f, "%.1f");
			}

			static char s_newCueName[64] = "NewCue";
			ImGui::SetNextItemWidth(140.0f);
			ImGui::InputText("##NewCueName", s_newCueName, sizeof(s_newCueName));
			ImGui::SameLine();
			if (ImGui::SmallButton("+ New Cue"))
			{
				std::string cueName = s_newCueName;
				if (!cueName.empty())
				{
					ParticleEmitterSlot newSlot;
					newSlot.slotName   = cueName + "_Layer1";
					newSlot.triggerCue = cueName;
					m_emitters.push_back(newSlot);
					m_selectedSlotIndex = static_cast<int>(m_emitters.size() - 1);
					m_previewCueFilter  = cueName;
					m_studioSoloMode    = ParticleStudioSoloMode::CueFilter;
					m_previewLoopTimer  = 0.0f;
					ClearPreviewPool();
					TriggerEditorPreviewBurst();
				}
			}
		}

		const bool cueFilterActive = (m_studioFilterLayerList &&
			m_studioSoloMode == ParticleStudioSoloMode::CueFilter &&
			!m_previewCueFilter.empty());
		const bool projFilterActive = (m_studioFilterLayerList &&
			m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim &&
			(!m_previewProjHeadCue.empty() || !m_previewProjTrailCue.empty() || !m_previewProjImpactCue.empty()));

		auto isLayerVisible = [&](const ParticleEmitterSlot& slot) -> bool
		{
			if (cueFilterActive)
			{
				return slot.triggerCue == m_previewCueFilter;
			}
			if (projFilterActive)
			{
				return (!m_previewProjHeadCue.empty() && slot.triggerCue == m_previewProjHeadCue) ||
					(!m_previewProjTrailCue.empty() && slot.triggerCue == m_previewProjTrailCue) ||
					(!m_previewProjImpactCue.empty() && slot.triggerCue == m_previewProjImpactCue);
			}
			return true;
		};

		if ((cueFilterActive || projFilterActive) &&
			(m_selectedSlotIndex < 0 ||
			 m_selectedSlotIndex >= static_cast<int>(m_emitters.size()) ||
			 !isLayerVisible(m_emitters[m_selectedSlotIndex])))
		{
			m_selectedSlotIndex = -1;
			for (size_t i = 0; i < m_emitters.size(); ++i)
			{
				if (isLayerVisible(m_emitters[i]))
				{
					m_selectedSlotIndex = static_cast<int>(i);
					break;
				}
			}
		}

		size_t visibleLayerCount = 0;
		for (const auto& slot : m_emitters)
		{
			if (isLayerVisible(slot))
			{
				++visibleLayerCount;
			}
		}

		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.55f, 0.88f, 1.0f, 1.0f), "Emitter Layer Stack (%zu / %zu)", visibleLayerCount, m_emitters.size());
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Add Layer"))
		{
			ImGui::OpenPopup("AddStudioLayerPopup");
		}
		if (m_selectedSlotIndex >= 0 && m_selectedSlotIndex < static_cast<int>(m_emitters.size()))
		{
			ImGui::SameLine();
			if (ImGui::SmallButton("Delete Selected"))
			{
				DeleteEmitterSlot(static_cast<size_t>(m_selectedSlotIndex));
			}
		}

		if (ImGui::BeginPopup("AddStudioLayerPopup"))
		{
			static int s_targetRoleIdx = 1;
			static std::string s_customPopupCue;
			std::string chosenCue = m_previewCueFilter;
			if (m_studioSoloMode == ParticleStudioSoloMode::ProjectileSim)
			{
				const char* roleNames[] = { "Head Cue", "Trail Cue", "Impact Cue", "Existing Cue..." };
				ImGui::Combo("Target Role", &s_targetRoleIdx, roleNames, 4);
				if (s_targetRoleIdx == 0)
				{
					if (m_previewProjHeadCue.empty()) m_previewProjHeadCue = "NewHead";
					chosenCue = m_previewProjHeadCue;
				}
				else if (s_targetRoleIdx == 1)
				{
					if (m_previewProjTrailCue.empty()) m_previewProjTrailCue = "NewTrail";
					chosenCue = m_previewProjTrailCue;
				}
				else if (s_targetRoleIdx == 2)
				{
					if (m_previewProjImpactCue.empty()) m_previewProjImpactCue = "NewImpact";
					chosenCue = m_previewProjImpactCue;
				}
			}
			if (m_studioSoloMode != ParticleStudioSoloMode::ProjectileSim || s_targetRoleIdx == 3)
			{
				if (s_customPopupCue.empty() || std::find(uniqueCues.begin(), uniqueCues.end(), s_customPopupCue) == uniqueCues.end())
				{
					s_customPopupCue = !m_previewCueFilter.empty() ? m_previewCueFilter : (!uniqueCues.empty() ? uniqueCues.front() : std::string("Default"));
				}
				if (ImGui::BeginCombo("Target Cue", s_customPopupCue.c_str()))
				{
					for (const auto& cue : uniqueCues)
					{
						const bool isSel = (s_customPopupCue == cue);
						if (ImGui::Selectable(cue.c_str(), isSel))
						{
							s_customPopupCue = cue;
						}
						if (isSel) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
				chosenCue = s_customPopupCue;
			}
			if (chosenCue.empty())
			{
				chosenCue = "Default";
			}

			ImGui::TextDisabled("Target Cue: %s", chosenCue.c_str());
			ImGui::Separator();

			enum class StudioLayerTemplate
			{
				LightGlow,
				HeadCore,
				TrailWisp,
				StreakSparks,
				ShockRing,
				BlankDefault
			};

			auto addTemplatedLayer = [&](StudioLayerTemplate tmpl, const char* suffix)
			{
				ParticleEmitterSlot newSlot;
				newSlot.slotName   = chosenCue + "_" + suffix + "_" + std::to_string(m_emitters.size() + 1);
				newSlot.triggerCue = chosenCue;
				newSlot.blendMode  = ParticleBlendMode::Additive;

				switch (tmpl)
				{
				case StudioLayerTemplate::LightGlow:
					newSlot.proceduralStyle  = ParticleProceduralStyle::SoftWisp;
					newSlot.shape            = ParticleSpawnShape::Point;
					newSlot.orientationMode  = ParticleOrientationMode::BillboardCamera;
					newSlot.burstCount       = 1;
					newSlot.speedMin         = 0.0f;
					newSlot.speedMax         = 0.0f;
					newSlot.gravity          = 0.0f;
					newSlot.drag             = 0.0f;
					newSlot.lifetimeMin      = 0.85f;
					newSlot.lifetimeMax      = 0.85f;
					newSlot.sizeStart        = 4.2f;
					newSlot.sizeEnd          = 4.2f;
					newSlot.fadeOutStart     = 0.70f;
					newSlot.rotationSpeedDeg = 45.0f;
					newSlot.startColor       = DirectX::SimpleMath::Vector4(0.55f, 0.90f, 1.0f, 0.85f);
					newSlot.endColor         = DirectX::SimpleMath::Vector4(0.20f, 0.55f, 1.0f, 0.0f);
					newSlot.shaderParams     = DirectX::SimpleMath::Vector4(3.2f, 1.4f, 0.20f, 2.0f);
					break;
				case StudioLayerTemplate::HeadCore:
					newSlot.proceduralStyle  = ParticleProceduralStyle::FourPointStar;
					newSlot.shape            = ParticleSpawnShape::Point;
					newSlot.orientationMode  = ParticleOrientationMode::BillboardCamera;
					newSlot.lockShapeRadius  = true;
					newSlot.burstCount       = 1;
					newSlot.speedMin         = 0.0f;
					newSlot.speedMax         = 0.0f;
					newSlot.gravity          = 0.0f;
					newSlot.drag             = 0.0f;
					newSlot.lifetimeMin      = 1.0f;
					newSlot.lifetimeMax      = 1.0f;
					newSlot.sizeStart        = 2.8f;
					newSlot.sizeEnd          = 2.8f;
					newSlot.fadeOutStart     = 0.95f;
					newSlot.rotationSpeedDeg = 180.0f;
					newSlot.startColor       = DirectX::SimpleMath::Vector4(0.65f, 0.96f, 1.0f, 1.0f);
					newSlot.endColor         = DirectX::SimpleMath::Vector4(0.20f, 0.60f, 1.0f, 0.0f);
					newSlot.shaderParams     = DirectX::SimpleMath::Vector4(3.4f, 2.0f, 0.25f, 8.0f);
					break;
				case StudioLayerTemplate::TrailWisp:
					newSlot.proceduralStyle       = ParticleProceduralStyle::SoftWisp;
					newSlot.shape                 = ParticleSpawnShape::Sphere;
					newSlot.orientationMode       = ParticleOrientationMode::BillboardCamera;
					newSlot.burstCount            = 4;
					newSlot.spawnRadius           = 0.65f;
					newSlot.speedMin              = 2.0f;
					newSlot.speedMax              = 6.0f;
					newSlot.gravity               = 0.0f;
					newSlot.drag                  = 1.8f;
					newSlot.lifetimeMin           = 0.22f;
					newSlot.lifetimeMax           = 0.40f;
					newSlot.sizeStart             = 1.8f;
					newSlot.sizeEnd               = 0.35f;
					newSlot.fadeOutStart          = 0.45f;
					newSlot.randomInitialRotation = true;
					newSlot.startColor            = DirectX::SimpleMath::Vector4(0.45f, 0.88f, 1.0f, 0.95f);
					newSlot.endColor              = DirectX::SimpleMath::Vector4(0.12f, 0.35f, 0.95f, 0.0f);
					newSlot.shaderParams          = DirectX::SimpleMath::Vector4(3.2f, 2.2f, 0.60f, 2.0f);
					break;
				case StudioLayerTemplate::StreakSparks:
					newSlot.proceduralStyle = ParticleProceduralStyle::StreakSpark;
					newSlot.shape           = ParticleSpawnShape::Sphere;
					newSlot.orientationMode = ParticleOrientationMode::VelocityStretched;
					newSlot.burstCount      = 14;
					newSlot.spawnRadius     = 0.55f;
					newSlot.speedMin        = 8.0f;
					newSlot.speedMax        = 20.0f;
					newSlot.gravity         = 10.0f;
					newSlot.drag            = 1.8f;
					newSlot.stretchFactor   = 0.045f;
					newSlot.lifetimeMin     = 0.22f;
					newSlot.lifetimeMax     = 0.45f;
					newSlot.sizeStart       = 0.75f;
					newSlot.sizeEnd         = 0.12f;
					newSlot.fadeOutStart    = 0.45f;
					newSlot.startColor      = DirectX::SimpleMath::Vector4(0.75f, 0.96f, 1.0f, 1.0f);
					newSlot.endColor        = DirectX::SimpleMath::Vector4(0.20f, 0.55f, 1.0f, 0.0f);
					newSlot.shaderParams    = DirectX::SimpleMath::Vector4(3.5f, 1.8f, 0.50f, 1.0f);
					break;
				case StudioLayerTemplate::ShockRing:
					newSlot.proceduralStyle = ParticleProceduralStyle::ShockRing;
					newSlot.shape           = ParticleSpawnShape::Point;
					newSlot.orientationMode = ParticleOrientationMode::BillboardCamera;
					newSlot.burstCount      = 1;
					newSlot.speedMin        = 0.0f;
					newSlot.speedMax        = 0.0f;
					newSlot.gravity         = 0.0f;
					newSlot.drag            = 0.0f;
					newSlot.lifetimeMin     = 0.32f;
					newSlot.lifetimeMax     = 0.32f;
					newSlot.sizeStart       = 1.6f;
					newSlot.sizeEnd         = 8.5f;
					newSlot.fadeOutStart    = 0.45f;
					newSlot.startColor      = DirectX::SimpleMath::Vector4(0.55f, 0.92f, 1.0f, 1.0f);
					newSlot.endColor        = DirectX::SimpleMath::Vector4(0.15f, 0.45f, 1.0f, 0.0f);
					newSlot.shaderParams    = DirectX::SimpleMath::Vector4(3.2f, 2.2f, 0.16f, 3.0f);
					break;
				case StudioLayerTemplate::BlankDefault:
				default:
					break;
				}

				m_emitters.push_back(newSlot);
				m_selectedSlotIndex = static_cast<int>(m_emitters.size() - 1);
				ClearPreviewPool();
				TriggerEditorPreviewBurst();
				ImGui::CloseCurrentPopup();
			};

			if (ImGui::Selectable("+ Light / Soft Glow"))   addTemplatedLayer(StudioLayerTemplate::LightGlow, "Light");
			if (ImGui::Selectable("+ Head Core / Star"))    addTemplatedLayer(StudioLayerTemplate::HeadCore, "Head");
			if (ImGui::Selectable("+ Trail Wisp"))          addTemplatedLayer(StudioLayerTemplate::TrailWisp, "Trail");
			if (ImGui::Selectable("+ Velocity Sparks"))     addTemplatedLayer(StudioLayerTemplate::StreakSparks, "Sparks");
			if (ImGui::Selectable("+ Shock Ring"))          addTemplatedLayer(StudioLayerTemplate::ShockRing, "Ring");
			if (ImGui::Selectable("+ Blank Default Layer")) addTemplatedLayer(StudioLayerTemplate::BlankDefault, "Layer");

			ImGui::EndPopup();
		}

		float listHeight = std::min(190.0f, std::max(72.0f, static_cast<float>(visibleLayerCount) * 26.0f + 12.0f));
		if (ImGui::BeginChild("StudioLayerStack", ImVec2(0.0f, listHeight), true))
		{
			for (size_t i = 0; i < m_emitters.size(); ++i)
			{
				auto& slot = m_emitters[i];
				if (!isLayerVisible(slot))
				{
					continue;
				}
				ImGui::PushID(static_cast<int>(i));

				ImGui::Checkbox("##En", &slot.enabled);
				ImGui::SameLine();

				if (ImGui::SmallButton("^") && i > 0)
				{
					std::swap(m_emitters[i], m_emitters[i - 1]);
					m_selectedSlotIndex = static_cast<int>(i - 1);
					ImGui::PopID();
					break;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("v") && i + 1 < m_emitters.size())
				{
					std::swap(m_emitters[i], m_emitters[i + 1]);
					m_selectedSlotIndex = static_cast<int>(i + 1);
					ImGui::PopID();
					break;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Dup"))
				{
					DuplicateEmitterSlot(i);
					ImGui::PopID();
					break;
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("X"))
				{
					DeleteEmitterSlot(i);
					ImGui::PopID();
					break;
				}
				ImGui::SameLine();

				bool isSelected = (m_selectedSlotIndex == static_cast<int>(i));
				std::string label = slot.slotName + " [" + slot.triggerCue + "]";
				if (slot.startDelay > 0.001f)
				{
					char dBuf[32];
					snprintf(dBuf, sizeof(dBuf), " (+%.2fs)", slot.startDelay);
					label += dBuf;
				}
				if (ImGui::Selectable(label.c_str(), isSelected))
				{
					m_selectedSlotIndex = static_cast<int>(i);
				}

				ImGui::PopID();
			}
		}
		ImGui::EndChild();

		if (m_selectedSlotIndex >= 0 && m_selectedSlotIndex < static_cast<int>(m_emitters.size()))
		{
			ImGui::Separator();
			ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.45f, 1.0f), "Layer Modules: %s", m_emitters[m_selectedSlotIndex].slotName.c_str());
			DrawSingleEmitterSlotInspectorUI(gameContext, static_cast<size_t>(m_selectedSlotIndex));
		}

		ImGui::PopID();
	}
#endif
}
