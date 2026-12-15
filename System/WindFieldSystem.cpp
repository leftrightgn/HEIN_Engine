#include "pch.h"
#include "WindFieldSystem.h"
#include "Assets/AssetRegistry.h"
#include "Components/WindZoneComponent.h"
#include "Effect/ReadData.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <d3dcompiler.h>

namespace HEIN
{
	struct CBWindFieldUpdate
	{
		DirectX::SimpleMath::Vector4 fieldOriginAndSize;
		DirectX::SimpleMath::Vector4 windParams;
		DirectX::SimpleMath::Vector4 windDirAndTurb;
		uint32_t impulseCount;
		uint32_t pad0[3];
	};
	static_assert(sizeof(CBWindFieldUpdate) % 16 == 0, "CBWindFieldUpdate must be 16-byte aligned.");

	static float WindClamp01(float v)
	{
		return std::clamp(v, 0.0f, 1.0f);
	}

	static float WindPeriodicHash2D(int x, int y, int period, uint32_t seed)
	{
		const int wx = ((x % period) + period) % period;
		const int wy = ((y % period) + period) % period;
		uint32_t h = static_cast<uint32_t>(wx) * 374761393u + static_cast<uint32_t>(wy) * 668265263u + seed * 1442695041u;
		h = (h ^ (h >> 13u)) * 1274126177u;
		h ^= (h >> 16u);
		return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f;
	}

	static float WindTileableValueNoise(float u, float v, int period, uint32_t seed)
	{
		const float x = u * static_cast<float>(period);
		const float y = v * static_cast<float>(period);
		const int x0 = static_cast<int>(std::floor(x));
		const int y0 = static_cast<int>(std::floor(y));
		const float fx = x - static_cast<float>(x0);
		const float fy = y - static_cast<float>(y0);

		const float sx = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
		const float sy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);

		const float n00 = WindPeriodicHash2D(x0, y0, period, seed);
		const float n10 = WindPeriodicHash2D(x0 + 1, y0, period, seed);
		const float n01 = WindPeriodicHash2D(x0, y0 + 1, period, seed);
		const float n11 = WindPeriodicHash2D(x0 + 1, y0 + 1, period, seed);

