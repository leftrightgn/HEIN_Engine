#include "pch.h"
#include "ParticleComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Components/TransformComponent.h"
#include "Components/SocketAttachmentComponent.h"
#include "Components/DamageDealerComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "Components/ColliderComponent/CapsuleColliderComponent.h"
#include "Message/Messenger.h"
#include "Framework/GameContext.h"
#include "Common/DeviceResources.h"
#include "Effect/ReadData.h"

#include <d3dcompiler.h>
#include <DirectXColors.h>
#include <DDSTextureLoader.h>
#include <WICTextureLoader.h>
#include <cmath>
#include <random>
#include <algorithm>
#include <fstream>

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
	static ID3D11Device*                                                                    s_cachedDevice = nullptr;

	static std::wstring ToWideString(const std::string& str)
	{
		return StringUtils::ToWString(str);
	}

	void ParticleComponent::EnsureSharedResources(ID3D11Device* device)
	{
		if (!device) return;

		if (s_cachedDevice != device)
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
				vsData = DX::ReadData(L"Resources/Shaders/Particle_VS.cso");
				psData = DX::ReadData(L"Resources/Shaders/Particle_PS.cso");
				loadedCso = !vsData.empty() && !psData.empty();
			}
			catch (...)
			{
				loadedCso = false;
			}

			if (!loadedCso)
			{
				try
				{
					vsData = DX::ReadData(L"Dual/Resources/Shaders/Particle_VS.cso");
					psData = DX::ReadData(L"Dual/Resources/Shaders/Particle_PS.cso");
					loadedCso = !vsData.empty() && !psData.empty();
				}
				catch (...)
				{
					loadedCso = false;
				}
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
				vsData = DX::ReadData(L"Resources/Shaders/WeaponTrail_VS.cso");
				psData = DX::ReadData(L"Resources/Shaders/WeaponTrail_PS.cso");
				loadedTrailCso = !vsData.empty() && !psData.empty();
			}
			catch (...)
			{
				loadedTrailCso = false;
			}

			if (!loadedTrailCso)
			{
				try
				{
					vsData = DX::ReadData(L"Dual/Resources/Shaders/WeaponTrail_VS.cso");
					psData = DX::ReadData(L"Dual/Resources/Shaders/WeaponTrail_PS.cso");
					loadedTrailCso = !vsData.empty() && !psData.empty();
				}
				catch (...)
				{
					loadedTrailCso = false;
				}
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

		// - Shared Procedural Noise Texture
		if (!s_sharedNoiseSRV)
		{
			if (FAILED(DirectX::CreateDDSTextureFromFile(device, L"Resources/Textures/waternoise.dds", nullptr, s_sharedNoiseSRV.ReleaseAndGetAddressOf())))
			{
				DirectX::CreateDDSTextureFromFile(device, L"Dual/Resources/Textures/waternoise.dds", nullptr, s_sharedNoiseSRV.ReleaseAndGetAddressOf());
			}

			if (!s_sharedNoiseSRV)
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
			L"Resources/Shaders/" + ToWideString(stem) + L".cso",
			L"Dual/Resources/Shaders/" + ToWideString(stem) + L".cso",
			ToWideString(shaderName)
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
			L"External/Engine/Shaders/" + ToWideString(stem) + L".hlsl",
			L"../External/Engine/Shaders/" + ToWideString(stem) + L".hlsl",
			ToWideString(shaderName)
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

		std::wstring wpath = ToWideString(customTexturePath);
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
		if (FAILED(DirectX::CreateDDSTextureFromFile(device, wpath.c_str(), nullptr, srv.GetAddressOf())))
		{
			if (FAILED(DirectX::CreateWICTextureFromFile(device, wpath.c_str(), nullptr, srv.GetAddressOf())))
			{
				std::wstring altPath = L"Dual/" + wpath;
				if (FAILED(DirectX::CreateDDSTextureFromFile(device, altPath.c_str(), nullptr, srv.GetAddressOf())))
				{
					DirectX::CreateWICTextureFromFile(device, altPath.c_str(), nullptr, srv.GetAddressOf());
				}
			}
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

		// - Fallback: Player actor if not an enemy weapon
		if (listenID == INVALID_ACTOR_ID && m_actorManager != nullptr && m_owner->GetActorType() != ActorType::Enemy)
		{
			if (Actor* player = m_actorManager->GetFirstActorByType(ActorType::Player))
			{
				listenID = player->GetID();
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
		ApplyDefaultCombatPreset();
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
		for (auto& s : m_gameplayPool.cpuSeeds)
		{
			s.lifetime  = 0.0f;
			s.spawnTime = -1000.0f;
		}
		m_gameplayPool.nextCursor     = 0;
		m_gameplayPool.activeCount    = 0;
		m_gameplayPool.highWaterCount = 0;
		m_gameplayPool.gpuDirty       = true;
		m_gameplayTrail.Clear();
		m_pendingGameplayEmissions.clear();

#if HEIN_WITH_EDITOR
		for (auto& s : m_previewPool.cpuSeeds)
		{
			s.lifetime  = 0.0f;
			s.spawnTime = -1000.0f;
		}
		m_previewPool.nextCursor     = 0;
		m_previewPool.activeCount    = 0;
		m_previewPool.highWaterCount = 0;
		m_previewPool.gpuDirty       = true;
		m_previewTrail.Clear();
		m_pendingPreviewEmissions.clear();
#endif
	}

	void ParticleComponent::OnMessageAccepted(Message::MessageID messageID)
	{
		if (messageID == Message::SET_WEAPON_ACTIVE)
		{
			if (!m_isTrailEmitting)
			{
				m_gameplayTrail.Clear();
			}
			m_isTrailEmitting = true;
		}
		else if (messageID == Message::SET_WEAPON_INACTIVE)
		{
			m_isTrailEmitting = false;
		}
		else if (messageID == Message::RESET_WEAPON_SWING)
		{
			m_gameplayTrail.Clear();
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

		outRight = upRef.Cross(fwd);
		if (outRight.LengthSquared() < 0.0001f)
		{
			outRight = DirectX::SimpleMath::Vector3::Right;
		}
		outRight.Normalize();

		outUp = fwd.Cross(outRight);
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

				DirectX::SimpleMath::Vector3 emitPos = entry.worldPos;
				DirectX::SimpleMath::Vector3 emitDir = entry.dir;
				if (entry.followOwnerActor && m_owner)
				{
					DirectX::SimpleMath::Vector3 resolvedDir = entry.dir;
					ResolveActorEmitTransform(m_owner, entry.localOffset, entry.followOwnerForward, emitPos, resolvedDir);
					if (entry.followOwnerForward)
					{
						emitDir = resolvedDir;
					}
				}

				SpawnSlotIntoPool(pool, entry.slotIndex, emitPos, emitDir, entry.intensityMultiplier, -1, entry.localRotationDeg);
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

				DirectX::SimpleMath::Vector3 worldPos = DirectX::SimpleMath::Vector3::Zero;
				DirectX::SimpleMath::Vector3 emitDir = DirectX::SimpleMath::Vector3::UnitY;
				if (auto* transform = m_owner->GetComponent<TransformComponent>())
				{
					const DirectX::SimpleMath::Matrix worldMat = transform->GetWorldMatrix();
					worldPos = worldMat.Translation();
					if (slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane)
					{
						emitDir = worldMat.Forward();
						emitDir.y = 0.0f;
						if (emitDir.LengthSquared() < 0.0001f) emitDir = DirectX::SimpleMath::Vector3::UnitZ;
					}
				}
				if (slot.orientationMode != ParticleOrientationMode::EmitterForwardPlane)
				{
					worldPos.y += m_impactHeightOffset;
				}

				SpawnSlotIntoPool(m_gameplayPool, i, worldPos, emitDir, 1.0f, toSpawn);
			}
		}
	}

	void ParticleComponent::LateUpdate(float deltaTime)
	{
		if (!m_owner || !m_owner->IsActive()) return;

		m_gameplayPool.simTime += deltaTime;

		// - Count Active Billboard Particles
		size_t activeCount = 0;
		for (size_t i = 0; i < kMaxParticles; ++i)
		{
			const auto& seed = m_gameplayPool.cpuSeeds[i];
			float age = m_gameplayPool.simTime - seed.spawnTime;
			if (seed.lifetime > 0.001f && age >= 0.0f && age < seed.lifetime)
			{
				++activeCount;
			}
		}
		m_gameplayPool.activeCount = activeCount;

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
		if (auto* dealer = m_owner->GetComponent<DamageDealerComponent>())
		{
			if (dealer->IsActive())
			{
				shouldEmit = true;
			}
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

	void ParticleComponent::SpawnSlotIntoPool(
		GPUParticlePool& pool,
		size_t slotIndex,
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector3& dir,
		float intensityMultiplier,
		int overrideCount,
		const DirectX::SimpleMath::Vector3& extraRotationDeg)
	{
		if (slotIndex >= m_emitters.size()) return;
		auto& slot = m_emitters[slotIndex];
		if (!slot.enabled) return;

		float clampedIntensity = std::clamp(intensityMultiplier, 0.35f, 3.0f);
		DirectX::SimpleMath::Vector3 baseDir = dir;
		if (baseDir.LengthSquared() < 0.0001f)
		{
			baseDir = DirectX::SimpleMath::Vector3::UnitY;
		}
		baseDir.Normalize();

		DirectX::SimpleMath::Vector3 anchorRight, anchorUp;
		ComputeOrthonormalBasis(baseDir, anchorRight, anchorUp);

		const bool isForwardPlane = (slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane);
		const DirectX::SimpleMath::Vector3 originWorld = isForwardPlane
			? (worldPos + anchorRight * slot.localOffset.x + anchorUp * slot.localOffset.y + baseDir * slot.localOffset.z)
			: (worldPos + slot.localOffset);

		const DirectX::SimpleMath::Vector3 totalRotDeg = slot.localRotationDeg + extraRotationDeg;
		DirectX::SimpleMath::Vector3 emitFwd = baseDir;
		ComputeRotatedPlaneBasis(
			slot.orientationMode,
			baseDir,
			anchorRight,
			anchorUp,
			baseDir,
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
				const float tilePitch = slot.sizeStart * 1.68f * sizeScale;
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
		DirectX::SimpleMath::Vector3 actorPos   = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 actorFwd   = DirectX::SimpleMath::Vector3::UnitZ;
		DirectX::SimpleMath::Vector3 actorRight = DirectX::SimpleMath::Vector3::Right;

		if (owner)
		{
			if (auto* transform = owner->GetComponent<TransformComponent>())
			{
				const DirectX::SimpleMath::Matrix worldMat = transform->GetWorldMatrix();
				actorPos = worldMat.Translation();
				actorFwd = worldMat.Forward();
				actorFwd.y = 0.0f;
				if (actorFwd.LengthSquared() > 0.0001f) actorFwd.Normalize();
				else actorFwd = DirectX::SimpleMath::Vector3::UnitZ;

				actorRight = DirectX::SimpleMath::Vector3::UnitY.Cross(actorFwd);
				if (actorRight.LengthSquared() > 0.0001f) actorRight.Normalize();
				else actorRight = DirectX::SimpleMath::Vector3::Right;
			}
		}

		outWorldPos = actorPos
			+ actorRight * localOffset.x
			+ DirectX::SimpleMath::Vector3(0.0f, localOffset.y, 0.0f)
			+ actorFwd * localOffset.z;
		outEmitDir = useActorForward ? actorFwd : DirectX::SimpleMath::Vector3::UnitY;
	}

	void ParticleComponent::DispatchCueEmission(
		const std::string& cueName,
		const PendingSlotEmission& basePending)
	{
		if (cueName.empty()) return;

		for (size_t i = 0; i < m_emitters.size(); ++i)
		{
			if (!m_emitters[i].enabled || m_emitters[i].triggerCue != cueName) continue;

			if (m_emitters[i].startDelay <= 0.001f)
			{
				SpawnSlotIntoPool(
					m_gameplayPool,
					i,
					basePending.worldPos,
					basePending.dir,
					basePending.intensityMultiplier,
					-1,
					basePending.localRotationDeg
				);
			}
			else
			{
				PendingSlotEmission pending = basePending;
				pending.slotIndex      = i;
				pending.remainingDelay = m_emitters[i].startDelay;
				m_pendingGameplayEmissions.push_back(pending);
			}
		}
	}

	void ParticleComponent::EmitCue(
		const std::string& cueName,
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector3& impactDir,
		float intensityMultiplier,
		const DirectX::SimpleMath::Vector3& localRotationDeg)
	{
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
		const DirectX::SimpleMath::Vector3& localRotationDeg)
	{
		if (cueName.empty()) return;

		PendingSlotEmission base;
		ResolveActorEmitTransform(m_owner, localOffset, useActorForward, base.worldPos, base.dir);
		base.localOffset         = localOffset;
		base.localRotationDeg    = localRotationDeg;
		base.followOwnerActor    = true;
		base.followOwnerForward  = useActorForward;
		base.intensityMultiplier = intensityMultiplier;
		DispatchCueEmission(cueName, base);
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
		int soloSlotIndex)
	{
		if (m_emitters.empty()) return;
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

		for (size_t slotIdx = 0; slotIdx < m_emitters.size(); ++slotIdx)
		{
			if (soloSlotIndex >= 0 && static_cast<int>(slotIdx) != soloSlotIndex)
			{
				continue;
			}

			const auto& slot = m_emitters[slotIdx];
			if (!slot.enabled) continue;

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
				cb->PlaneRight     = slot.runtimeRight;
				cb->VortexStrength = slot.vortexOrbitSpeed;
				cb->PlaneUp        = slot.runtimeUp;
				cb->UseMidColor    = slot.useMidColor ? 1.0f : 0.0f;
				cb->MidColor       = slot.midColor;
				cb->StyleFlags     = DirectX::SimpleMath::Vector4(
					slot.randomInitialRotation ? 1.0f : 0.0f,
					static_cast<float>(slot.imageAlphaMode),
					slot.imageReverseWipe ? 1.0f : 0.0f,
					0.0f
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

		if (vertexCount < 4) return;

		D3D11_MAPPED_SUBRESOURCE mappedCB = {};
		if (SUCCEEDED(context->Map(m_cbTrail.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedCB)))
		{
			auto* cb = static_cast<CB_TrailParams*>(mappedCB.pData);
			cb->ViewProj             = DirectX::XMMatrixTranspose(view * proj);
			cb->CoreColor            = m_trail.coreColor;
			cb->EdgeColor            = m_trail.edgeColor;
			cb->EmissiveIntensity    = m_trail.emissiveIntensity;
			cb->TipFalloffPower      = m_trail.tipFalloffPower;
			cb->NoiseScale           = m_trail.noiseScale;
			cb->NoiseScrollSpeed     = m_trail.noiseScrollSpeed;
			cb->Time                 = trailBuf.elapsedTime;
			cb->ErosionStrength      = m_trail.erosionStrength;
			cb->LeadingEdgeSharpness = m_trail.leadingEdgeSharpness;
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

		ID3D11PixelShader* trailPS = ResolvePixelShader(device, m_trail.shaderName);
		if (!trailPS) trailPS = s_universalTrailPS.Get();

		context->PSSetShader(trailPS, nullptr, 0);
		context->PSSetConstantBuffers(0, 1, m_cbTrail.GetAddressOf());

		ID3D11ShaderResourceView* noiseSRV = s_sharedNoiseSRV.Get();
		context->PSSetShaderResources(0, 1, &noiseSRV);
		ID3D11SamplerState* samplers[] = { s_linearWrapSampler.Get() };
		context->PSSetSamplers(0, 1, samplers);

		context->RSSetState(states.CullNone());
		context->OMSetDepthStencilState(states.DepthRead(), 0);

		if (m_trail.blendMode == ParticleBlendMode::Additive)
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

		// - Render GPU Billboard Emitters
		DrawParticlePool(device, context, gameContext.commonStates, m_gameplayPool, view, proj, -1);

		// - Render Ribbon Trail
		if (m_trail.enabled)
		{
			DrawTrailBuffer(device, context, gameContext.commonStates, m_gameplayTrail, view, proj, m_trail.enablePhase2Boost);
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

void ParticleComponent::ApplyDefaultCombatPreset()
	{
		LoadAsset("Resources/Data/VFX/CombatImpact.json");
	}

	void ParticleComponent::ApplySoulGhostPreset()
	{
		LoadAsset("Resources/Data/VFX/SoulGhost.json");
	}

	void ParticleComponent::ApplyStoneDebrisPreset()
	{
		LoadAsset("Resources/Data/VFX/StoneDebris.json");
	}

	void ParticleComponent::ApplyFireEmberPreset()
	{
		LoadAsset("Resources/Data/VFX/FireEmbers.json");
	}

	void ParticleComponent::ApplyTarnishedGoldTrailPreset()
	{
		LoadAsset("Resources/Data/VFX/GoldenSlashTrail.json");
	}

	void ParticleComponent::ApplyColdSteelTrailPreset()
	{
		LoadAsset("Resources/Data/VFX/ColdSteelTrail.json");
	}

	void ParticleComponent::ApplyBossBloodflameTrailPreset()
	{
		LoadAsset("Resources/Data/VFX/BloodflameSlashTrail.json");
	}

	void ParticleComponent::ApplyBlackFlameTrailPreset()
	{
		LoadAsset("Resources/Data/VFX/BloodflameSlashTrail.json");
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
		std::vector<std::string> candidates = {
			assetPath,
			"Dual/" + assetPath,
			"../Dual/" + assetPath
		};

		std::ifstream file;
		for (const auto& candidate : candidates)
		{
			file.open(candidate);
			if (file.is_open()) break;
		}

		if (!file.is_open())
		{
			return false;
		}

		try
		{
			nlohmann::json j;
			file >> j;
			m_assetPath = assetPath;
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
		nlohmann::json j;
		j["AssetType"] = "VFXAsset";
		j["Version"]   = 1;
		SerializeData(j);

		std::vector<std::string> candidates = {
			assetPath,
			"Dual/" + assetPath,
			"../Dual/" + assetPath
		};

		for (const auto& candidate : candidates)
		{
			std::ofstream file(candidate);
			if (file.is_open())
			{
				file << j.dump(4);
				m_assetPath = assetPath;
				return true;
			}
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
			s["LocalRotationDeg"]      = { slot.localRotationDeg.x, slot.localRotationDeg.y, slot.localRotationDeg.z };
			s["StartDelay"]            = slot.startDelay;
			s["LockShapeRadius"]       = slot.lockShapeRadius;
			s["ScaleInPortion"]        = slot.scaleInPortion;
			s["FadeOutStart"]          = slot.fadeOutStart;
			s["RotationSpeedDeg"]      = slot.rotationSpeedDeg;
			s["RandomInitialRotation"] = slot.randomInitialRotation;
			s["RadialVelocity"]        = slot.radialVelocity;
			s["VortexOrbitSpeed"]      = slot.vortexOrbitSpeed;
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

	void ParticleComponent::DeserializeData(const nlohmann::json& data)
	{
		if (data.contains("ImpactHeightOffset") && data["ImpactHeightOffset"].is_number())
		{
			m_impactHeightOffset = data["ImpactHeightOffset"].get<float>();
		}

		// - Deserialize Emitters
		if (data.contains("Emitters") && data["Emitters"].is_array())
		{
			m_emitters.clear();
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
				auto readJsonVec2 = [&](const char* key, DirectX::SimpleMath::Vector2& dst)
				{
					if (s.contains(key) && s[key].is_array() && s[key].size() >= 2)
					{
						dst.x = s[key][0].is_number() ? s[key][0].get<float>() : dst.x;
						dst.y = s[key][1].is_number() ? s[key][1].get<float>() : dst.y;
					}
				};
				auto readJsonVec3 = [&](const char* key, DirectX::SimpleMath::Vector3& dst)
				{
					if (s.contains(key) && s[key].is_array() && s[key].size() >= 3)
					{
						dst.x = s[key][0].is_number() ? s[key][0].get<float>() : dst.x;
						dst.y = s[key][1].is_number() ? s[key][1].get<float>() : dst.y;
						dst.z = s[key][2].is_number() ? s[key][2].get<float>() : dst.z;
					}
				};
				readJsonVec3("LocalRotationDeg", slot.localRotationDeg);
				if (s.contains("StartDelay") && s["StartDelay"].is_number()) slot.startDelay = s["StartDelay"].get<float>();
				if (s.contains("LockShapeRadius") && s["LockShapeRadius"].is_boolean()) slot.lockShapeRadius = s["LockShapeRadius"].get<bool>();
				if (s.contains("ScaleInPortion") && s["ScaleInPortion"].is_number()) slot.scaleInPortion = s["ScaleInPortion"].get<float>();
				if (s.contains("FadeOutStart") && s["FadeOutStart"].is_number()) slot.fadeOutStart = s["FadeOutStart"].get<float>();
				if (s.contains("RotationSpeedDeg") && s["RotationSpeedDeg"].is_number()) slot.rotationSpeedDeg = s["RotationSpeedDeg"].get<float>();
				if (s.contains("RandomInitialRotation") && s["RandomInitialRotation"].is_boolean()) slot.randomInitialRotation = s["RandomInitialRotation"].get<bool>();
				if (s.contains("RadialVelocity") && s["RadialVelocity"].is_number()) slot.radialVelocity = s["RadialVelocity"].get<float>();
				if (s.contains("VortexOrbitSpeed") && s["VortexOrbitSpeed"].is_number()) slot.vortexOrbitSpeed = s["VortexOrbitSpeed"].get<float>();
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
				m_emitters.push_back(slot);
			}
		}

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
			const auto& t = *trailSrc;
			if (t.contains("Enabled") && t["Enabled"].is_boolean()) m_trail.enabled = t["Enabled"].get<bool>();
			if (t.contains("HasCustomOffsets") && t["HasCustomOffsets"].is_boolean()) m_trail.hasCustomOffsets = t["HasCustomOffsets"].get<bool>();
			if (t.contains("ShowDebugBladeLine") && t["ShowDebugBladeLine"].is_boolean()) m_trail.showDebugBladeLine = t["ShowDebugBladeLine"].get<bool>();
			if (t.contains("EnablePhase2Boost") && t["EnablePhase2Boost"].is_boolean()) m_trail.enablePhase2Boost = t["EnablePhase2Boost"].get<bool>();
			if (t.contains("ShaderName") && t["ShaderName"].is_string()) m_trail.shaderName = t["ShaderName"].get<std::string>();
			if (t.contains("BlendMode") && t["BlendMode"].is_number()) m_trail.blendMode = static_cast<ParticleBlendMode>(t["BlendMode"].get<int>());
			if (t.contains("Lifetime") && t["Lifetime"].is_number()) m_trail.lifetime = t["Lifetime"].get<float>();
			if (t.contains("Subdivisions") && t["Subdivisions"].is_number()) m_trail.subdivisions = t["Subdivisions"].get<int>();
			if (t.contains("MinVertexDistance") && t["MinVertexDistance"].is_number()) m_trail.minVertexDistance = t["MinVertexDistance"].get<float>();
			if (t.contains("EmissiveIntensity") && t["EmissiveIntensity"].is_number()) m_trail.emissiveIntensity = t["EmissiveIntensity"].get<float>();
			if (t.contains("TipFalloffPower") && t["TipFalloffPower"].is_number()) m_trail.tipFalloffPower = t["TipFalloffPower"].get<float>();
			if (t.contains("NoiseScale") && t["NoiseScale"].is_number()) m_trail.noiseScale = t["NoiseScale"].get<float>();
			if (t.contains("NoiseScrollSpeed") && t["NoiseScrollSpeed"].is_number()) m_trail.noiseScrollSpeed = t["NoiseScrollSpeed"].get<float>();
			if (t.contains("ErosionStrength") && t["ErosionStrength"].is_number()) m_trail.erosionStrength = t["ErosionStrength"].get<float>();
			if (t.contains("LeadingEdgeSharpness") && t["LeadingEdgeSharpness"].is_number()) m_trail.leadingEdgeSharpness = t["LeadingEdgeSharpness"].get<float>();

			if (t.contains("BaseOffset") && t["BaseOffset"].is_array() && t["BaseOffset"].size() >= 3)
			{
				m_trail.baseOffset = DirectX::SimpleMath::Vector3(
					t["BaseOffset"][0].is_number() ? t["BaseOffset"][0].get<float>() : 0.0f,
					t["BaseOffset"][1].is_number() ? t["BaseOffset"][1].get<float>() : 0.0f,
					t["BaseOffset"][2].is_number() ? t["BaseOffset"][2].get<float>() : 0.0f
				);
			}
			if (t.contains("TipOffset") && t["TipOffset"].is_array() && t["TipOffset"].size() >= 3)
			{
				m_trail.tipOffset = DirectX::SimpleMath::Vector3(
					t["TipOffset"][0].is_number() ? t["TipOffset"][0].get<float>() : 0.0f,
					t["TipOffset"][1].is_number() ? t["TipOffset"][1].get<float>() : 0.0f,
					t["TipOffset"][2].is_number() ? t["TipOffset"][2].get<float>() : 0.0f
				);
			}
			if (t.contains("CoreColor") && t["CoreColor"].is_array() && t["CoreColor"].size() >= 4)
			{
				m_trail.coreColor = DirectX::SimpleMath::Vector4(
					t["CoreColor"][0].is_number() ? t["CoreColor"][0].get<float>() : 1.0f,
					t["CoreColor"][1].is_number() ? t["CoreColor"][1].get<float>() : 1.0f,
					t["CoreColor"][2].is_number() ? t["CoreColor"][2].get<float>() : 1.0f,
					t["CoreColor"][3].is_number() ? t["CoreColor"][3].get<float>() : 1.0f
				);
			}
			if (t.contains("EdgeColor") && t["EdgeColor"].is_array() && t["EdgeColor"].size() >= 4)
			{
				m_trail.edgeColor = DirectX::SimpleMath::Vector4(
					t["EdgeColor"][0].is_number() ? t["EdgeColor"][0].get<float>() : 1.0f,
					t["EdgeColor"][1].is_number() ? t["EdgeColor"][1].get<float>() : 1.0f,
					t["EdgeColor"][2].is_number() ? t["EdgeColor"][2].get<float>() : 1.0f,
					t["EdgeColor"][3].is_number() ? t["EdgeColor"][3].get<float>() : 1.0f
				);
			}
		}
	}

#if HEIN_WITH_EDITOR
	void ParticleComponent::DrawVFXAssetToolbarUI(GameContext& gameContext)
	{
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
				m_assetPath = relStr;
			}
		}
		if (ImGui::Button("Load VFX Asset"))
		{
			LoadAsset(m_assetPath);
		}
		ImGui::SameLine();
		if (ImGui::Button("Save VFX Asset"))
		{
			SaveAsset(m_assetPath);
		}

		const char* kPresetPaths[] = {
			"Resources/Data/VFX/CombatImpact.json",
			"Resources/Data/VFX/Mage_SpellVFX.json",
			"Resources/Data/VFX/GoldenSlashTrail.json",
			"Resources/Data/VFX/BloodflameSlashTrail.json",
			"Resources/Data/VFX/ColdSteelTrail.json",
			"Resources/Data/VFX/SoulGhost.json",
			"Resources/Data/VFX/StoneDebris.json",
			"Resources/Data/VFX/FireEmbers.json"
		};
		const char* kPresetNames[] = {
			"Combat Impact (Blood/Sparks/Parry)",
			"Mage Spell VFX (Sigils/Hex/Meteor)",
			"Golden Slash Trail",
			"Bloodflame Slash Trail",
			"Cold Steel Trail",
			"Soul Ghost Wisps",
			"Stone Debris",
			"Fire Embers"
		};
		static int s_presetIdx = 0;
		if (ImGui::Combo("Preset VFX Asset", &s_presetIdx, kPresetNames, IM_ARRAYSIZE(kPresetNames)))
		{
			m_assetPath = kPresetPaths[s_presetIdx];
			LoadAsset(m_assetPath);
		}

		ImGui::TextDisabled("Built-In Templates:");
		if (ImGui::SmallButton("Combat")) ApplyDefaultCombatPreset();
		ImGui::SameLine();
		if (ImGui::SmallButton("Magic Circle")) { ApplyStagedMagicCirclePreset(); m_previewCueFilter = "CastSigil"; }
		ImGui::SameLine();
		if (ImGui::SmallButton("Hex Shield")) { ApplyHexShieldPreset(); m_previewCueFilter = "OnBlock"; }
		ImGui::SameLine();
		if (ImGui::SmallButton("Meteor VFX")) { ApplyMeteorVFXPreset(); m_previewCueFilter = "MeteorTrail"; }
		ImGui::SameLine();
		if (ImGui::SmallButton("Soul Ghost")) ApplySoulGhostPreset();
		ImGui::SameLine();
		if (ImGui::SmallButton("Stone")) ApplyStoneDebrisPreset();
		ImGui::SameLine();
		if (ImGui::SmallButton("Fire")) ApplyFireEmberPreset();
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
			"Square (CyberPunk vibe)",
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
			ParticleEmitterSlot copy = slot;
			copy.slotName += "_Copy";
			m_emitters.insert(m_emitters.begin() + static_cast<ptrdiff_t>(i + 1), copy);
			m_selectedSlotIndex = static_cast<int>(i + 1);
			ImGui::PopID();
			return false;
		}
		ImGui::SameLine();
		if (ImGui::Button("Delete Slot"))
		{
			m_emitters.erase(m_emitters.begin() + static_cast<ptrdiff_t>(i));
			if (m_selectedSlotIndex >= static_cast<int>(m_emitters.size()))
			{
				m_selectedSlotIndex = std::max(0, static_cast<int>(m_emitters.size()) - 1);
			}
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
				if (ImGui::Button("Preset: Tarnished Gold")) ApplyTarnishedGoldTrailPreset();
				ImGui::SameLine();
				if (ImGui::Button("Preset: Cold Steel")) ApplyColdSteelTrailPreset();
				ImGui::SameLine();
				if (ImGui::Button("Preset: Boss Bloodflame")) ApplyBossBloodflameTrailPreset();
				ImGui::SameLine();
				if (ImGui::Button("Preset: Black Flame")) ApplyBlackFlameTrailPreset();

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
#endif
	}

#if HEIN_WITH_EDITOR
	void ParticleComponent::QueuePreviewSlotEmission(size_t slotIndex, const DirectX::SimpleMath::Vector3& baseDir)
	{
		if (slotIndex >= m_emitters.size() || !m_emitters[slotIndex].enabled) return;

		const auto& slot = m_emitters[slotIndex];
		const bool anchoredToGround =
			(slot.orientationMode == ParticleOrientationMode::WorldFlatXZ ||
			 slot.orientationMode == ParticleOrientationMode::EmitterForwardPlane);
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

		// - Count Active Preview Billboard Particles
		size_t activeCount = 0;
		for (size_t i = 0; i < kMaxParticles; ++i)
		{
			const auto& seed = m_previewPool.cpuSeeds[i];
			float age = m_previewPool.simTime - seed.spawnTime;
			if (seed.lifetime > 0.001f && age >= 0.0f && age < seed.lifetime)
			{
				++activeCount;
			}
		}
		m_previewPool.activeCount = activeCount;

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

		// - Draw Billboard Emitters
		if (m_studioSoloMode != ParticleStudioSoloMode::RibbonTrail)
		{
			int soloSlot = (m_studioSoloMode == ParticleStudioSoloMode::SelectedSlot) ? m_selectedSlotIndex : -1;
			DrawParticlePool(device, context, gameContext.commonStates, m_previewPool, previewView, previewProj, soloSlot);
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
			const char* soloModeNames[] = { "Auto (All)", "Solo Selected", "Cue Filter", "Ribbon Trail" };
			if (ImGui::Combo("Mode", &soloModeIdx, soloModeNames, 4))
			{
				m_studioSoloMode = static_cast<ParticleStudioSoloMode>(soloModeIdx);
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

		if (ImGui::CollapsingHeader("Studio Playback & Cues", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Grid", &m_previewShowGrid);
			ImGui::SameLine();
			ImGui::Checkbox("Ref Sphere (2m)", &m_previewShowRefMesh);
			ImGui::ColorEdit3("Studio BG", m_previewBgColor, ImGuiColorEditFlags_NoInputs);

			std::vector<std::string> uniqueCues;
			for (const auto& slot : m_emitters)
			{
				if (!slot.triggerCue.empty() &&
					std::find(uniqueCues.begin(), uniqueCues.end(), slot.triggerCue) == uniqueCues.end())
				{
					uniqueCues.push_back(slot.triggerCue);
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
						TriggerEditorPreviewBurst();
					}
					if (isSelectedCue) ImGui::PopStyleColor();
					if (c + 1 < uniqueCues.size() && (c % 3) != 2) ImGui::SameLine();
				}
			}
		}

		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.55f, 0.88f, 1.0f, 1.0f), "Emitter Layer Stack (%zu)", m_emitters.size());
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Add Layer"))
		{
			ParticleEmitterSlot newSlot;
			newSlot.slotName = "Layer_" + std::to_string(m_emitters.size() + 1);
			if (!m_previewCueFilter.empty()) newSlot.triggerCue = m_previewCueFilter;
			m_emitters.push_back(newSlot);
			m_selectedSlotIndex = static_cast<int>(m_emitters.size() - 1);
		}

		float listHeight = std::min(190.0f, std::max(72.0f, static_cast<float>(m_emitters.size()) * 26.0f + 12.0f));
		if (ImGui::BeginChild("StudioLayerStack", ImVec2(0.0f, listHeight), true))
		{
			for (size_t i = 0; i < m_emitters.size(); ++i)
			{
				auto& slot = m_emitters[i];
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