		const float nx0 = n00 + (n10 - n00) * sx;
		const float nx1 = n01 + (n11 - n01) * sx;
		return nx0 + (nx1 - nx0) * sy;
	}

	static float WindTileableFbm(float u, float v, int basePeriod, uint32_t seed)
	{
		float total = 0.0f;
		float amplitude = 0.55f;
		float weightSum = 0.0f;
		int period = basePeriod;
		for (int oct = 0; oct < 3; ++oct)
		{
			total += WindTileableValueNoise(u, v, period, seed + static_cast<uint32_t>(oct) * 97u) * amplitude;
			weightSum += amplitude;
			amplitude *= 0.5f;
			period *= 2;
		}
		return (weightSum > 0.0f) ? (total / weightSum) : 0.5f;
	}

	static bool CompileWindComputeShader(Microsoft::WRL::ComPtr<ID3DBlob>& outBlob)
	{
		Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
		HRESULT hr = D3DCompileFromFile(
			L"../External/Engine/Shaders/WindFieldUpdate_CS.hlsl",
			nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
			"main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
			outBlob.ReleaseAndGetAddressOf(), errorBlob.ReleaseAndGetAddressOf()
		);
		if (FAILED(hr))
		{
			errorBlob.Reset();
			hr = D3DCompileFromFile(
				L"External/Engine/Shaders/WindFieldUpdate_CS.hlsl",
				nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
				"main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
				outBlob.ReleaseAndGetAddressOf(), errorBlob.ReleaseAndGetAddressOf()
			);
		}
		if (FAILED(hr))
		{
			if (errorBlob) OutputDebugStringA(static_cast<const char*>(errorBlob->GetBufferPointer()));
			return false;
		}
		return true;
	}

	bool WindFieldSystem::Initialize(ID3D11Device* device)
	{
		if (m_isInitialized || device == nullptr) return m_isInitialized;

		std::vector<uint8_t> csData;
		bool loadedCso = false;
		try
		{
			csData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"WindFieldUpdate_CS.cso").c_str());
			loadedCso = !csData.empty();
		}
		catch (...)
		{
			loadedCso = false;
		}

		Microsoft::WRL::ComPtr<ID3DBlob> csBlob;
		const void* csBytecode = nullptr;
		size_t csSize = 0;
		if (loadedCso)
		{
			csBytecode = csData.data();
			csSize = csData.size();
		}
		else
		{
			if (!CompileWindComputeShader(csBlob)) return false;
			csBytecode = csBlob->GetBufferPointer();
			csSize = csBlob->GetBufferSize();
		}

		DX::ThrowIfFailed(device->CreateComputeShader(csBytecode, csSize, nullptr, m_updateShader.ReleaseAndGetAddressOf()));

		D3D11_BUFFER_DESC cbDesc = {};
		cbDesc.Usage = D3D11_USAGE_DYNAMIC;
		cbDesc.ByteWidth = sizeof(CBWindFieldUpdate);
		cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		DX::ThrowIfFailed(device->CreateBuffer(&cbDesc, nullptr, m_constantBuffer.ReleaseAndGetAddressOf()));

		D3D11_BUFFER_DESC impDesc = {};
		impDesc.Usage = D3D11_USAGE_DYNAMIC;
		impDesc.ByteWidth = sizeof(WindImpulseGPU) * kMaxGpuImpulses;
		impDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		impDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		impDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		impDesc.StructureByteStride = sizeof(WindImpulseGPU);
		DX::ThrowIfFailed(device->CreateBuffer(&impDesc, nullptr, m_impulseBuffer.ReleaseAndGetAddressOf()));

		D3D11_SHADER_RESOURCE_VIEW_DESC impSrvDesc = {};
		impSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
		impSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		impSrvDesc.Buffer.FirstElement = 0;
		impSrvDesc.Buffer.NumElements = kMaxGpuImpulses;
		DX::ThrowIfFailed(device->CreateShaderResourceView(m_impulseBuffer.Get(), &impSrvDesc, m_impulseSRV.ReleaseAndGetAddressOf()));

		D3D11_SAMPLER_DESC sampDesc = {};
		sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
		sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
		sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		DX::ThrowIfFailed(device->CreateSamplerState(&sampDesc, m_samplerWrap.ReleaseAndGetAddressOf()));

		BuildBaseNoiseTexture(device);

		D3D11_TEXTURE2D_DESC fieldDesc = {};
		fieldDesc.Width = kFieldResolution;
		fieldDesc.Height = kFieldResolution;
		fieldDesc.MipLevels = 1;
		fieldDesc.ArraySize = 1;
		fieldDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		fieldDesc.SampleDesc.Count = 1;
		fieldDesc.Usage = D3D11_USAGE_DEFAULT;
		fieldDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		DX::ThrowIfFailed(device->CreateTexture2D(&fieldDesc, nullptr, m_windFieldTex.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreateShaderResourceView(m_windFieldTex.Get(), nullptr, m_windFieldSRV.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreateUnorderedAccessView(m_windFieldTex.Get(), nullptr, m_windFieldUAV.ReleaseAndGetAddressOf()));

		m_isInitialized = true;
		return true;
	}

	void WindFieldSystem::Release()
	{
		m_updateShader.Reset();
		m_constantBuffer.Reset();
		m_impulseBuffer.Reset();
		m_impulseSRV.Reset();
		m_samplerWrap.Reset();
		m_baseNoiseTex.Reset();
		m_baseNoiseSRV.Reset();
		m_windFieldTex.Reset();
		m_windFieldSRV.Reset();
		m_windFieldUAV.Reset();
		m_transientImpulses.clear();
		m_cachedGpuImpulses.clear();
		m_isInitialized = false;
	}

	void WindFieldSystem::BuildBaseNoiseTexture(ID3D11Device* device)
	{
		constexpr int kSize = 256;
		std::vector<uint32_t> pixels(static_cast<size_t>(kSize) * kSize);
		for (int y = 0; y < kSize; ++y)
		{
			const float v = static_cast<float>(y) / static_cast<float>(kSize);
			for (int x = 0; x < kSize; ++x)
			{
				const float u = static_cast<float>(x) / static_cast<float>(kSize);
				const float gust = WindClamp01(WindTileableFbm(u, v, 4, 101u));
				const float swirl = WindClamp01(WindTileableFbm(u + 0.37f, v + 0.61f, 4, 307u));
				const float detail = WindClamp01(WindTileableFbm(u, v, 8, 733u));

				const uint8_t r = static_cast<uint8_t>(gust * 255.0f + 0.5f);
				const uint8_t g = static_cast<uint8_t>(swirl * 255.0f + 0.5f);
				const uint8_t b = static_cast<uint8_t>(detail * 255.0f + 0.5f);
				pixels[static_cast<size_t>(y) * kSize + x] = (255u << 24u)
					| (static_cast<uint32_t>(b) << 16u)
					| (static_cast<uint32_t>(g) << 8u)
					| static_cast<uint32_t>(r);
			}
		}

		D3D11_TEXTURE2D_DESC texDesc = {};
		texDesc.Width = kSize;
		texDesc.Height = kSize;
		texDesc.MipLevels = 1;
		texDesc.ArraySize = 1;
		texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		texDesc.SampleDesc.Count = 1;
		texDesc.Usage = D3D11_USAGE_IMMUTABLE;
		texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA subData = {};
		subData.pSysMem = pixels.data();
		subData.SysMemPitch = kSize * sizeof(uint32_t);

		DX::ThrowIfFailed(device->CreateTexture2D(&texDesc, &subData, m_baseNoiseTex.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreateShaderResourceView(m_baseNoiseTex.Get(), nullptr, m_baseNoiseSRV.ReleaseAndGetAddressOf()));
	}

	void WindFieldSystem::StepTime(float deltaTime)
	{
		if (deltaTime <= 0.0f) return;
		m_elapsedTime += deltaTime;

		for (size_t i = 0; i < m_transientImpulses.size();)
		{
			m_transientImpulses[i].remainingTime -= deltaTime;
			if (m_transientImpulses[i].remainingTime <= 0.0f)
			{
				m_transientImpulses[i] = m_transientImpulses.back();
				m_transientImpulses.pop_back();
			}
			else
			{
				++i;
			}
		}
	}

	void WindFieldSystem::SetFallbackWindParams(
		const DirectX::SimpleMath::Vector2& directionXZ,
		float windSpeed,
		float windStrength,
		float noiseScale,
		float gustStrength,
		float turbulence)
	{
		m_fallbackDirectionXZ = directionXZ;
		if (m_fallbackDirectionXZ.LengthSquared() < 1e-5f) m_fallbackDirectionXZ = DirectX::SimpleMath::Vector2(1.0f, 0.0f);
		else m_fallbackDirectionXZ.Normalize();
		m_fallbackWindSpeed = windSpeed;
		m_fallbackWindStrength = windStrength;
		m_fallbackNoiseScale = noiseScale;
		m_fallbackGustStrength = gustStrength;
		m_fallbackTurbulence = turbulence;
	}

	void WindFieldSystem::AddImpulse(
		const DirectX::SimpleMath::Vector3& worldPos,
		const DirectX::SimpleMath::Vector2& dirXZ,
		float radius,
		float strength,
		float durationSeconds,
		bool radial)
	{
		if (radius <= 0.01f || strength <= 0.001f || durationSeconds <= 0.001f) return;

		TransientImpulse imp;
		imp.worldPos = worldPos;
		imp.dirXZ = dirXZ;
		if (imp.dirXZ.LengthSquared() > 1e-5f) imp.dirXZ.Normalize();
		else imp.dirXZ = DirectX::SimpleMath::Vector2(1.0f, 0.0f);
		imp.radius = radius;
		imp.peakStrength = strength;
		imp.remainingTime = durationSeconds;
		imp.totalDuration = durationSeconds;
		imp.radial = radial;

		if (m_transientImpulses.size() >= kMaxGpuImpulses)
		{
			m_transientImpulses.erase(m_transientImpulses.begin());
		}
		m_transientImpulses.push_back(imp);
	}

	void WindFieldSystem::UpdateGPUField(
		ID3D11DeviceContext* context,
		ActorManager* actorManager,
		const DirectX::SimpleMath::Vector3& focusPos)
	{
		if (!m_isInitialized || context == nullptr) return;

		// Resolve active global directional WindZoneComponent (highest priority) and collect local wind volumes.
		m_hasActiveGlobalZone = false;
		int bestPriority = -2147483647;
		m_activeDirectionXZ = m_fallbackDirectionXZ;
		m_activeWindSpeed = m_fallbackWindSpeed;
		m_activeWindStrength = m_fallbackWindStrength;
		m_activeNoiseScale = m_fallbackNoiseScale;
		m_activeGustStrength = m_fallbackGustStrength;
		m_activeTurbulence = m_fallbackTurbulence;

		m_cachedGpuImpulses.clear();
		if (actorManager != nullptr)
		{
			for (const auto& pair : actorManager->GetAllActors())
			{
				Actor* actor = pair.second.get();
				if (!actor || !actor->IsActive()) continue;
				WindZoneComponent* zone = actor->GetComponent<WindZoneComponent>();
				if (!zone || !zone->IsEnabled()) continue;

				if (zone->GetMode() == WindZoneMode::GlobalDirectional)
				{
					if (!m_hasActiveGlobalZone || zone->GetPriority() >= bestPriority)
					{
						bestPriority = zone->GetPriority();
						m_hasActiveGlobalZone = true;
						m_activeDirectionXZ = zone->GetResolvedDirectionXZ();
						m_activeWindSpeed = zone->GetWindSpeed();
						m_activeWindStrength = zone->GetWindStrength();
						m_activeNoiseScale = zone->GetNoiseScale();
						m_activeGustStrength = zone->GetGustStrength();
						m_activeTurbulence = zone->GetTurbulence();
					}
				}
				else if (m_cachedGpuImpulses.size() < kMaxGpuImpulses)
				{
					const DirectX::SimpleMath::Vector3 pos = zone->GetWorldPosition();
					const DirectX::SimpleMath::Vector2 dir = zone->GetResolvedDirectionXZ();
					WindImpulseGPU gpu = {};
					gpu.posAndRadius = DirectX::SimpleMath::Vector4(pos.x, pos.y, pos.z, zone->GetRadius());
					gpu.dirAndStrength = DirectX::SimpleMath::Vector4(
						dir.x,
						(zone->GetMode() == WindZoneMode::LocalRadial) ? 1.0f : 0.0f,
						dir.y,
						zone->GetWindStrength()
					);
					m_cachedGpuImpulses.push_back(gpu);
				}
			}
		}

		// Append decaying transient radial/directional combat or physics wind bursts.
		for (const auto& imp : m_transientImpulses)
		{
			if (m_cachedGpuImpulses.size() >= kMaxGpuImpulses) break;
			const float lifeFrac = WindClamp01(imp.remainingTime / std::max(0.001f, imp.totalDuration));
			const float liveStrength = imp.peakStrength * lifeFrac * lifeFrac;

			WindImpulseGPU gpu = {};
			gpu.posAndRadius = DirectX::SimpleMath::Vector4(imp.worldPos.x, imp.worldPos.y, imp.worldPos.z, imp.radius);
			gpu.dirAndStrength = DirectX::SimpleMath::Vector4(imp.dirXZ.x, imp.radial ? 1.0f : 0.0f, imp.dirXZ.y, liveStrength);
			m_cachedGpuImpulses.push_back(gpu);
		}

		// Snap the world-space wind-field center to integer texel increments to avoid swimming as the camera moves.
		const float texelWorldSize = m_fieldWorldSize / static_cast<float>(kFieldResolution);
		m_fieldOriginX = std::floor(focusPos.x / texelWorldSize) * texelWorldSize;
		m_fieldOriginZ = std::floor(focusPos.z / texelWorldSize) * texelWorldSize;

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (!m_cachedGpuImpulses.empty() && SUCCEEDED(context->Map(m_impulseBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			std::memcpy(mapped.pData, m_cachedGpuImpulses.data(), sizeof(WindImpulseGPU) * m_cachedGpuImpulses.size());
			context->Unmap(m_impulseBuffer.Get(), 0);
		}

		if (SUCCEEDED(context->Map(m_constantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			auto* cb = static_cast<CBWindFieldUpdate*>(mapped.pData);
			cb->fieldOriginAndSize = DirectX::SimpleMath::Vector4(m_fieldOriginX, m_fieldOriginZ, m_fieldWorldSize, m_elapsedTime);
			cb->windParams = DirectX::SimpleMath::Vector4(m_activeWindSpeed, m_activeWindStrength, m_activeNoiseScale, m_activeGustStrength);
			cb->windDirAndTurb = DirectX::SimpleMath::Vector4(m_activeDirectionXZ.x, m_activeDirectionXZ.y, m_activeTurbulence, static_cast<float>(kFieldResolution));
			cb->impulseCount = static_cast<uint32_t>(m_cachedGpuImpulses.size());
			cb->pad0[0] = 0u;
			cb->pad0[1] = 0u;
			cb->pad0[2] = 0u;
			context->Unmap(m_constantBuffer.Get(), 0);
		}

		ID3D11Buffer* cbs[] = { m_constantBuffer.Get() };
		ID3D11ShaderResourceView* srvs[] = { m_baseNoiseSRV.Get(), m_impulseSRV.Get() };
		ID3D11SamplerState* samplers[] = { m_samplerWrap.Get() };
		ID3D11UnorderedAccessView* uavs[] = { m_windFieldUAV.Get() };

		context->CSSetShader(m_updateShader.Get(), nullptr, 0);
		context->CSSetConstantBuffers(0, 1, cbs);
		context->CSSetShaderResources(0, 2, srvs);
		context->CSSetSamplers(0, 1, samplers);
		context->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);

		const uint32_t groups = (kFieldResolution + 15u) / 16u;
		context->Dispatch(groups, groups, 1u);

		ID3D11UnorderedAccessView* nullUavs[1] = { nullptr };
		ID3D11ShaderResourceView* nullSrvs[2] = { nullptr, nullptr };
		context->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
		context->CSSetShaderResources(0, 2, nullSrvs);
		context->CSSetShader(nullptr, nullptr, 0);
	}

	DirectX::SimpleMath::Vector3 WindFieldSystem::SampleWindCPU(const DirectX::SimpleMath::Vector3& worldPos) const
	{
		// Evaluate macro directional gust wave matching WindFieldUpdate_CS.hlsl for synchronized CPU/GPU motion.
		const float wavePhase = (worldPos.x * m_activeDirectionXZ.x + worldPos.z * m_activeDirectionXZ.y) * (m_activeNoiseScale * 5.0f)
			- m_elapsedTime * m_activeWindSpeed * 0.75f;
		const float gustWave = 0.5f + 0.5f * std::sin(wavePhase);
		const float gustPulse = std::clamp(gustWave * (0.55f + 0.45f * m_activeGustStrength), 0.0f, 1.5f);

		DirectX::SimpleMath::Vector2 vel = m_activeDirectionXZ * (gustPulse * m_activeWindStrength);
		for (const auto& imp : m_cachedGpuImpulses)
		{
			const float radius = std::max(imp.posAndRadius.w, 0.001f);
			const float dx = worldPos.x - imp.posAndRadius.x;
			const float dz = worldPos.z - imp.posAndRadius.z;
			const float distSq = dx * dx + dz * dz;
			if (distSq >= radius * radius) continue;

			const float dist = std::sqrt(distSq);
			const float t = 1.0f - (dist / radius);
			const float falloff = t * t;
			DirectX::SimpleMath::Vector2 radialDir = (dist > 0.001f)
				? DirectX::SimpleMath::Vector2(dx / dist, dz / dist)
				: m_activeDirectionXZ;
			DirectX::SimpleMath::Vector2 dir = DirectX::SimpleMath::Vector2::Lerp(
				DirectX::SimpleMath::Vector2(imp.dirAndStrength.x, imp.dirAndStrength.z),
				radialDir,
				std::clamp(imp.dirAndStrength.y, 0.0f, 1.0f)
			);
			if (dir.LengthSquared() > 1e-5f) dir.Normalize();
			vel += dir * (imp.dirAndStrength.w * falloff);
		}
		return DirectX::SimpleMath::Vector3(vel.x, 0.0f, vel.y);
	}
}
