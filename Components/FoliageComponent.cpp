#include "pch.h"
#include "FoliageComponent.h"
#include "DDSTextureLoader.h"
#include "FogComponent.h"
#include "GrassInteractorComponent.h"
#include "LightComponent.h"
#include "StaticModelComponent.h"
#include "WindZoneComponent.h"
#include "WICTextureLoader.h"
#include "Camera/CameraController.h"
#include "System/ShadowSystem.h"
#include "System/WindFieldSystem.h"
#include "Components/TerrainComponent.h"
#include "Components/TransformComponent.h"
#include "Common/StringUtils.h"
#include "DebugingTools/AssetPickerWidget.h"
#include "DebugingTools/DebugRenderer.h"
#include "Assets/AssetRegistry.h"
#include "Effect/ReadData.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <random>

namespace HEIN
{
	// ==================================================================================
	// GPU CONSTANT BUFFER STRUCTURES (Exact 16-byte aligned match with Foliage_Common.hlsli)
	// ==================================================================================

	static constexpr int kMaxGrassPointLights = 8;
	static constexpr int kMaxGrassSpecies = 4;

	struct GrassInteractorGPU
	{
		DirectX::SimpleMath::Vector4 posAndRadius;
		DirectX::SimpleMath::Vector4 velAndStrength;
	};

	struct GrassPointLightGPU
	{
		DirectX::SimpleMath::Vector3 Position;
		float Range;
		DirectX::SimpleMath::Vector4 ColorAndIntensity;
	};

	struct GrassSpeciesGPU
	{
		DirectX::SimpleMath::Vector4 rootColorAndHeight;
		DirectX::SimpleMath::Vector4 midColorAndWidth;
		DirectX::SimpleMath::Vector4 tipColorAndBend;
		DirectX::SimpleMath::Vector4 accentAndSss;
	};

	struct CBGrassCull
	{
		DirectX::SimpleMath::Vector4 frustumPlanes[6];
		DirectX::SimpleMath::Vector4 cameraPosAndMaxDist;
		DirectX::SimpleMath::Vector4 lodAndThinParams; // x: lod0Dist, y: lod1Dist, z: thinStartDist, w: minFarDensity
		DirectX::SimpleMath::Vector4 cullRadiusAndPad; // x: cullRadius
		uint32_t chunkStartIndex;
		uint32_t chunkBladeCount;
		uint32_t enableFrustumCulling;
		uint32_t pad0;
	};
	static_assert(sizeof(CBGrassCull) % 16 == 0, "CBGrassCull must be 16-byte aligned.");

	struct CBGrassPlace
	{
		DirectX::XMMATRIX terrainWorld;
		DirectX::XMMATRIX invTerrainWorld;
		DirectX::SimpleMath::Vector4 frustumPlanes[6];
		DirectX::SimpleMath::Vector4 cameraPosAndMaxDist;
		DirectX::SimpleMath::Vector4 lodAndThinParams;
		DirectX::SimpleMath::Vector4 terrainDimsAndRules;
		DirectX::SimpleMath::Vector4 scaleAndCullParams;
		DirectX::SimpleMath::Vector4 tileOriginAndSpacing;
		int32_t tileCellOffsetX;
		int32_t tileCellOffsetZ;
		uint32_t maxProceduralBlades;
		uint32_t enableFrustumCulling;
	};
	static_assert(sizeof(CBGrassPlace) % 16 == 0, "CBGrassPlace must be 16-byte aligned.");

	struct CBGrassTrail
	{
		DirectX::SimpleMath::Vector4 trailOriginAndSize; // x: currOriginX, y: currOriginZ, z: worldSize, w: resolution
		DirectX::SimpleMath::Vector4 decayParams;        // x: deltaTime, y: recoveryRate, z: pad, w: resetFlag
		int32_t texelShiftX;
		int32_t texelShiftY;
		uint32_t interactorCount;
		uint32_t pad0;
	};
	static_assert(sizeof(CBGrassTrail) % 16 == 0, "CBGrassTrail must be 16-byte aligned.");

	struct CBPerFrame
	{
		DirectX::XMMATRIX viewMatrix;
		DirectX::XMMATRIX projectionMatrix;
		DirectX::XMMATRIX lightViewProj;
		DirectX::SimpleMath::Vector4 cameraPosition;         // xyz: camera world pos, w: elapsed time
		DirectX::SimpleMath::Vector4 windParams;             // x: windSpeed, y: windStrength, z: noiseScale, w: gustStrength
		DirectX::SimpleMath::Vector4 windDirAndTerrain;      // xy: normalized windDir, z: terrainWorldWidth, w: terrainWorldHeight
		DirectX::SimpleMath::Vector4 terrainOriginAndLod;    // x: terrainOriginX, y: lodSwitchDist, z: terrainOriginZ, w: maxRenderDist
		DirectX::SimpleMath::Vector4 distanceFadeParams;     // x: thinStartDist, y: minFarDensity, z: farWidthBoost, w: clumpScale
		DirectX::SimpleMath::Vector4 trailOriginAndSize;     // x: trailOriginX, y: trailOriginZ, z: trailWorldSize, w: trailMaxVertDist
		DirectX::SimpleMath::Vector4 windFieldOriginAndSize; // x: windOriginX, y: windOriginZ, z: windWorldSize, w: useWindFieldFlag
		DirectX::SimpleMath::Vector4 trailAndViewportParams; // x: viewportHeight, y: trailEnableFlag, z: secondaryTipCurl, w: windTurbulence
	};
	static_assert(sizeof(CBPerFrame) % 16 == 0, "CBPerFrame must be 16-byte aligned.");

	struct CBGrassShadow
	{
		DirectX::XMMATRIX shadowLightViewProj;
	};
	static_assert(sizeof(CBGrassShadow) % 16 == 0, "CBGrassShadow must be 16-byte aligned.");

	struct CBFoliageSettings
	{
		GrassSpeciesGPU species[kMaxGrassSpecies];
		DirectX::SimpleMath::Vector4 sssColorAndPower;
		DirectX::SimpleMath::Vector4 specularColorAndPower;
		DirectX::SimpleMath::Vector4 lightDirection;
		DirectX::SimpleMath::Vector4 lightColor;
		DirectX::SimpleMath::Vector4 ambientColor;
		DirectX::SimpleMath::Vector4 flags;
		DirectX::SimpleMath::Vector4 shapeParams;
		DirectX::SimpleMath::Vector4 fogColor;
		DirectX::SimpleMath::Vector4 fogParams;
		DirectX::SimpleMath::Vector4 clumpAndTipParams;
		DirectX::SimpleMath::Vector4 terrainSplatParams;
		DirectX::SimpleMath::Vector4 SH_Ar;
		DirectX::SimpleMath::Vector4 SH_Ag;
		DirectX::SimpleMath::Vector4 SH_Ab;
		DirectX::SimpleMath::Vector4 indirectParams;
		int pointLightCount;
		float pointLightPad[3];
		GrassPointLightGPU pointLights[kMaxGrassPointLights];
	};
	static_assert(sizeof(CBFoliageSettings) % 16 == 0, "CBFoliageSettings must be 16-byte aligned.");

	// Legacy v1 24-byte layout kept solely for backwards-compatible binary migration.
	struct LegacyFoliageInstanceV1
	{
		DirectX::SimpleMath::Vector3 worldPos;
		float rotation;
		float scale;
		uint32_t type;
	};
	static_assert(sizeof(LegacyFoliageInstanceV1) == 24, "LegacyFoliageInstanceV1 size mismatch.");

	// ==================================================================================
	// FILE-LOCAL PACKING, CHUNK AABB CULLING & PROCEDURAL NOISE HELPERS
	// ==================================================================================

	static float Clamp01(float v)
	{
		return std::clamp(v, 0.0f, 1.0f);
	}

	static float ComputeDeterministicBladeHash(float x, float z, float yaw)
	{
		const float s = std::sin(x * 12.9898f + z * 78.233f + yaw * 37.719f) * 43758.5453f;
		return s - std::floor(s);
	}

	static GrassBladeInstance PackGrassBladeInstance(
		const DirectX::SimpleMath::Vector3& worldPos,
		float yawRadians,
		float heightScale,
		float widthScale,
		float stiffnessLean,
		const DirectX::SimpleMath::Vector3& terrainNormal,
		GrassSpecies species)
	{
		float wrappedYaw = std::fmod(yawRadians, DirectX::XM_2PI);
		if (wrappedYaw < 0.0f) wrappedYaw += DirectX::XM_2PI;

		const uint32_t qYaw = static_cast<uint32_t>(Clamp01(wrappedYaw / DirectX::XM_2PI) * 4095.0f + 0.5f) & 0xFFFu;
		const uint32_t qHeight = static_cast<uint32_t>(Clamp01((heightScale - 0.25f) / 2.75f) * 255.0f + 0.5f) & 0xFFu;
		const uint32_t qWidth = static_cast<uint32_t>(Clamp01((widthScale - 0.40f) / 1.60f) * 63.0f + 0.5f) & 0x3Fu;
		const uint32_t qLean = static_cast<uint32_t>(Clamp01(stiffnessLean) * 63.0f + 0.5f) & 0x3Fu;

		DirectX::SimpleMath::Vector3 n = terrainNormal;
		if (n.LengthSquared() < 1e-5f) n = DirectX::SimpleMath::Vector3::Up;
		else n.Normalize();
		if (n.y < 0.0f) n = -n;

		const uint32_t qNx = static_cast<uint32_t>(Clamp01(n.x * 0.5f + 0.5f) * 1023.0f + 0.5f) & 0x3FFu;
		const uint32_t qNz = static_cast<uint32_t>(Clamp01(n.z * 0.5f + 0.5f) * 1023.0f + 0.5f) & 0x3FFu;
		const float bladeHash = ComputeDeterministicBladeHash(worldPos.x, worldPos.z, wrappedYaw);
		const uint32_t qHash = static_cast<uint32_t>(Clamp01(bladeHash) * 1023.0f + 0.5f) & 0x3FFu;
		const uint32_t qSpecies = static_cast<uint32_t>(species) & 0x3u;

		GrassBladeInstance out;
		out.worldPos = DirectX::XMFLOAT3(worldPos.x, worldPos.y, worldPos.z);
		out.packedTransform = qYaw | (qHeight << 12u) | (qWidth << 20u) | (qLean << 26u);
		out.packedSurface = qNx | (qNz << 10u) | (qHash << 20u) | (qSpecies << 30u);
		return out;
	}

	static float UnpackBladeHeightScaleCPU(uint32_t packedTransform)
	{
		const float t = static_cast<float>((packedTransform >> 12u) & 0xFFu) / 255.0f;
		return 0.25f + t * 2.75f;
	}

	static void UpdatePackedHeightScale(GrassBladeInstance& blade, float newHeightScale)
	{
		const uint32_t qHeight = static_cast<uint32_t>(Clamp01((newHeightScale - 0.25f) / 2.75f) * 255.0f + 0.5f) & 0xFFu;
		blade.packedTransform = (blade.packedTransform & ~(0xFFu << 12u)) | (qHeight << 12u);
	}

	static void UpdatePackedSpecies(GrassBladeInstance& blade, GrassSpecies species)
	{
		const uint32_t qSpecies = static_cast<uint32_t>(species) & 0x3u;
		blade.packedSurface = (blade.packedSurface & ~(0x3u << 30u)) | (qSpecies << 30u);
	}

	static void UpdatePackedTerrainNormal(GrassBladeInstance& blade, const DirectX::SimpleMath::Vector3& terrainNormal)
	{
		DirectX::SimpleMath::Vector3 n = terrainNormal;
		if (n.LengthSquared() < 1e-5f) n = DirectX::SimpleMath::Vector3::Up;
		else n.Normalize();
		if (n.y < 0.0f) n = -n;

		const uint32_t qNx = static_cast<uint32_t>(Clamp01(n.x * 0.5f + 0.5f) * 1023.0f + 0.5f) & 0x3FFu;
		const uint32_t qNz = static_cast<uint32_t>(Clamp01(n.z * 0.5f + 0.5f) * 1023.0f + 0.5f) & 0x3FFu;
		const uint32_t existingHighBits = blade.packedSurface & ~0xFFFFFu;
		blade.packedSurface = qNx | (qNz << 10u) | existingHighBits;
	}

	static void ExtractNormalizedFrustumPlanes(
		const DirectX::SimpleMath::Matrix& viewProj,
		DirectX::SimpleMath::Vector4 outPlanes[6])
	{
		// Gribb-Hartmann frustum plane extraction matching ActorManager::SIMDFrustumPlanes.
		const DirectX::XMVECTOR rawPlanes[6] = {
			DirectX::XMVectorSet(viewProj._14 + viewProj._11, viewProj._24 + viewProj._21, viewProj._34 + viewProj._31, viewProj._44 + viewProj._41),
			DirectX::XMVectorSet(viewProj._14 - viewProj._11, viewProj._24 - viewProj._21, viewProj._34 - viewProj._31, viewProj._44 - viewProj._41),
			DirectX::XMVectorSet(viewProj._14 + viewProj._12, viewProj._24 + viewProj._22, viewProj._34 + viewProj._32, viewProj._44 + viewProj._42),
			DirectX::XMVectorSet(viewProj._14 - viewProj._12, viewProj._24 - viewProj._22, viewProj._34 - viewProj._32, viewProj._44 - viewProj._42),
			DirectX::XMVectorSet(viewProj._13,                viewProj._23,                viewProj._33,                viewProj._43),
			DirectX::XMVectorSet(viewProj._14 - viewProj._13, viewProj._24 - viewProj._23, viewProj._34 - viewProj._33, viewProj._44 - viewProj._43)
		};

		for (int i = 0; i < 6; ++i)
		{
			DirectX::XMVECTOR normalized = DirectX::XMPlaneNormalize(rawPlanes[i]);
			DirectX::XMStoreFloat4(reinterpret_cast<DirectX::XMFLOAT4*>(&outPlanes[i]), normalized);
		}
	}

	static bool IsBoxVisibleInFrustumAndRange(
		const DirectX::BoundingBox& box,
		const DirectX::SimpleMath::Vector4 planes[6],
		const DirectX::SimpleMath::Vector3& camPos,
		float maxDistance,
		bool testFrustum)
	{
		// Closest-point squared distance from camera to chunk AABB for exact range culling.
		const float minX = box.Center.x - box.Extents.x;
		const float maxX = box.Center.x + box.Extents.x;
		const float minY = box.Center.y - box.Extents.y;
		const float maxY = box.Center.y + box.Extents.y;
		const float minZ = box.Center.z - box.Extents.z;
		const float maxZ = box.Center.z + box.Extents.z;

		const float cx = std::clamp(camPos.x, minX, maxX);
		const float cy = std::clamp(camPos.y, minY, maxY);
		const float cz = std::clamp(camPos.z, minZ, maxZ);
		const float dx = camPos.x - cx;
		const float dy = camPos.y - cy;
		const float dz = camPos.z - cz;
		if ((dx * dx + dy * dy + dz * dz) > (maxDistance * maxDistance))
		{
			return false;
		}

		if (!testFrustum) return true;

		// Positive-vertex (p-vertex) plane test: rejects AABB if its farthest corner along the plane normal is outside.
		for (int i = 0; i < 6; ++i)
		{
			const float px = (planes[i].x >= 0.0f) ? maxX : minX;
			const float py = (planes[i].y >= 0.0f) ? maxY : minY;
			const float pz = (planes[i].z >= 0.0f) ? maxZ : minZ;
			if ((planes[i].x * px + planes[i].y * py + planes[i].z * pz + planes[i].w) < 0.0f)
			{
				return false;
			}
		}
		return true;
	}

	static float PeriodicHash2D(int x, int y, int period, uint32_t seed)
	{
		int wx = ((x % period) + period) % period;
		int wy = ((y % period) + period) % period;
		uint32_t h = static_cast<uint32_t>(wx) * 374761393u + static_cast<uint32_t>(wy) * 668265263u + seed * 1442695041u;
		h = (h ^ (h >> 13u)) * 1274126177u;
		h ^= (h >> 16u);
		return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f;
	}

	static float TileableValueNoise(float u, float v, int period, uint32_t seed)
	{
		float x = u * static_cast<float>(period);
		float y = v * static_cast<float>(period);
		int x0 = static_cast<int>(std::floor(x));
		int y0 = static_cast<int>(std::floor(y));
		float fx = x - static_cast<float>(x0);
		float fy = y - static_cast<float>(y0);

		float sx = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
		float sy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);

		float n00 = PeriodicHash2D(x0, y0, period, seed);
		float n10 = PeriodicHash2D(x0 + 1, y0, period, seed);
		float n01 = PeriodicHash2D(x0, y0 + 1, period, seed);
		float n11 = PeriodicHash2D(x0 + 1, y0 + 1, period, seed);

		float nx0 = n00 + (n10 - n00) * sx;
		float nx1 = n01 + (n11 - n01) * sx;
		return nx0 + (nx1 - nx0) * sy;
	}

	static float TileableFbm(float u, float v, int basePeriod, uint32_t seed)
	{
		float total = 0.0f;
		float amplitude = 0.55f;
		float weightSum = 0.0f;
		int period = basePeriod;
		for (int oct = 0; oct < 3; ++oct)
		{
			total += TileableValueNoise(u, v, period, seed + static_cast<uint32_t>(oct) * 97u) * amplitude;
			weightSum += amplitude;
			amplitude *= 0.5f;
			period *= 2;
		}
		return (weightSum > 0.0f) ? (total / weightSum) : 0.5f;
	}

	static bool CompileShaderFromCandidates(
		const wchar_t* relPathA,
		const wchar_t* relPathB,
		const char* profile,
		Microsoft::WRL::ComPtr<ID3DBlob>& outBlob)
	{
		Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
		HRESULT hr = D3DCompileFromFile(
			relPathA, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
			"main", profile, D3DCOMPILE_ENABLE_STRICTNESS, 0,
			outBlob.ReleaseAndGetAddressOf(), errorBlob.ReleaseAndGetAddressOf()
		);
		if (FAILED(hr))
		{
			errorBlob.Reset();
			hr = D3DCompileFromFile(
				relPathB, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
				"main", profile, D3DCOMPILE_ENABLE_STRICTNESS, 0,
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

	// ==================================================================================
	// COMPONENT LIFECYCLE & SPECIES DEFAULTS
	// ==================================================================================

	FoliageComponent::FoliageComponent(Actor* owner)
		: IComponent(owner)
	{
		InitDefaultSpeciesProfiles();
	}

	void FoliageComponent::InitDefaultSpeciesProfiles()
	{
		// Species 0: Lush Emerald Meadow Grass
		m_species[0].rootColor = DirectX::SimpleMath::Vector4(0.11f, 0.30f, 0.08f, 1.0f);
		m_species[0].midColor = DirectX::SimpleMath::Vector4(0.26f, 0.52f, 0.12f, 1.0f);
		m_species[0].tipColor = DirectX::SimpleMath::Vector4(0.54f, 0.74f, 0.20f, 1.0f);
		m_species[0].accentColor = DirectX::SimpleMath::Vector4(0.95f, 0.88f, 0.45f, 1.0f);
		m_species[0].heightMultiplier = 1.0f;
		m_species[0].widthMultiplier = 1.0f;
		m_species[0].bendMultiplier = 1.0f;
		m_species[0].sssMultiplier = 1.0f;

		// Species 1: Tall Susuki Pampas Reed (Iconic Ghost of Tsushima sweeping silver-cream reed)
		m_species[1].rootColor = DirectX::SimpleMath::Vector4(0.24f, 0.30f, 0.14f, 1.0f);
		m_species[1].midColor = DirectX::SimpleMath::Vector4(0.56f, 0.58f, 0.34f, 1.0f);
		m_species[1].tipColor = DirectX::SimpleMath::Vector4(0.95f, 0.92f, 0.78f, 1.0f);
		m_species[1].accentColor = DirectX::SimpleMath::Vector4(1.0f, 0.96f, 0.85f, 1.0f);
		m_species[1].heightMultiplier = 1.85f;
		m_species[1].widthMultiplier = 0.85f;
		m_species[1].bendMultiplier = 1.32f;
		m_species[1].sssMultiplier = 1.55f;

		// Species 2: Golden Wild Autumn Grass
		m_species[2].rootColor = DirectX::SimpleMath::Vector4(0.22f, 0.22f, 0.07f, 1.0f);
		m_species[2].midColor = DirectX::SimpleMath::Vector4(0.58f, 0.48f, 0.15f, 1.0f);
		m_species[2].tipColor = DirectX::SimpleMath::Vector4(0.92f, 0.76f, 0.26f, 1.0f);
		m_species[2].accentColor = DirectX::SimpleMath::Vector4(1.0f, 0.72f, 0.34f, 1.0f);
		m_species[2].heightMultiplier = 1.35f;
		m_species[2].widthMultiplier = 1.10f;
		m_species[2].bendMultiplier = 1.15f;
		m_species[2].sssMultiplier = 1.25f;

		// Species 3: Low Groundcover / Broad Mossy Tuft
		m_species[3].rootColor = DirectX::SimpleMath::Vector4(0.07f, 0.20f, 0.06f, 1.0f);
		m_species[3].midColor = DirectX::SimpleMath::Vector4(0.16f, 0.38f, 0.10f, 1.0f);
		m_species[3].tipColor = DirectX::SimpleMath::Vector4(0.34f, 0.58f, 0.15f, 1.0f);
		m_species[3].accentColor = DirectX::SimpleMath::Vector4(0.62f, 0.80f, 0.32f, 1.0f);
		m_species[3].heightMultiplier = 0.55f;
		m_species[3].widthMultiplier = 1.75f;
		m_species[3].bendMultiplier = 0.55f;
		m_species[3].sssMultiplier = 0.65f;
	}

	void FoliageComponent::Start()
	{
		IComponent::Start();
	}

	void FoliageComponent::Update(float deltaTime)
	{
		m_timeAccumulator += deltaTime;
		if (deltaTime > 0.0f)
		{
			m_pendingTrailDeltaTime = std::min(m_pendingTrailDeltaTime + deltaTime, 0.25f);
		}
		if (m_paintCooldown > 0.0f)
		{
			m_paintCooldown -= deltaTime;
		}
	}

	// ==================================================================================
	// SPATIAL CHUNKING & BLADE MANAGEMENT
	// ==================================================================================

	uint64_t FoliageComponent::ComputeSpatialKey(float worldX, float worldZ) const
	{
		const int32_t cellX = static_cast<int32_t>(std::floor(worldX / kSpatialCellSize));
		const int32_t cellZ = static_cast<int32_t>(std::floor(worldZ / kSpatialCellSize));
		return (static_cast<uint64_t>(static_cast<uint32_t>(cellX)) << 32u) | static_cast<uint32_t>(cellZ);
	}

	void FoliageComponent::EnsureSpatialGridBuilt()
	{
		if (!m_spatialGridDirty) return;

		m_spatialGrid.clear();
		for (uint32_t i = 0; i < static_cast<uint32_t>(m_blades.size()); ++i)
		{
			const uint64_t key = ComputeSpatialKey(m_blades[i].worldPos.x, m_blades[i].worldPos.z);
			m_spatialGrid[key].push_back(i);
		}
		m_spatialGridDirty = false;
	}

	bool FoliageComponent::HasNearbyBladeWithinSpacing(float worldX, float worldZ, float minSpacingSq)
	{
		if (minSpacingSq <= 0.0001f) return false;
		EnsureSpatialGridBuilt();

		const int32_t centerCellX = static_cast<int32_t>(std::floor(worldX / kSpatialCellSize));
		const int32_t centerCellZ = static_cast<int32_t>(std::floor(worldZ / kSpatialCellSize));

		for (int32_t dz = -1; dz <= 1; ++dz)
		{
			for (int32_t dx = -1; dx <= 1; ++dx)
			{
				const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(centerCellX + dx)) << 32u)
					| static_cast<uint32_t>(centerCellZ + dz);
				auto it = m_spatialGrid.find(key);
				if (it == m_spatialGrid.end()) continue;

				for (uint32_t idx : it->second)
				{
					const GrassBladeInstance& b = m_blades[idx];
					const float ox = b.worldPos.x - worldX;
					const float oz = b.worldPos.z - worldZ;
					if ((ox * ox + oz * oz) < minSpacingSq)
					{
						return true;
					}
				}
			}
		}
		return false;
	}

	void FoliageComponent::RebuildSpatialChunks()
	{
		if (!m_chunksDirty) return;
		m_chunksDirty = false;
		m_chunks.clear();

		if (m_blades.empty()) return;

		// Bucket all blades by world-space chunk cell in O(N) so each chunk occupies a contiguous GPU slice.
		const float safeChunkSize = std::max(16.0f, m_chunkSize);
		std::unordered_map<uint64_t, std::vector<GrassBladeInstance>> buckets;
		for (const auto& blade : m_blades)
		{
			const int32_t cx = static_cast<int32_t>(std::floor(blade.worldPos.x / safeChunkSize));
			const int32_t cz = static_cast<int32_t>(std::floor(blade.worldPos.z / safeChunkSize));
			const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32u) | static_cast<uint32_t>(cz);
			buckets[key].push_back(blade);
		}

		// Compute worst-case vertical padding across all species so tall reeds never clip chunk AABBs.
		float maxSpeciesHeightMul = 1.0f;
		for (uint32_t s = 0; s < kSpeciesCount; ++s)
		{
			maxSpeciesHeightMul = std::max(maxSpeciesHeightMul, m_species[s].heightMultiplier);
		}
		const float verticalPadding = std::max(6.0f, m_maxGrassHeight * m_globalHeightScale * maxSpeciesHeightMul * 3.0f);
		const float horizontalPadding = std::max(2.0f, verticalPadding * 0.35f);

		m_blades.clear();
		m_chunks.reserve(buckets.size());

		for (auto& pair : buckets)
		{
			const auto& list = pair.second;
			if (list.empty()) continue;

			DirectX::SimpleMath::Vector3 minPt(list[0].worldPos.x, list[0].worldPos.y, list[0].worldPos.z);
			DirectX::SimpleMath::Vector3 maxPt = minPt;

			const uint32_t startIdx = static_cast<uint32_t>(m_blades.size());
			for (const auto& blade : list)
			{
				minPt.x = std::min(minPt.x, blade.worldPos.x);
				minPt.y = std::min(minPt.y, blade.worldPos.y);
				minPt.z = std::min(minPt.z, blade.worldPos.z);
				maxPt.x = std::max(maxPt.x, blade.worldPos.x);
				maxPt.y = std::max(maxPt.y, blade.worldPos.y);
				maxPt.z = std::max(maxPt.z, blade.worldPos.z);
				m_blades.push_back(blade);
			}

			minPt.x -= horizontalPadding;
			minPt.z -= horizontalPadding;
			maxPt.x += horizontalPadding;
			maxPt.y += verticalPadding;
			maxPt.z += horizontalPadding;

			GrassChunk chunk;
			DirectX::BoundingBox::CreateFromPoints(chunk.worldBounds, minPt, maxPt);
			chunk.startIndex = startIdx;
			chunk.bladeCount = static_cast<uint32_t>(list.size());
			chunk.visibleThisFrame = false;
			m_chunks.push_back(chunk);
		}

		m_spatialGridDirty = true;
		m_gpuBufferDirty = true;
	}

	void FoliageComponent::AddGrassBlade(
		const DirectX::SimpleMath::Vector3& position,
		float yawRadians,
		float heightScale,
		float widthScale,
		float stiffnessLean,
		const DirectX::SimpleMath::Vector3& terrainNormal,
		GrassSpecies species)
	{
		const uint32_t newIndex = static_cast<uint32_t>(m_blades.size());
		m_blades.push_back(PackGrassBladeInstance(position, yawRadians, heightScale, widthScale, stiffnessLean, terrainNormal, species));

		if (!m_spatialGridDirty)
		{
			m_spatialGrid[ComputeSpatialKey(position.x, position.z)].push_back(newIndex);
		}

		m_chunksDirty = true;
		m_gpuBufferDirty = true;
		m_instancesModified = true;
	}

	void FoliageComponent::ClearAll()
	{
		m_blades.clear();
		m_chunks.clear();
		m_spatialGrid.clear();
		m_spatialGridDirty = false;
		m_chunksDirty = false;
		m_gpuBufferDirty = true;
		m_instancesModified = true;
		m_hasShadowInputReady = false;
		m_lastShadowBladesSRV = nullptr;
	}

	GrassSpecies FoliageComponent::PickNaturalSpeciesForPosition(float worldX, float worldZ, float randVal) const
	{
		// Low-frequency spatial patch waves create natural Ghost of Tsushima biome pockets of tall pampas & golden wild grass.
		const float patchWave = std::sin(worldX * 0.012f + std::cos(worldZ * 0.015f) * 1.6f) * 0.5f + 0.5f;
		const float goldenWave = std::cos(worldX * 0.009f - worldZ * 0.011f) * 0.5f + 0.5f;

		if (patchWave > 0.72f && randVal < 0.58f) return GrassSpecies::TallPampas;
		if (goldenWave > 0.68f && randVal < 0.42f) return GrassSpecies::GoldenWild;
		if (randVal > 0.80f) return GrassSpecies::LowGroundcover;
		return GrassSpecies::Meadow;
	}

	void FoliageComponent::MixSpeciesAcrossField()
	{
		for (auto& blade : m_blades)
		{
			const float h = static_cast<float>((blade.packedSurface >> 20u) & 0x3FFu) / 1023.0f;
			const GrassSpecies chosen = PickNaturalSpeciesForPosition(blade.worldPos.x, blade.worldPos.z, h);
			UpdatePackedSpecies(blade, chosen);
		}
		m_gpuBufferDirty = true;
		m_instancesModified = true;
	}

	void FoliageComponent::ApplyVisualPreset(GrassPreset preset)
	{
		InitDefaultSpeciesProfiles();
		if (preset == GrassPreset::EmeraldMeadow)
		{
			m_sssColor = DirectX::SimpleMath::Vector4(0.86f, 0.96f, 0.36f, 0.65f);
			m_specularColor = DirectX::SimpleMath::Vector4(1.0f, 0.96f, 0.84f, 0.28f);
			m_globalHeightScale = 1.0f;
		}
		else if (preset == GrassPreset::GoldenPampas)
		{
			m_species[0].rootColor = DirectX::SimpleMath::Vector4(0.24f, 0.22f, 0.09f, 1.0f);
			m_species[0].midColor = DirectX::SimpleMath::Vector4(0.58f, 0.48f, 0.18f, 1.0f);
			m_species[0].tipColor = DirectX::SimpleMath::Vector4(0.94f, 0.82f, 0.42f, 1.0f);
			m_species[1].tipColor = DirectX::SimpleMath::Vector4(1.0f, 0.93f, 0.68f, 1.0f);
			m_sssColor = DirectX::SimpleMath::Vector4(1.0f, 0.88f, 0.48f, 0.85f);
			m_specularColor = DirectX::SimpleMath::Vector4(1.0f, 0.95f, 0.80f, 0.42f);
			m_globalHeightScale = 1.25f;
		}
		else
		{
			m_species[0].rootColor = DirectX::SimpleMath::Vector4(0.14f, 0.18f, 0.16f, 1.0f);
			m_species[0].midColor = DirectX::SimpleMath::Vector4(0.42f, 0.48f, 0.46f, 1.0f);
			m_species[0].tipColor = DirectX::SimpleMath::Vector4(0.88f, 0.92f, 0.90f, 1.0f);
			m_species[1].tipColor = DirectX::SimpleMath::Vector4(0.96f, 0.98f, 1.0f, 1.0f);
			m_sssColor = DirectX::SimpleMath::Vector4(0.94f, 0.98f, 1.0f, 0.80f);
			m_specularColor = DirectX::SimpleMath::Vector4(0.96f, 0.98f, 1.0f, 0.50f);
			m_globalHeightScale = 1.30f;
		}
	}

	// ==================================================================================
	// GPU RESOURCE INITIALIZATION & PROCEDURAL MESH / WIND NOISE GENERATION
	// ==================================================================================

	bool FoliageComponent::InitializeResources(ID3D11Device* device)
	{
		if (m_isInitialized) return true;

		std::vector<uint8_t> csData;
		std::vector<uint8_t> placeCsData;
		std::vector<uint8_t> trailCsData;
		std::vector<uint8_t> vsData;
		std::vector<uint8_t> shadowVsData;
		std::vector<uint8_t> psData;
		bool loadedCso = false;
		try
		{
			csData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"GrassCull_CS.cso").c_str());
			placeCsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"GrassPlace_CS.cso").c_str());
			trailCsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"GrassTrailUpdate_CS.cso").c_str());
			vsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"Foliage_VS.cso").c_str());
			shadowVsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"Foliage_Shadow_VS.cso").c_str());
			psData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"Foliage_PS.cso").c_str());
			loadedCso = true;
		}
		catch (...)
		{
			loadedCso = false;
		}

		Microsoft::WRL::ComPtr<ID3DBlob> csBlob, placeCsBlob, trailCsBlob, vsBlob, shadowVsBlob, psBlob;
		const void* csBytecode = nullptr;
		size_t csBytecodeSize = 0;
		const void* placeCsBytecode = nullptr;
		size_t placeCsBytecodeSize = 0;
		const void* trailCsBytecode = nullptr;
		size_t trailCsBytecodeSize = 0;
		const void* vsBytecode = nullptr;
		size_t vsBytecodeSize = 0;
		const void* shadowVsBytecode = nullptr;
		size_t shadowVsBytecodeSize = 0;
		const void* psBytecode = nullptr;
		size_t psBytecodeSize = 0;

		if (loadedCso)
		{
			csBytecode = csData.data();
			csBytecodeSize = csData.size();
			placeCsBytecode = placeCsData.data();
			placeCsBytecodeSize = placeCsData.size();
			trailCsBytecode = trailCsData.data();
			trailCsBytecodeSize = trailCsData.size();
			vsBytecode = vsData.data();
			vsBytecodeSize = vsData.size();
			shadowVsBytecode = shadowVsData.data();
			shadowVsBytecodeSize = shadowVsData.size();
			psBytecode = psData.data();
			psBytecodeSize = psData.size();
		}
		else
		{
			if (!CompileShaderFromCandidates(L"../External/Engine/Shaders/GrassCull_CS.hlsl", L"External/Engine/Shaders/GrassCull_CS.hlsl", "cs_5_0", csBlob)) return false;
			if (!CompileShaderFromCandidates(L"../External/Engine/Shaders/GrassPlace_CS.hlsl", L"External/Engine/Shaders/GrassPlace_CS.hlsl", "cs_5_0", placeCsBlob)) return false;
			if (!CompileShaderFromCandidates(L"../External/Engine/Shaders/GrassTrailUpdate_CS.hlsl", L"External/Engine/Shaders/GrassTrailUpdate_CS.hlsl", "cs_5_0", trailCsBlob)) return false;
			if (!CompileShaderFromCandidates(L"../External/Engine/Shaders/Foliage_VS.hlsl", L"External/Engine/Shaders/Foliage_VS.hlsl", "vs_5_0", vsBlob)) return false;
			if (!CompileShaderFromCandidates(L"../External/Engine/Shaders/Foliage_Shadow_VS.hlsl", L"External/Engine/Shaders/Foliage_Shadow_VS.hlsl", "vs_5_0", shadowVsBlob)) return false;
			if (!CompileShaderFromCandidates(L"../External/Engine/Shaders/Foliage_PS.hlsl", L"External/Engine/Shaders/Foliage_PS.hlsl", "ps_5_0", psBlob)) return false;

			csBytecode = csBlob->GetBufferPointer();
			csBytecodeSize = csBlob->GetBufferSize();
			placeCsBytecode = placeCsBlob->GetBufferPointer();
			placeCsBytecodeSize = placeCsBlob->GetBufferSize();
			trailCsBytecode = trailCsBlob->GetBufferPointer();
			trailCsBytecodeSize = trailCsBlob->GetBufferSize();
			vsBytecode = vsBlob->GetBufferPointer();
			vsBytecodeSize = vsBlob->GetBufferSize();
			shadowVsBytecode = shadowVsBlob->GetBufferPointer();
			shadowVsBytecodeSize = shadowVsBlob->GetBufferSize();
			psBytecode = psBlob->GetBufferPointer();
			psBytecodeSize = psBlob->GetBufferSize();
		}

		DX::ThrowIfFailed(device->CreateComputeShader(csBytecode, csBytecodeSize, nullptr, m_cullShader.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreateComputeShader(placeCsBytecode, placeCsBytecodeSize, nullptr, m_placeShader.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreateComputeShader(trailCsBytecode, trailCsBytecodeSize, nullptr, m_trailUpdateShader.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreateVertexShader(vsBytecode, vsBytecodeSize, nullptr, m_vertexShader.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreateVertexShader(shadowVsBytecode, shadowVsBytecodeSize, nullptr, m_shadowVertexShader.ReleaseAndGetAddressOf()));
		DX::ThrowIfFailed(device->CreatePixelShader(psBytecode, psBytecodeSize, nullptr, m_pixelShader.ReleaseAndGetAddressOf()));

		D3D11_INPUT_ELEMENT_DESC layoutDesc[] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }
		};
		DX::ThrowIfFailed(device->CreateInputLayout(layoutDesc, _countof(layoutDesc), vsBytecode, vsBytecodeSize, m_inputLayout.ReleaseAndGetAddressOf()));

		D3D11_BUFFER_DESC cbDesc = {};
		cbDesc.Usage = D3D11_USAGE_DYNAMIC;
		cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		cbDesc.ByteWidth = sizeof(CBGrassCull);
		DX::ThrowIfFailed(device->CreateBuffer(&cbDesc, nullptr, m_cullConstantBuffer.ReleaseAndGetAddressOf()));

		cbDesc.ByteWidth = sizeof(CBGrassPlace);
		DX::ThrowIfFailed(device->CreateBuffer(&cbDesc, nullptr, m_placeConstantBuffer.ReleaseAndGetAddressOf()));

		cbDesc.ByteWidth = sizeof(CBGrassTrail);
		DX::ThrowIfFailed(device->CreateBuffer(&cbDesc, nullptr, m_trailConstantBuffer.ReleaseAndGetAddressOf()));

		cbDesc.ByteWidth = sizeof(CBGrassShadow);
		DX::ThrowIfFailed(device->CreateBuffer(&cbDesc, nullptr, m_shadowConstantBuffer.ReleaseAndGetAddressOf()));

		cbDesc.ByteWidth = sizeof(CBPerFrame);
		DX::ThrowIfFailed(device->CreateBuffer(&cbDesc, nullptr, m_perFrameBuffer.ReleaseAndGetAddressOf()));

		cbDesc.ByteWidth = sizeof(CBFoliageSettings);
		DX::ThrowIfFailed(device->CreateBuffer(&cbDesc, nullptr, m_settingsBuffer.ReleaseAndGetAddressOf()));

		D3D11_SAMPLER_DESC sampDesc = {};
		sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
		sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
		sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		DX::ThrowIfFailed(device->CreateSamplerState(&sampDesc, m_samplerWrap.ReleaseAndGetAddressOf()));

		sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		DX::ThrowIfFailed(device->CreateSamplerState(&sampDesc, m_samplerClamp.ReleaseAndGetAddressOf()));

		D3D11_SAMPLER_DESC pointWrapDesc = {};
		pointWrapDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		pointWrapDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
		pointWrapDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
		pointWrapDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		DX::ThrowIfFailed(device->CreateSamplerState(&pointWrapDesc, m_samplerPointWrap.ReleaseAndGetAddressOf()));

		D3D11_SAMPLER_DESC shadowSampDesc = {};
		shadowSampDesc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
		shadowSampDesc.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
		shadowSampDesc.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
		shadowSampDesc.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
		shadowSampDesc.BorderColor[0] = 1.0f;
		shadowSampDesc.BorderColor[1] = 1.0f;
		shadowSampDesc.BorderColor[2] = 1.0f;
		shadowSampDesc.BorderColor[3] = 1.0f;
		shadowSampDesc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
		DX::ThrowIfFailed(device->CreateSamplerState(&shadowSampDesc, m_shadowSampler.ReleaseAndGetAddressOf()));

		D3D11_RASTERIZER_DESC rastDesc = {};
		rastDesc.FillMode = D3D11_FILL_SOLID;
		rastDesc.CullMode = D3D11_CULL_NONE;
		rastDesc.FrontCounterClockwise = FALSE;
		rastDesc.DepthClipEnable = TRUE;
		DX::ThrowIfFailed(device->CreateRasterizerState(&rastDesc, m_rasterizerState.ReleaseAndGetAddressOf()));

		D3D11_DEPTH_STENCIL_DESC depthDesc = {};
		depthDesc.DepthEnable = TRUE;
		depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
		DX::ThrowIfFailed(device->CreateDepthStencilState(&depthDesc, m_depthStencilState.ReleaseAndGetAddressOf()));

		BuildBladeLodMeshes(device);
		BuildProceduralWindTexture(device);
		BuildVoronoiClumpTexture(device);

		// Allocate ping-pong 512x512 R16G16B16A16F textures for persistent world-space deformation trails.
		D3D11_TEXTURE2D_DESC trailTexDesc = {};
		trailTexDesc.Width = kTrailResolution;
		trailTexDesc.Height = kTrailResolution;
		trailTexDesc.MipLevels = 1;
		trailTexDesc.ArraySize = 1;
		trailTexDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		trailTexDesc.SampleDesc.Count = 1;
		trailTexDesc.Usage = D3D11_USAGE_DEFAULT;
		trailTexDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		for (int t = 0; t < 2; ++t)
		{
			DX::ThrowIfFailed(device->CreateTexture2D(&trailTexDesc, nullptr, m_trailTex[t].ReleaseAndGetAddressOf()));
			DX::ThrowIfFailed(device->CreateShaderResourceView(m_trailTex[t].Get(), nullptr, m_trailSRV[t].ReleaseAndGetAddressOf()));
			DX::ThrowIfFailed(device->CreateUnorderedAccessView(m_trailTex[t].Get(), nullptr, m_trailUAV[t].ReleaseAndGetAddressOf()));
		}

		D3D11_BUFFER_DESC interactorBufDesc = {};
		interactorBufDesc.Usage = D3D11_USAGE_DYNAMIC;
		interactorBufDesc.ByteWidth = sizeof(GrassInteractorGPU) * kMaxTrailInteractors;
		interactorBufDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		interactorBufDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		interactorBufDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		interactorBufDesc.StructureByteStride = sizeof(GrassInteractorGPU);
		DX::ThrowIfFailed(device->CreateBuffer(&interactorBufDesc, nullptr, m_interactorBuffer.ReleaseAndGetAddressOf()));

		D3D11_SHADER_RESOURCE_VIEW_DESC interactorSrvDesc = {};
		interactorSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
		interactorSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		interactorSrvDesc.Buffer.FirstElement = 0;
		interactorSrvDesc.Buffer.NumElements = kMaxTrailInteractors;
		DX::ThrowIfFailed(device->CreateShaderResourceView(m_interactorBuffer.Get(), &interactorSrvDesc, m_interactorSRV.ReleaseAndGetAddressOf()));
		m_trailInitialized = false;
		m_trailReadIdx = 0u;

		for (uint32_t lod = 0; lod < kLodCount; ++lod)
		{
			uint32_t initialArgs[5] = { m_lodIndexCount[lod], 0u, 0u, 0u, 0u };
			D3D11_BUFFER_DESC argsDesc = {};
			argsDesc.ByteWidth = sizeof(initialArgs);
			argsDesc.Usage = D3D11_USAGE_DEFAULT;
			argsDesc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
			D3D11_SUBRESOURCE_DATA initData = { initialArgs, 0, 0 };
			DX::ThrowIfFailed(device->CreateBuffer(&argsDesc, &initData, m_lodIndirectArgs[lod].ReleaseAndGetAddressOf()));
		}

#if HEIN_WITH_EDITOR
		D3D11_BUFFER_DESC stageDesc = {};
		stageDesc.ByteWidth = sizeof(uint32_t) * kLodCount;
		stageDesc.Usage = D3D11_USAGE_STAGING;
		stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		for (uint32_t s = 0; s < kTelemetryRingCount; ++s)
		{
			DX::ThrowIfFailed(device->CreateBuffer(&stageDesc, nullptr, m_telemetryStaging[s].ReleaseAndGetAddressOf()));
			m_telemetryPending[s] = false;
		}
#endif

		m_isInitialized = true;
		return true;
	}

	void FoliageComponent::BuildBladeLodMeshes(ID3D11Device* device)
	{
		// 3-Tier Procedural Pointed-Tip Blade Meshes (LOD0: 5-seg near, LOD1: 3-seg mid, LOD2: 1-tri far)
		const int segmentCounts[kLodCount] = { 5, 3, 1 };

		for (uint32_t lod = 0; lod < kLodCount; ++lod)
		{
			const int numSegs = segmentCounts[lod];
			std::vector<GrassBladeVertex> vertices;
			std::vector<uint32_t> indices;
			vertices.reserve(static_cast<size_t>(numSegs * 2 + 1));
			indices.reserve(static_cast<size_t>((numSegs - 1) * 6 + 3));

			for (int row = 0; row < numSegs; ++row)
			{
				const float heightT = static_cast<float>(row) / static_cast<float>(numSegs);
				vertices.push_back({ -1.0f, heightT, 0.0f });
				vertices.push_back({  1.0f, heightT, 1.0f });
			}

			const uint32_t tipIndex = static_cast<uint32_t>(vertices.size());
			vertices.push_back({ 0.0f, 1.0f, 0.5f });

			for (int row = 0; row < numSegs - 1; ++row)
			{
				const uint32_t base = static_cast<uint32_t>(row * 2);
				indices.push_back(base + 0);
				indices.push_back(base + 2);
				indices.push_back(base + 1);
				indices.push_back(base + 1);
				indices.push_back(base + 2);
				indices.push_back(base + 3);
			}

			const uint32_t topRowBase = static_cast<uint32_t>((numSegs - 1) * 2);
			indices.push_back(topRowBase + 0);
			indices.push_back(tipIndex);
			indices.push_back(topRowBase + 1);

			m_lodIndexCount[lod] = static_cast<uint32_t>(indices.size());

			D3D11_BUFFER_DESC vbDesc = {};
			vbDesc.Usage = D3D11_USAGE_IMMUTABLE;
			vbDesc.ByteWidth = static_cast<UINT>(sizeof(GrassBladeVertex) * vertices.size());
			vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
			D3D11_SUBRESOURCE_DATA vbInit = { vertices.data(), 0, 0 };
			DX::ThrowIfFailed(device->CreateBuffer(&vbDesc, &vbInit, m_lodMeshVB[lod].ReleaseAndGetAddressOf()));

			D3D11_BUFFER_DESC ibDesc = {};
			ibDesc.Usage = D3D11_USAGE_IMMUTABLE;
			ibDesc.ByteWidth = static_cast<UINT>(sizeof(uint32_t) * indices.size());
			ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
			D3D11_SUBRESOURCE_DATA ibInit = { indices.data(), 0, 0 };
			DX::ThrowIfFailed(device->CreateBuffer(&ibDesc, &ibInit, m_lodMeshIB[lod].ReleaseAndGetAddressOf()));
		}
	}

	void FoliageComponent::BuildProceduralWindTexture(ID3D11Device* device)
	{
		constexpr int kSize = 256;
		std::vector<uint32_t> pixels(static_cast<size_t>(kSize) * kSize);

		for (int y = 0; y < kSize; ++y)
		{
			const float v = static_cast<float>(y) / static_cast<float>(kSize);
			for (int x = 0; x < kSize; ++x)
			{
				const float u = static_cast<float>(x) / static_cast<float>(kSize);
				const float gust = Clamp01(TileableFbm(u, v, 4, 101u));
				const float swirl = Clamp01(TileableFbm(u + 0.37f, v + 0.61f, 4, 307u));
				const float detail = Clamp01(TileableFbm(u, v, 8, 733u));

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

		Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
		DX::ThrowIfFailed(device->CreateTexture2D(&texDesc, &subData, tex.GetAddressOf()));
		DX::ThrowIfFailed(device->CreateShaderResourceView(tex.Get(), nullptr, m_windNoiseSRV.ReleaseAndGetAddressOf()));
	}

	void FoliageComponent::BuildVoronoiClumpTexture(ID3D11Device* device)
	{
		// Pre-bake a seamless periodic 8x8 Voronoi clump map (256x256 RGBA8) so Foliage_VS replaces
		// its per-vertex 9-cell loop with a single Point-Wrap texture fetch.
		constexpr int kSize = 256;
		constexpr int kCells = 8;
		std::vector<uint32_t> pixels(static_cast<size_t>(kSize) * kSize);

		for (int y = 0; y < kSize; ++y)
		{
			const float fy = (static_cast<float>(y) + 0.5f) / static_cast<float>(kSize) * static_cast<float>(kCells);
			const int baseY = static_cast<int>(std::floor(fy));
			const float fracY = fy - static_cast<float>(baseY);

			for (int x = 0; x < kSize; ++x)
			{
				const float fx = (static_cast<float>(x) + 0.5f) / static_cast<float>(kSize) * static_cast<float>(kCells);
				const int baseX = static_cast<int>(std::floor(fx));
				const float fracX = fx - static_cast<float>(baseX);

				float minDistSq = 100.0f;
				int bestCellX = 0;
				int bestCellY = 0;
				float bestOffX = 0.0f;
				float bestOffY = 0.0f;

				for (int dy = -1; dy <= 1; ++dy)
				{
					for (int dx = -1; dx <= 1; ++dx)
					{
						const int wrappedX = ((baseX + dx) % kCells + kCells) % kCells;
						const int wrappedY = ((baseY + dy) % kCells + kCells) % kCells;
						const float jx = PeriodicHash2D(wrappedX, wrappedY, kCells, 503u);
						const float jy = PeriodicHash2D(wrappedX, wrappedY, kCells, 911u);
						const float diffX = static_cast<float>(dx) + jx - fracX;
						const float diffY = static_cast<float>(dy) + jy - fracY;
						const float dSq = diffX * diffX + diffY * diffY;
						if (dSq < minDistSq)
						{
							minDistSq = dSq;
							bestCellX = wrappedX;
							bestCellY = wrappedY;
							bestOffX = -diffX; // Points outward from clump center toward this texel
							bestOffY = -diffY;
						}
					}
				}

				const float clumpAngle01 = PeriodicHash2D(bestCellX, bestCellY, kCells, 1423u);
				const float clumpHeight01 = PeriodicHash2D(bestCellX, bestCellY, kCells, 2137u);
				const float clumpColor01 = PeriodicHash2D(bestCellX, bestCellY, kCells, 3571u);

				float outAngle = std::atan2(bestOffY, bestOffX);
				if (outAngle < 0.0f) outAngle += DirectX::XM_2PI;
				const float outwardAngle01 = Clamp01(outAngle / DirectX::XM_2PI);

				const uint8_t r = static_cast<uint8_t>(Clamp01(clumpAngle01) * 255.0f + 0.5f);
				const uint8_t g = static_cast<uint8_t>(Clamp01(clumpHeight01) * 255.0f + 0.5f);
				const uint8_t b = static_cast<uint8_t>(Clamp01(clumpColor01) * 255.0f + 0.5f);
				const uint8_t a = static_cast<uint8_t>(outwardAngle01 * 255.0f + 0.5f);
				pixels[static_cast<size_t>(y) * kSize + x] = (static_cast<uint32_t>(a) << 24u)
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

		Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
		DX::ThrowIfFailed(device->CreateTexture2D(&texDesc, &subData, tex.GetAddressOf()));
		DX::ThrowIfFailed(device->CreateShaderResourceView(tex.Get(), nullptr, m_clumpMapSRV.ReleaseAndGetAddressOf()));
	}

	void FoliageComponent::UpdatePersistentTrail(
		ID3D11DeviceContext* context,
		GameContext& gameContext,
		const DirectX::SimpleMath::Vector3& focusPos)
	{
		if (!m_enablePersistentTrail || !m_trailUpdateShader || !m_trailSRV[0] || !m_trailUAV[1]) return;

		// Advance trail reprojection and exponential recovery at most once per simulation tick
		// so Split View (Scene View + Game View) never double-decays trails within the same frame.
		const bool needsReset = !m_trailInitialized;
		if (!needsReset && m_pendingTrailDeltaTime <= 0.0f) return;

		const float dt = m_pendingTrailDeltaTime;
		m_pendingTrailDeltaTime = 0.0f;

		const float worldSize = std::max(16.0f, m_trailWorldSize);
		const float texelSize = worldSize / static_cast<float>(kTrailResolution);
		const float newOriginX = std::floor(focusPos.x / texelSize) * texelSize;
		const float newOriginZ = std::floor(focusPos.z / texelSize) * texelSize;

		int32_t shiftX = 0;
		int32_t shiftY = 0;
		if (!needsReset)
		{
			shiftX = static_cast<int32_t>(std::lround((newOriginX - m_trailOriginX) / texelSize));
			shiftY = static_cast<int32_t>(std::lround((newOriginZ - m_trailOriginZ) / texelSize));
		}
		m_trailOriginX = newOriginX;
		m_trailOriginZ = newOriginZ;
		m_trailInitialized = true;

		// Collect up to 128 active generic GrassInteractorComponents overlapping the trail window.
		std::vector<GrassInteractorGPU> interactors;
		interactors.reserve(32);
		const float halfWindow = worldSize * 0.5f;
		if (gameContext.actorManager != nullptr)
		{
			for (const auto& pair : gameContext.actorManager->GetAllActors())
			{
				Actor* actor = pair.second.get();
				if (!actor || !actor->IsActive()) continue;
				GrassInteractorComponent* interactor = actor->GetComponent<GrassInteractorComponent>();
				if (!interactor || !interactor->IsEnabled()) continue;

				const DirectX::SimpleMath::Vector3 pos = interactor->GetInteractionWorldPosition();
				const float radius = interactor->GetRadius();
				if (std::abs(pos.x - newOriginX) > (halfWindow + radius) ||
					std::abs(pos.z - newOriginZ) > (halfWindow + radius))
				{
					continue;
				}

				const DirectX::SimpleMath::Vector3 vel = interactor->GetHorizontalVelocity() * interactor->GetVelocityInfluence();
				GrassInteractorGPU gpu = {};
				gpu.posAndRadius = DirectX::SimpleMath::Vector4(pos.x, pos.y, pos.z, radius);
				gpu.velAndStrength = DirectX::SimpleMath::Vector4(vel.x, 0.0f, vel.z, interactor->GetBendStrength());
				interactors.push_back(gpu);
				if (interactors.size() >= kMaxTrailInteractors) break;
			}
		}

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (!interactors.empty() && SUCCEEDED(context->Map(m_interactorBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			std::memcpy(mapped.pData, interactors.data(), sizeof(GrassInteractorGPU) * interactors.size());
			context->Unmap(m_interactorBuffer.Get(), 0);
		}

		if (SUCCEEDED(context->Map(m_trailConstantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			auto* cb = static_cast<CBGrassTrail*>(mapped.pData);
			cb->trailOriginAndSize = DirectX::SimpleMath::Vector4(newOriginX, newOriginZ, worldSize, static_cast<float>(kTrailResolution));
			cb->decayParams = DirectX::SimpleMath::Vector4(dt, m_trailRecoveryRate, 0.0f, needsReset ? 1.0f : 0.0f);
			cb->texelShiftX = shiftX;
			cb->texelShiftY = shiftY;
			cb->interactorCount = static_cast<uint32_t>(interactors.size());
			cb->pad0 = 0u;
			context->Unmap(m_trailConstantBuffer.Get(), 0);
		}

		const uint32_t writeIdx = 1u - m_trailReadIdx;
		ID3D11Buffer* cbs[] = { m_trailConstantBuffer.Get() };
		ID3D11ShaderResourceView* srvs[] = { m_interactorSRV.Get(), m_trailSRV[m_trailReadIdx].Get() };
		ID3D11UnorderedAccessView* uavs[] = { m_trailUAV[writeIdx].Get() };

		context->CSSetShader(m_trailUpdateShader.Get(), nullptr, 0);
		context->CSSetConstantBuffers(0, 1, cbs);
		context->CSSetShaderResources(0, 2, srvs);
		context->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);

		const uint32_t groups = (kTrailResolution + 15u) / 16u;
		context->Dispatch(groups, groups, 1u);

		ID3D11UnorderedAccessView* nullUavs[1] = { nullptr };
		ID3D11ShaderResourceView* nullSrvs[2] = { nullptr, nullptr };
		context->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
		context->CSSetShaderResources(0, 2, nullSrvs);
		context->CSSetShader(nullptr, nullptr, 0);

		m_trailReadIdx = writeIdx;
	}

	void FoliageComponent::SyncTerrainColorMap(ID3D11Device* device, TerrainComponent* terrain)
	{
		if (terrain == nullptr) return;
		const std::wstring& colorMapPath = terrain->GetColorMapFilename();
		if (colorMapPath.empty() || colorMapPath == m_loadedColorMapPath) return;

		if (LoadTexture(device, colorMapPath, m_colorMapSRV))
		{
			m_loadedColorMapPath = colorMapPath;
		}
	}

	void FoliageComponent::EnsureLodVisibleBuffers(ID3D11Device* device, uint32_t requiredCapacity)
	{
		if (requiredCapacity == 0u) return;
		if (m_lodVisibleBuffer[0] != nullptr && m_lodVisibleCapacity >= requiredCapacity) return;

		m_lodVisibleCapacity = requiredCapacity;
		for (uint32_t lod = 0; lod < kLodCount; ++lod)
		{
			D3D11_BUFFER_DESC visDesc = {};
			visDesc.ByteWidth = sizeof(uint32_t) * m_lodVisibleCapacity;
			visDesc.Usage = D3D11_USAGE_DEFAULT;
			visDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			visDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			visDesc.StructureByteStride = sizeof(uint32_t);
			DX::ThrowIfFailed(device->CreateBuffer(&visDesc, nullptr, m_lodVisibleBuffer[lod].ReleaseAndGetAddressOf()));

			D3D11_SHADER_RESOURCE_VIEW_DESC visSrvDesc = {};
			visSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
			visSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			visSrvDesc.Buffer.FirstElement = 0;
			visSrvDesc.Buffer.NumElements = m_lodVisibleCapacity;
			DX::ThrowIfFailed(device->CreateShaderResourceView(m_lodVisibleBuffer[lod].Get(), &visSrvDesc, m_lodVisibleSRV[lod].ReleaseAndGetAddressOf()));

			D3D11_UNORDERED_ACCESS_VIEW_DESC visUavDesc = {};
			visUavDesc.Format = DXGI_FORMAT_UNKNOWN;
			visUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
			visUavDesc.Buffer.FirstElement = 0;
			visUavDesc.Buffer.NumElements = m_lodVisibleCapacity;
			visUavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
			DX::ThrowIfFailed(device->CreateUnorderedAccessView(m_lodVisibleBuffer[lod].Get(), &visUavDesc, m_lodVisibleUAV[lod].ReleaseAndGetAddressOf()));
		}
	}

	void FoliageComponent::EnsureProceduralGpuBuffers(ID3D11Device* device, uint32_t requiredCapacity)
	{
		const uint32_t clampedCap = std::clamp(requiredCapacity, 16384u, 1048576u);
		if (m_proceduralBladesBuffer != nullptr && m_proceduralPoolCapacity >= clampedCap && m_proceduralCounterUAV != nullptr)
		{
			EnsureLodVisibleBuffers(device, clampedCap);
			return;
		}

		m_proceduralPoolCapacity = clampedCap;

		D3D11_BUFFER_DESC bladeDesc = {};
		bladeDesc.ByteWidth = sizeof(GrassBladeInstance) * m_proceduralPoolCapacity;
		bladeDesc.Usage = D3D11_USAGE_DEFAULT;
		bladeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		bladeDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		bladeDesc.StructureByteStride = sizeof(GrassBladeInstance);
		DX::ThrowIfFailed(device->CreateBuffer(&bladeDesc, nullptr, m_proceduralBladesBuffer.ReleaseAndGetAddressOf()));

		D3D11_SHADER_RESOURCE_VIEW_DESC bladeSrvDesc = {};
		bladeSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
		bladeSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		bladeSrvDesc.Buffer.FirstElement = 0;
		bladeSrvDesc.Buffer.NumElements = m_proceduralPoolCapacity;
		DX::ThrowIfFailed(device->CreateShaderResourceView(m_proceduralBladesBuffer.Get(), &bladeSrvDesc, m_proceduralBladesSRV.ReleaseAndGetAddressOf()));

		D3D11_UNORDERED_ACCESS_VIEW_DESC bladeUavDesc = {};
		bladeUavDesc.Format = DXGI_FORMAT_UNKNOWN;
		bladeUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		bladeUavDesc.Buffer.FirstElement = 0;
		bladeUavDesc.Buffer.NumElements = m_proceduralPoolCapacity;
		DX::ThrowIfFailed(device->CreateUnorderedAccessView(m_proceduralBladesBuffer.Get(), &bladeUavDesc, m_proceduralBladesUAV.ReleaseAndGetAddressOf()));

		if (!m_proceduralCounterBuffer)
		{
			D3D11_BUFFER_DESC counterDesc = {};
			counterDesc.ByteWidth = sizeof(uint32_t);
			counterDesc.Usage = D3D11_USAGE_DEFAULT;
			counterDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
			counterDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
			DX::ThrowIfFailed(device->CreateBuffer(&counterDesc, nullptr, m_proceduralCounterBuffer.ReleaseAndGetAddressOf()));

			D3D11_UNORDERED_ACCESS_VIEW_DESC counterUavDesc = {};
			counterUavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
			counterUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
			counterUavDesc.Buffer.FirstElement = 0;
			counterUavDesc.Buffer.NumElements = 1;
			counterUavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
			DX::ThrowIfFailed(device->CreateUnorderedAccessView(m_proceduralCounterBuffer.Get(), &counterUavDesc, m_proceduralCounterUAV.ReleaseAndGetAddressOf()));
		}

		EnsureLodVisibleBuffers(device, m_proceduralPoolCapacity);
	}

	void FoliageComponent::UploadBladeBufferToGPU(ID3D11Device* device)
	{
		RebuildSpatialChunks();
		if (!m_gpuBufferDirty) return;
		m_gpuBufferDirty = false;

		const uint32_t bladeCount = static_cast<uint32_t>(m_blades.size());
		if (bladeCount == 0)
		{
			m_allBladesBuffer.Reset();
			m_allBladesSRV.Reset();
			m_gpuBladeCapacity = 0;
			return;
		}

		const uint32_t targetCapacity = m_brushActive
			? std::max(bladeCount, std::max(256u, (bladeCount * 3u) / 2u))
			: bladeCount;

		if (m_allBladesBuffer == nullptr || m_gpuBladeCapacity < bladeCount)
		{
			m_gpuBladeCapacity = targetCapacity;

			D3D11_BUFFER_DESC bladeDesc = {};
			bladeDesc.ByteWidth = sizeof(GrassBladeInstance) * m_gpuBladeCapacity;
			bladeDesc.Usage = D3D11_USAGE_DEFAULT;
			bladeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			bladeDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			bladeDesc.StructureByteStride = sizeof(GrassBladeInstance);
			DX::ThrowIfFailed(device->CreateBuffer(&bladeDesc, nullptr, m_allBladesBuffer.ReleaseAndGetAddressOf()));

			D3D11_SHADER_RESOURCE_VIEW_DESC bladeSrvDesc = {};
			bladeSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
			bladeSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			bladeSrvDesc.Buffer.FirstElement = 0;
			bladeSrvDesc.Buffer.NumElements = m_gpuBladeCapacity;
			DX::ThrowIfFailed(device->CreateShaderResourceView(m_allBladesBuffer.Get(), &bladeSrvDesc, m_allBladesSRV.ReleaseAndGetAddressOf()));
		}

		EnsureLodVisibleBuffers(device, m_gpuBladeCapacity);

		Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediateContext;
		device->GetImmediateContext(immediateContext.GetAddressOf());
		if (immediateContext)
		{
			D3D11_BOX updateBox = {};
			updateBox.left = 0;
			updateBox.right = sizeof(GrassBladeInstance) * bladeCount;
			updateBox.top = 0;
			updateBox.bottom = 1;
			updateBox.front = 0;
			updateBox.back = 1;
			immediateContext->UpdateSubresource(m_allBladesBuffer.Get(), 0, &updateBox, m_blades.data(), 0, 0);
		}
	}

	bool FoliageComponent::LoadTexture(ID3D11Device* device, const std::wstring& path, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv)
	{
		if (path.empty()) return false;

		if (HEIN::TryLoadCachedTextureFile(device, path, outSrv.ReleaseAndGetAddressOf()))
		{
			return true;
		}

		const std::wstring filenameOnly = std::filesystem::path(path).filename().wstring();
		std::vector<std::wstring> candidates = {
			AssetRegistry::ResolvePathW(path),
			path
		};
		if (!filenameOnly.empty())
		{
			candidates.push_back(AssetRegistry::ResolvePathW(L"Resources/Textures/" + filenameOnly));
		}

		for (const auto& testPath : candidates)
		{
			if (HEIN::TryLoadCachedTextureFile(device, testPath, outSrv.ReleaseAndGetAddressOf()))
			{
				return true;
			}
			HRESULT hr = DirectX::CreateDDSTextureFromFile(device, testPath.c_str(), nullptr, outSrv.ReleaseAndGetAddressOf());
			if (SUCCEEDED(hr)) return true;

			hr = DirectX::CreateWICTextureFromFile(device, testPath.c_str(), nullptr, outSrv.ReleaseAndGetAddressOf());
			if (SUCCEEDED(hr)) return true;
		}
		return false;
	}

	// ==================================================================================
	// CORE 2-LEVEL HIERARCHICAL CHUNK + GPU INDIRECT RENDERING LOOP
	// ==================================================================================

	void FoliageComponent::Draw(
		GameContext& gameContext,
		const DirectX::SimpleMath::Matrix& /*world*/,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj)
	{
		m_cachedView = view;
		m_cachedProj = proj;
		if (gameContext.isSceneViewPass)
		{
			m_sceneViewMatrix = view;
			m_sceneProjMatrix = proj;
			m_hasSceneViewMatrices = true;
		}

		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();

		UINT numVp = 1;
		context->RSGetViewports(&numVp, &m_cachedViewport);

		if (!InitializeResources(device)) return;

		TerrainComponent* terrain = FindTerrain(gameContext);
		SyncTerrainColorMap(device, terrain);

		const bool useProceduralTiles = (m_placementMode == PlacementMode::ProceduralGpuTiles);
		if (useProceduralTiles)
		{
			if (terrain == nullptr || terrain->GetHeightNormalSRV() == nullptr || !m_placeShader)
			{
				return;
			}
			EnsureProceduralGpuBuffers(device, static_cast<uint32_t>(std::max(16384, m_maxProceduralBlades)));
		}
		else
		{
			if (m_blades.empty()) return;
			UploadBladeBufferToGPU(device);
			if (!m_allBladesSRV || m_chunks.empty()) return;
		}

		DirectX::SimpleMath::Matrix activeCamWorld = DirectX::SimpleMath::Matrix::Identity;
		if (std::abs(view.Determinant()) >= 1e-6f) activeCamWorld = view.Invert();
		const DirectX::SimpleMath::Vector3 activeCamPos = activeCamWorld.Translation();

		DirectX::SimpleMath::Matrix cullingView = view;
		DirectX::SimpleMath::Matrix cullingProj = proj;
		if (m_cullToMainCamera && gameContext.mainCamera != nullptr)
		{
			cullingView = gameContext.mainCamera->GetView();
			const D3D11_VIEWPORT vp = (gameContext.gameViewport.Height > 10.0f)
				? gameContext.gameViewport
				: gameContext.deviceResources.GetScreenViewport();
			const float aspect = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : (1280.0f / 720.0f);
			float fov = gameContext.mainCamera->GetFov();
			if (fov <= 0.0f) fov = DirectX::XM_PI / 4.0f;
			cullingProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(fov, aspect, 0.1f, 5000.0f);
		}

		DirectX::SimpleMath::Matrix cullCamWorld = DirectX::SimpleMath::Matrix::Identity;
		if (std::abs(cullingView.Determinant()) >= 1e-6f) cullCamWorld = cullingView.Invert();
		DirectX::SimpleMath::Vector3 cullCamPos = cullCamWorld.Translation();

		DirectX::SimpleMath::Vector4 frustumPlanes[6];
		if (m_freezeFrustum)
		{
			for (int i = 0; i < 6; ++i) frustumPlanes[i] = m_frozenPlanes[i];
			cullCamPos = m_frozenCameraPos;
		}
		else
		{
			ExtractNormalizedFrustumPlanes(cullingView * cullingProj, frustumPlanes);
			for (int i = 0; i < 6; ++i) m_frozenPlanes[i] = frustumPlanes[i];
			m_frozenCameraPos = cullCamPos;
		}

		float maxSpeciesHeightMul = 1.0f;
		for (uint32_t s = 0; s < kSpeciesCount; ++s)
		{
			maxSpeciesHeightMul = std::max(maxSpeciesHeightMul, m_species[s].heightMultiplier);
		}
		const float effectiveGrassHeight = std::max(0.1f, m_maxGrassHeight * m_globalHeightScale);
		const float cullRadius = std::max(3.0f, effectiveGrassHeight * maxSpeciesHeightMul * 2.5f);
		const float lod0Dist = std::min(m_lod0Distance, m_lodSwitchDistance);
		const float lod1Dist = std::max(m_lod0Distance, m_lodSwitchDistance);

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		ID3D11ShaderResourceView* activeBladesSRV = m_allBladesSRV.Get();
		uint32_t visibleDispatchCount = 0u;

		if (useProceduralTiles)
		{
			// ------------------------------------------------------------------
			// STAGE 1 & 2 (GPU PROCEDURAL TILES): WORLD-LOCKED TILE PLACEMENT + 3-TIER LOD
			// ------------------------------------------------------------------
			activeBladesSRV = m_proceduralBladesSRV.Get();

			DirectX::SimpleMath::Matrix terrainWorld = DirectX::SimpleMath::Matrix::Identity;
			if (terrain->GetOwner())
			{
				if (TransformComponent* tt = terrain->GetOwner()->GetComponent<TransformComponent>())
				{
					terrainWorld = tt->GetWorldMatrix();
				}
			}
			DirectX::SimpleMath::Matrix invTerrainWorld = (std::abs(terrainWorld.Determinant()) >= 1e-6f)
				? terrainWorld.Invert()
				: DirectX::SimpleMath::Matrix::Identity;

			const float terLocalW = static_cast<float>(terrain->GetTerrainWidth());
			const float terLocalH = static_cast<float>(terrain->GetTerrainHeight());
			const float halfW = terLocalW * 0.5f;
			const float halfH = terLocalH * 0.5f;
			const float minLocalY = terrain->GetMinLocalHeight();
			const float maxLocalY = terrain->GetMaxLocalHeight();

			// Compute conservative terrain world-space AABB from its 8 local corners.
			DirectX::SimpleMath::Vector3 terWorldMin(FLT_MAX, FLT_MAX, FLT_MAX);
			DirectX::SimpleMath::Vector3 terWorldMax(-FLT_MAX, -FLT_MAX, -FLT_MAX);
			const float cx[2] = { -halfW, halfW };
			const float cy[2] = { minLocalY, maxLocalY };
			const float cz[2] = { -halfH, halfH };
			for (int ix = 0; ix < 2; ++ix)
			{
				for (int iy = 0; iy < 2; ++iy)
				{
					for (int iz = 0; iz < 2; ++iz)
					{
						const DirectX::SimpleMath::Vector3 wp = DirectX::SimpleMath::Vector3::Transform(
							DirectX::SimpleMath::Vector3(cx[ix], cy[iy], cz[iz]), terrainWorld
						);
						terWorldMin = DirectX::SimpleMath::Vector3::Min(terWorldMin, wp);
						terWorldMax = DirectX::SimpleMath::Vector3::Max(terWorldMax, wp);
					}
				}
			}

			const float tileSize = std::max(8.0f, m_proceduralTileSize);
			const float searchMinX = std::max(terWorldMin.x, cullCamPos.x - m_maxRenderDistance);
			const float searchMaxX = std::min(terWorldMax.x, cullCamPos.x + m_maxRenderDistance);
			const float searchMinZ = std::max(terWorldMin.z, cullCamPos.z - m_maxRenderDistance);
			const float searchMaxZ = std::min(terWorldMax.z, cullCamPos.z + m_maxRenderDistance);

			const int32_t minTileX = static_cast<int32_t>(std::floor(searchMinX / tileSize));
			const int32_t maxTileX = static_cast<int32_t>(std::floor(searchMaxX / tileSize));
			const int32_t minTileZ = static_cast<int32_t>(std::floor(searchMinZ / tileSize));
			const int32_t maxTileZ = static_cast<int32_t>(std::floor(searchMaxZ / tileSize));

			const float boxCenterY = 0.5f * (terWorldMin.y + terWorldMax.y + cullRadius);
			const float boxExtentY = std::max(4.0f, 0.5f * (terWorldMax.y - terWorldMin.y + cullRadius));

			struct VisibleProceduralTile
			{
				int32_t tileX;
				int32_t tileZ;
				float distSq;
				DirectX::BoundingBox bounds;
			};
			std::vector<VisibleProceduralTile> visibleTiles;

			if (searchMinX <= searchMaxX && searchMinZ <= searchMaxZ)
			{
				for (int32_t tz = minTileZ; tz <= maxTileZ; ++tz)
				{
					for (int32_t tx = minTileX; tx <= maxTileX; ++tx)
					{
						const float tileCenterX = (static_cast<float>(tx) + 0.5f) * tileSize;
						const float tileCenterZ = (static_cast<float>(tz) + 0.5f) * tileSize;
						DirectX::BoundingBox tileBox(
							DirectX::XMFLOAT3(tileCenterX, boxCenterY, tileCenterZ),
							DirectX::XMFLOAT3(tileSize * 0.5f + cullRadius, boxExtentY, tileSize * 0.5f + cullRadius)
						);
						if (!IsBoxVisibleInFrustumAndRange(tileBox, frustumPlanes, cullCamPos, m_maxRenderDistance, m_enableFrustumCulling))
						{
							continue;
						}
						const float dx = tileCenterX - cullCamPos.x;
						const float dz = tileCenterZ - cullCamPos.z;
						visibleTiles.push_back({ tx, tz, dx * dx + dz * dz, tileBox });
					}
				}
			}

			// Sort tiles near-to-far so if the GPU blade budget is reached, near foreground grass always wins.
			std::sort(visibleTiles.begin(), visibleTiles.end(),
				[](const VisibleProceduralTile& a, const VisibleProceduralTile& b) { return a.distSq < b.distSq; });
			visibleDispatchCount = static_cast<uint32_t>(visibleTiles.size());

#if HEIN_WITH_EDITOR
			m_lastVisibleChunkCount = visibleDispatchCount;
			m_lastVisibleChunkBladeCount = m_proceduralPoolCapacity;
			if (m_showChunkBounds && gameContext.isSceneViewPass && gameContext.debugRenderer != nullptr)
			{
				gameContext.debugRenderer->Begin(view, proj);
				for (const auto& tile : visibleTiles)
				{
					gameContext.debugRenderer->DrawBox(tile.bounds, DirectX::XMVectorSet(0.15f, 0.85f, 1.0f, 1.0f));
				}
				gameContext.debugRenderer->End();
			}
#endif

			const UINT zeroCounter[4] = { 0u, 0u, 0u, 0u };
			context->ClearUnorderedAccessViewUint(m_proceduralCounterUAV.Get(), zeroCounter);

			ID3D11Buffer* placeCbs[] = { m_placeConstantBuffer.Get() };
			ID3D11ShaderResourceView* alphaSrv = terrain->GetAlphaTextureSRV();
			ID3D11ShaderResourceView* placeSrvs[] = {
				terrain->GetHeightNormalSRV(),
				alphaSrv ? alphaSrv : terrain->GetHeightNormalSRV()
			};
			ID3D11SamplerState* placeSamplers[] = { m_samplerClamp.Get() };
			ID3D11UnorderedAccessView* placeUavs[] = {
				m_proceduralBladesUAV.Get(),
				m_proceduralCounterUAV.Get(),
				m_lodVisibleUAV[0].Get(),
				m_lodVisibleUAV[1].Get(),
				m_lodVisibleUAV[2].Get()
			};
			UINT placeInitialCounts[5] = { 0u, 0u, 0u, 0u, 0u };

			context->CSSetShader(m_placeShader.Get(), nullptr, 0);
			context->CSSetConstantBuffers(0, 1, placeCbs);
			context->CSSetShaderResources(0, 2, placeSrvs);
			context->CSSetSamplers(0, 1, placeSamplers);
			context->CSSetUnorderedAccessViews(0, 5, placeUavs, placeInitialCounts);

			const float minNormalY = std::cos(DirectX::XMConvertToRadians(std::clamp(m_maxSlopeDegrees, 1.0f, 89.0f)));
			const int nearDim = std::clamp(m_proceduralNearGridDim, 8, 64);
			const int midDim = std::max(8, nearDim / 2);
			const int farDim = std::max(4, nearDim / 4);
			const float nearTileDistSq = (lod0Dist * 1.6f) * (lod0Dist * 1.6f);
			const float midTileDistSq = (lod1Dist * 1.25f) * (lod1Dist * 1.25f);

			const DirectX::XMMATRIX terrainWorldT = DirectX::XMMatrixTranspose(terrainWorld);
			const DirectX::XMMATRIX invTerrainWorldT = DirectX::XMMatrixTranspose(invTerrainWorld);

			for (const auto& tile : visibleTiles)
			{
				const int gridDim = (tile.distSq < nearTileDistSq) ? nearDim : ((tile.distSq < midTileDistSq) ? midDim : farDim);
				const float cellSpacing = tileSize / static_cast<float>(gridDim);

				if (SUCCEEDED(context->Map(m_placeConstantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				{
					auto* cb = static_cast<CBGrassPlace*>(mapped.pData);
					cb->terrainWorld = terrainWorldT;
					cb->invTerrainWorld = invTerrainWorldT;
					for (int i = 0; i < 6; ++i) cb->frustumPlanes[i] = frustumPlanes[i];
					cb->cameraPosAndMaxDist = DirectX::SimpleMath::Vector4(cullCamPos.x, cullCamPos.y, cullCamPos.z, m_maxRenderDistance);
					cb->lodAndThinParams = DirectX::SimpleMath::Vector4(lod0Dist, lod1Dist, m_thinStartDistance, m_minFarDensity);
					cb->terrainDimsAndRules = DirectX::SimpleMath::Vector4(terLocalW, terLocalH, minNormalY, m_roadExclusionThreshold);
					cb->scaleAndCullParams = DirectX::SimpleMath::Vector4(m_minScale, m_maxScale, cullRadius, alphaSrv ? 1.0f : 0.0f);
					cb->tileOriginAndSpacing = DirectX::SimpleMath::Vector4(
						static_cast<float>(tile.tileX) * tileSize,
						static_cast<float>(tile.tileZ) * tileSize,
						cellSpacing,
						static_cast<float>(gridDim)
					);
					cb->tileCellOffsetX = tile.tileX * gridDim;
					cb->tileCellOffsetZ = tile.tileZ * gridDim;
					cb->maxProceduralBlades = m_proceduralPoolCapacity;
					cb->enableFrustumCulling = m_enableFrustumCulling ? 1u : 0u;
					context->Unmap(m_placeConstantBuffer.Get(), 0);
				}

				const uint32_t groups = (static_cast<uint32_t>(gridDim) + 7u) / 8u;
				context->Dispatch(groups, groups, 1u);
			}

			ID3D11UnorderedAccessView* nullPlaceUavs[5] = { nullptr, nullptr, nullptr, nullptr, nullptr };
			ID3D11ShaderResourceView* nullPlaceSrvs[2] = { nullptr, nullptr };
			context->CSSetUnorderedAccessViews(0, 5, nullPlaceUavs, nullptr);
			context->CSSetShaderResources(0, 2, nullPlaceSrvs);
			context->CSSetShader(nullptr, nullptr, 0);
		}
		else
		{
			// ------------------------------------------------------------------
			// STAGE 1 (BAKED BINARY): CPU COARSE SPATIAL CHUNK FRUSTUM & DISTANCE CULLING
			// ------------------------------------------------------------------
			std::vector<const GrassChunk*> visibleChunks;
			visibleChunks.reserve(m_chunks.size());
			uint32_t visibleChunkBlades = 0u;

			for (auto& chunk : m_chunks)
			{
				chunk.visibleThisFrame = IsBoxVisibleInFrustumAndRange(
					chunk.worldBounds,
					frustumPlanes,
					cullCamPos,
					m_maxRenderDistance,
					m_enableFrustumCulling
				);
				if (chunk.visibleThisFrame)
				{
					visibleChunks.push_back(&chunk);
					visibleChunkBlades += chunk.bladeCount;
				}
			}
			visibleDispatchCount = static_cast<uint32_t>(visibleChunks.size());

#if HEIN_WITH_EDITOR
			m_lastVisibleChunkCount = visibleDispatchCount;
			m_lastVisibleChunkBladeCount = visibleChunkBlades;

			if (m_showChunkBounds && gameContext.isSceneViewPass && gameContext.debugRenderer != nullptr)
			{
				gameContext.debugRenderer->Begin(view, proj);
				for (const auto& chunk : m_chunks)
				{
					const DirectX::XMVECTOR color = chunk.visibleThisFrame
						? DirectX::XMVectorSet(0.15f, 1.0f, 0.25f, 1.0f)
						: DirectX::XMVectorSet(1.0f, 0.18f, 0.18f, 0.65f);
					gameContext.debugRenderer->DrawBox(chunk.worldBounds, color);
				}
				gameContext.debugRenderer->End();
			}
#endif

			// ------------------------------------------------------------------
			// STAGE 2 (BAKED BINARY): GPU PER-BLADE COMPUTE CULLING (3-Tier LOD)
			// ------------------------------------------------------------------
			ID3D11Buffer* csCbs[] = { m_cullConstantBuffer.Get() };
			ID3D11ShaderResourceView* csSrvs[] = { m_allBladesSRV.Get() };
			ID3D11UnorderedAccessView* csUavs[] = { m_lodVisibleUAV[0].Get(), m_lodVisibleUAV[1].Get(), m_lodVisibleUAV[2].Get() };
			UINT initialAppendCounts[kLodCount] = { 0u, 0u, 0u };

			context->CSSetShader(m_cullShader.Get(), nullptr, 0);
			context->CSSetConstantBuffers(0, 1, csCbs);
			context->CSSetShaderResources(0, 1, csSrvs);
			context->CSSetUnorderedAccessViews(0, kLodCount, csUavs, initialAppendCounts);

			for (const GrassChunk* chunk : visibleChunks)
			{
				if (chunk->bladeCount == 0u) continue;
				if (SUCCEEDED(context->Map(m_cullConstantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				{
					CBGrassCull* cullCb = static_cast<CBGrassCull*>(mapped.pData);
					for (int i = 0; i < 6; ++i) cullCb->frustumPlanes[i] = frustumPlanes[i];
					cullCb->cameraPosAndMaxDist = DirectX::SimpleMath::Vector4(cullCamPos.x, cullCamPos.y, cullCamPos.z, m_maxRenderDistance);
					cullCb->lodAndThinParams = DirectX::SimpleMath::Vector4(lod0Dist, lod1Dist, m_thinStartDistance, m_minFarDensity);
					cullCb->cullRadiusAndPad = DirectX::SimpleMath::Vector4(cullRadius, 0.0f, 0.0f, 0.0f);
					cullCb->chunkStartIndex = chunk->startIndex;
					cullCb->chunkBladeCount = chunk->bladeCount;
					cullCb->enableFrustumCulling = m_enableFrustumCulling ? 1u : 0u;
					cullCb->pad0 = 0u;
					context->Unmap(m_cullConstantBuffer.Get(), 0);
				}
				const uint32_t dispatchGroups = (chunk->bladeCount + 63u) / 64u;
				context->Dispatch(dispatchGroups, 1u, 1u);
			}

			ID3D11UnorderedAccessView* nullUavs[kLodCount] = { nullptr, nullptr, nullptr };
			ID3D11ShaderResourceView* nullCsSrvs[1] = { nullptr };
			context->CSSetUnorderedAccessViews(0, kLodCount, nullUavs, nullptr);
			context->CSSetShaderResources(0, 1, nullCsSrvs);
			context->CSSetShader(nullptr, nullptr, 0);
		}

		for (uint32_t lod = 0; lod < kLodCount; ++lod)
		{
			context->CopyStructureCount(m_lodIndirectArgs[lod].Get(), 4u, m_lodVisibleUAV[lod].Get());
		}

#if HEIN_WITH_EDITOR
		const uint32_t readSlot = (m_telemetryWriteSlot + 1u) % kTelemetryRingCount;
		if (m_telemetryPending[readSlot] && m_telemetryStaging[readSlot])
		{
			D3D11_MAPPED_SUBRESOURCE telMap = {};
			if (context->Map(m_telemetryStaging[readSlot].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &telMap) == S_OK)
			{
				const uint32_t* counts = static_cast<const uint32_t*>(telMap.pData);
				m_lastVisibleLod0Count = counts[0];
				m_lastVisibleLod1Count = counts[1];
				m_lastVisibleLod2Count = counts[2];
				context->Unmap(m_telemetryStaging[readSlot].Get(), 0);
				m_telemetryPending[readSlot] = false;
			}
		}
		if (!m_telemetryPending[m_telemetryWriteSlot] && m_telemetryStaging[m_telemetryWriteSlot])
		{
			D3D11_BOX countBox = { 4u, 0u, 0u, 8u, 1u, 1u };
			for (uint32_t lod = 0; lod < kLodCount; ++lod)
			{
				context->CopySubresourceRegion(m_telemetryStaging[m_telemetryWriteSlot].Get(), 0, lod * 4u, 0u, 0u, m_lodIndirectArgs[lod].Get(), 0, &countBox);
			}
			m_telemetryPending[m_telemetryWriteSlot] = true;
			m_telemetryWriteSlot = (m_telemetryWriteSlot + 1u) % kTelemetryRingCount;
		}
#endif

		if (visibleDispatchCount == 0u)
		{
			return;
		}

		// ------------------------------------------------------------------
		// UPDATE SHARED WIND FIELD & PERSISTENT DEFORMATION TRAIL CLIPMAP
		// Wind parameters are owned exclusively by WindZoneComponent / WindFieldSystem.
		// ------------------------------------------------------------------
		bool hasSharedWindField = false;
		DirectX::SimpleMath::Vector4 windFieldOriginAndSize(0.0f, 0.0f, 256.0f, 0.0f);
		ID3D11ShaderResourceView* windFieldSRV = m_windNoiseSRV.Get();
		float activeElapsedTime = m_timeAccumulator;
		DirectX::SimpleMath::Vector2 activeWindDir(1.0f, 0.35f);
		float activeWindSpeed = 1.85f;
		float activeWindStrength = 0.72f;
		float activeNoiseScale = 0.018f;
		float activeGustStrength = 0.80f;
		float activeTurbulence = 0.35f;

		if (gameContext.windFieldSystem != nullptr)
		{
			if (!gameContext.windFieldSystem->IsInitialized())
			{
				gameContext.windFieldSystem->Initialize(device);
			}
			gameContext.windFieldSystem->UpdateGPUField(context, gameContext.actorManager, cullCamPos);
			if (gameContext.windFieldSystem->GetWindFieldSRV() != nullptr)
			{
				hasSharedWindField = true;
				windFieldSRV = gameContext.windFieldSystem->GetWindFieldSRV();
				const DirectX::SimpleMath::Vector4 wf = gameContext.windFieldSystem->GetFieldOriginAndSize();
				windFieldOriginAndSize = DirectX::SimpleMath::Vector4(wf.x, wf.y, wf.z, 1.0f);
				activeElapsedTime = gameContext.windFieldSystem->GetElapsedTime();
				activeWindDir = gameContext.windFieldSystem->GetActiveWindDirectionXZ();
				activeWindSpeed = gameContext.windFieldSystem->GetActiveWindSpeed();
				activeWindStrength = gameContext.windFieldSystem->GetActiveWindStrength();
				activeNoiseScale = gameContext.windFieldSystem->GetActiveNoiseScale();
				activeGustStrength = gameContext.windFieldSystem->GetActiveGustStrength();
				activeTurbulence = gameContext.windFieldSystem->GetActiveTurbulence();
			}
		}

		UpdatePersistentTrail(context, gameContext, cullCamPos);

		// ------------------------------------------------------------------
		// UPDATE PER-FRAME & MULTI-SPECIES SHADING CONSTANT BUFFERS
		// ------------------------------------------------------------------
		float terW = terrain ? static_cast<float>(terrain->GetTerrainWidth()) : 256.0f;
		float terH = terrain ? static_cast<float>(terrain->GetTerrainHeight()) : 256.0f;
		DirectX::SimpleMath::Vector3 terrainOrigin = DirectX::SimpleMath::Vector3::Zero;
		if (terrain && terrain->GetOwner())
		{
			if (TransformComponent* tt = terrain->GetOwner()->GetComponent<TransformComponent>())
			{
				const DirectX::SimpleMath::Matrix worldMat = tt->GetWorldMatrix();
				terrainOrigin = worldMat.Translation();
				const float scaleX = std::max(0.001f, worldMat.Right().Length());
				const float scaleZ = std::max(0.001f, worldMat.Backward().Length());
				terW *= scaleX;
				terH *= scaleZ;
			}
		}

		if (SUCCEEDED(context->Map(m_perFrameBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			CBPerFrame* cb = static_cast<CBPerFrame*>(mapped.pData);
			cb->viewMatrix = DirectX::XMMatrixTranspose(view);
			cb->projectionMatrix = DirectX::XMMatrixTranspose(proj);

			DirectX::SimpleMath::Matrix lightViewProj = gameContext.shadowSystem
				? gameContext.shadowSystem->GetLightViewProj()
				: DirectX::SimpleMath::Matrix::Identity;
			cb->lightViewProj = DirectX::XMMatrixTranspose(lightViewProj);

			cb->cameraPosition = DirectX::SimpleMath::Vector4(activeCamPos.x, activeCamPos.y, activeCamPos.z, activeElapsedTime);
			cb->windParams = DirectX::SimpleMath::Vector4(activeWindSpeed, activeWindStrength, activeNoiseScale, activeGustStrength);

			if (activeWindDir.LengthSquared() < 1e-5f) activeWindDir = DirectX::SimpleMath::Vector2(1.0f, 0.0f);
			else activeWindDir.Normalize();
			cb->windDirAndTerrain = DirectX::SimpleMath::Vector4(activeWindDir.x, activeWindDir.y, terW, terH);
			const float vsFadeMaxDist = (gameContext.isSceneViewPass && m_cullToMainCamera) ? 5000.0f : m_maxRenderDistance;
			cb->terrainOriginAndLod = DirectX::SimpleMath::Vector4(terrainOrigin.x, m_lodSwitchDistance, terrainOrigin.z, vsFadeMaxDist);
			cb->distanceFadeParams = DirectX::SimpleMath::Vector4(m_thinStartDistance, m_minFarDensity, m_farWidthBoost, m_clumpScale);

			cb->trailOriginAndSize = DirectX::SimpleMath::Vector4(m_trailOriginX, m_trailOriginZ, std::max(16.0f, m_trailWorldSize), m_trailMaxVerticalDist);
			cb->windFieldOriginAndSize = hasSharedWindField ? windFieldOriginAndSize : DirectX::SimpleMath::Vector4(0.0f, 0.0f, 256.0f, 0.0f);
			const float viewportHeight = (m_cachedViewport.Height > 1.0f) ? m_cachedViewport.Height : 720.0f;
			cb->trailAndViewportParams = DirectX::SimpleMath::Vector4(
				viewportHeight,
				(m_enablePersistentTrail && m_trailInitialized) ? 1.0f : 0.0f,
				m_secondaryTipCurl,
				activeTurbulence
			);
			context->Unmap(m_perFrameBuffer.Get(), 0);
		}

		if (SUCCEEDED(context->Map(m_settingsBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			CBFoliageSettings* cb = static_cast<CBFoliageSettings*>(mapped.pData);
			for (uint32_t s = 0; s < kSpeciesCount; ++s)
			{
				cb->species[s].rootColorAndHeight = DirectX::SimpleMath::Vector4(
					m_species[s].rootColor.x, m_species[s].rootColor.y, m_species[s].rootColor.z, m_species[s].heightMultiplier);
				cb->species[s].midColorAndWidth = DirectX::SimpleMath::Vector4(
					m_species[s].midColor.x, m_species[s].midColor.y, m_species[s].midColor.z, m_species[s].widthMultiplier);
				cb->species[s].tipColorAndBend = DirectX::SimpleMath::Vector4(
					m_species[s].tipColor.x, m_species[s].tipColor.y, m_species[s].tipColor.z, m_species[s].bendMultiplier);
				cb->species[s].accentAndSss = DirectX::SimpleMath::Vector4(
					m_species[s].accentColor.x, m_species[s].accentColor.y, m_species[s].accentColor.z, m_species[s].sssMultiplier);
			}
			cb->sssColorAndPower = m_sssColor;
			cb->specularColorAndPower = m_specularColor;

			const CachedLightingEnvironment* cachedEnv = gameContext.lightingOverride
				? gameContext.lightingOverride
				: (gameContext.actorManager ? &gameContext.actorManager->GetCachedLighting() : nullptr);

			DirectX::SimpleMath::Vector3 lightDir(0.5f, -1.0f, 0.5f);
			DirectX::SimpleMath::Vector4 lightColor(1.0f, 0.98f, 0.92f, 1.0f);
			DirectX::SimpleMath::Vector4 ambientColor(0.35f, 0.38f, 0.40f, 1.0f);

			if (cachedEnv && cachedEnv->useDirectOverride)
			{
				lightDir = cachedEnv->overrideLightDir;
				lightColor = cachedEnv->overrideLightColor * cachedEnv->overrideLightIntensity;
				ambientColor = cachedEnv->overrideSkyAmbient * 0.7f + cachedEnv->overrideGroundAmbient * 0.3f;
			}
			else if (cachedEnv && cachedEnv->directionalLight)
			{
				LightComponent* lc = cachedEnv->directionalLight;
				if (Actor* lightOwner = lc->GetOwner())
				{
					if (TransformComponent* trans = lightOwner->GetComponent<TransformComponent>())
					{
						lightDir = trans->GetForward();
					}
				}
				lightColor = lc->GetColor() * lc->GetIntensity();
				ambientColor = lc->GetSkyAmbientColor() * 0.7f + lc->GetGroundAmbientColor() * 0.3f;
			}

			if (lightDir.LengthSquared() < 1e-5f) lightDir = DirectX::SimpleMath::Vector3(0.5f, -1.0f, 0.5f);
			else lightDir.Normalize();

			cb->lightDirection = DirectX::SimpleMath::Vector4(lightDir.x, lightDir.y, lightDir.z, m_terrainNormalBlend);
			cb->lightColor = DirectX::SimpleMath::Vector4(lightColor.x, lightColor.y, lightColor.z, m_aoDarkness);
			cb->ambientColor = DirectX::SimpleMath::Vector4(ambientColor.x, ambientColor.y, ambientColor.z, m_aoPower);

			const float hasColorMap = (m_useColorMap && m_colorMapSRV != nullptr) ? 1.0f : 0.0f;
			const float hasShadow = (gameContext.shadowSystem != nullptr) ? 1.0f : 0.0f;
			cb->flags = DirectX::SimpleMath::Vector4(hasColorMap, m_colorMapBlend, hasShadow, m_clumpStrength);
			cb->shapeParams = DirectX::SimpleMath::Vector4(effectiveGrassHeight, m_maxGrassWidth, m_restTiltRadians, m_bend);

			FogComponent* fogComp = (cachedEnv && cachedEnv->fog)
				? cachedEnv->fog
				: (m_owner ? m_owner->GetComponent<FogComponent>() : nullptr);
			if (fogComp)
			{
				cb->fogColor = fogComp->m_fogColor;
				cb->fogParams = DirectX::SimpleMath::Vector4(fogComp->m_fogStart, fogComp->m_fogEnd, m_shadowDarkness, m_viewThickenStrength);
			}
			else
			{
				cb->fogColor = DirectX::SimpleMath::Vector4::Zero;
				cb->fogParams = DirectX::SimpleMath::Vector4(100000.0f, 200000.0f, m_shadowDarkness, m_viewThickenStrength);
			}

			cb->clumpAndTipParams = DirectX::SimpleMath::Vector4(
				m_clumpColorStrength,
				m_farFilterStart,
				m_farNormalConvergence,
				m_minPixelWidth
			);

			ID3D11ShaderResourceView* terrainTex1 = terrain ? terrain->GetDiffuseTextureSRV() : nullptr;
			ID3D11ShaderResourceView* terrainTex2 = terrain ? terrain->GetSecondaryTextureSRV() : nullptr;
			ID3D11ShaderResourceView* terrainAlpha = terrain ? terrain->GetAlphaTextureSRV() : nullptr;
			const float terrainTiling = terrain ? terrain->GetTextureTiling() : 1.0f;
			cb->terrainSplatParams = DirectX::SimpleMath::Vector4(
				terrainTex1 ? 1.0f : 0.0f,
				(terrainTex2 && terrainAlpha) ? 1.0f : 0.0f,
				terrainTiling,
				m_terrainSplatBlend
			);

			if (cachedEnv)
			{
				cb->SH_Ar = cachedEnv->SH_Ar;
				cb->SH_Ag = cachedEnv->SH_Ag;
				cb->SH_Ab = cachedEnv->SH_Ab;
				cb->indirectParams = cachedEnv->indirectParams;
				cb->pointLightCount = std::min(cachedEnv->pointLightCount, kMaxGrassPointLights);
				for (int i = 0; i < kMaxGrassPointLights; ++i)
				{
					cb->pointLights[i].Position = cachedEnv->pointLights[i].Position;
					cb->pointLights[i].Range = cachedEnv->pointLights[i].Range;
					cb->pointLights[i].ColorAndIntensity = cachedEnv->pointLights[i].ColorAndIntensity;
				}
			}
			else
			{
				cb->SH_Ar = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.25f);
				cb->SH_Ag = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.25f);
				cb->SH_Ab = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.25f);
				cb->indirectParams = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 0.2f, 0.0f);
				cb->pointLightCount = 0;
				std::memset(cb->pointLights, 0, sizeof(cb->pointLights));
			}
			cb->pointLightPad[0] = 0.0f;
			cb->pointLightPad[1] = 0.0f;
			cb->pointLightPad[2] = 0.0f;
			context->Unmap(m_settingsBuffer.Get(), 0);
		}

		// ------------------------------------------------------------------
		// STAGE 3: OPAQUE EARLY-Z INDIRECT RENDERING (2 Draw Calls Total)
		// ------------------------------------------------------------------
		context->IASetInputLayout(m_inputLayout.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		ID3D11Buffer* cbs[] = { m_perFrameBuffer.Get(), m_settingsBuffer.Get() };
		context->VSSetConstantBuffers(0, 2, cbs);
		context->PSSetConstantBuffers(0, 2, cbs);

		ID3D11SamplerState* vsSamplers[] = { m_samplerWrap.Get(), m_samplerClamp.Get(), m_samplerPointWrap.Get() };
		context->VSSetSamplers(0, 3, vsSamplers);

		// Keep ShadowMap on slot t4 to match SceneRenderer::BindShadowResources and all actor/terrain pixel shaders.
		ID3D11ShaderResourceView* colorMapTex = m_colorMapSRV ? m_colorMapSRV.Get() : m_windNoiseSRV.Get();
		ID3D11ShaderResourceView* shadowTex = gameContext.shadowSystem ? gameContext.shadowSystem->GetShadowMapSRV() : nullptr;
		ID3D11ShaderResourceView* psTerrainTex1 = (terrain && terrain->GetDiffuseTextureSRV()) ? terrain->GetDiffuseTextureSRV() : colorMapTex;
		ID3D11ShaderResourceView* psTerrainTex2 = (terrain && terrain->GetSecondaryTextureSRV()) ? terrain->GetSecondaryTextureSRV() : psTerrainTex1;
		ID3D11ShaderResourceView* psTerrainAlpha = (terrain && terrain->GetAlphaTextureSRV()) ? terrain->GetAlphaTextureSRV() : colorMapTex;
		ID3D11ShaderResourceView* psSrvs[] = { colorMapTex, psTerrainTex1, psTerrainTex2, psTerrainAlpha, shadowTex };
		context->PSSetShaderResources(0, 5, psSrvs);

		ID3D11SamplerState* shadowSampler = (gameContext.shadowSystem && gameContext.shadowSystem->GetShadowSampler())
			? gameContext.shadowSystem->GetShadowSampler()
			: m_shadowSampler.Get();
		ID3D11SamplerState* psSamplers[] = { m_samplerClamp.Get(), shadowSampler, m_samplerWrap.Get() };
		context->PSSetSamplers(0, 3, psSamplers);

		context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
		context->PSSetShader(m_pixelShader.Get(), nullptr, 0);

		context->RSSetState(m_rasterizerState.Get());
		context->OMSetDepthStencilState(m_depthStencilState.Get(), 0);
		context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

		const UINT stride = sizeof(GrassBladeVertex);
		const UINT offset = 0;

		ID3D11ShaderResourceView* clumpTex = m_clumpMapSRV ? m_clumpMapSRV.Get() : m_windNoiseSRV.Get();
		ID3D11ShaderResourceView* trailTex = m_trailSRV[m_trailReadIdx] ? m_trailSRV[m_trailReadIdx].Get() : m_windNoiseSRV.Get();

		for (uint32_t lod = 0; lod < kLodCount; ++lod)
		{
			ID3D11Buffer* vb = m_lodMeshVB[lod].Get();
			context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
			context->IASetIndexBuffer(m_lodMeshIB[lod].Get(), DXGI_FORMAT_R32_UINT, 0);

			ID3D11ShaderResourceView* vsSrvs[] = {
				activeBladesSRV,
				m_lodVisibleSRV[lod].Get(),
				m_windNoiseSRV.Get(),
				windFieldSRV,
				clumpTex,
				trailTex
			};
			context->VSSetShaderResources(0, 6, vsSrvs);

			context->DrawIndexedInstancedIndirect(m_lodIndirectArgs[lod].Get(), 0u);
		}

		// Only clear PS slots t0..t3 so the global ShadowMap on slot t4 stays bound for subsequent actors and terrain.
		ID3D11ShaderResourceView* nullVsSrvs[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
		ID3D11ShaderResourceView* nullPsSrvs[4] = { nullptr, nullptr, nullptr, nullptr };
		context->VSSetShaderResources(0, 6, nullVsSrvs);
		context->PSSetShaderResources(0, 4, nullPsSrvs);
		context->RSSetState(gameContext.commonStates.CullCounterClockwise());
		context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);

		m_lastShadowBladesSRV = activeBladesSRV;
		m_hasShadowInputReady = (activeBladesSRV != nullptr && m_lodVisibleSRV[0] != nullptr);
	}

	void FoliageComponent::DrawShadow(
		GameContext& gameContext,
		const DirectX::SimpleMath::Matrix& lightViewProj)
	{
		if (!m_castShadows || !m_isInitialized || !m_hasShadowInputReady) return;
		if (!m_shadowVertexShader || !m_shadowConstantBuffer || !m_lastShadowBladesSRV || !m_lodVisibleSRV[0] || !m_lodIndirectArgs[0]) return;

		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (context == nullptr) return;

		D3D11_MAPPED_SUBRESOURCE mapped = {};
		if (SUCCEEDED(context->Map(m_shadowConstantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		{
			auto* cb = static_cast<CBGrassShadow*>(mapped.pData);
			cb->shadowLightViewProj = DirectX::XMMatrixTranspose(lightViewProj);
			context->Unmap(m_shadowConstantBuffer.Get(), 0);
		}

		context->IASetInputLayout(m_inputLayout.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		ID3D11Buffer* cbs[] = { m_perFrameBuffer.Get(), m_settingsBuffer.Get(), m_shadowConstantBuffer.Get() };
		context->VSSetConstantBuffers(0, 3, cbs);

		ID3D11SamplerState* vsSamplers[] = { m_samplerWrap.Get(), m_samplerClamp.Get(), m_samplerPointWrap.Get() };
		context->VSSetSamplers(0, 3, vsSamplers);

		ID3D11ShaderResourceView* windFieldSRV = (gameContext.windFieldSystem && gameContext.windFieldSystem->GetWindFieldSRV())
			? gameContext.windFieldSystem->GetWindFieldSRV()
			: m_windNoiseSRV.Get();
		ID3D11ShaderResourceView* clumpTex = m_clumpMapSRV ? m_clumpMapSRV.Get() : m_windNoiseSRV.Get();
		ID3D11ShaderResourceView* trailTex = m_trailSRV[m_trailReadIdx] ? m_trailSRV[m_trailReadIdx].Get() : m_windNoiseSRV.Get();

		ID3D11ShaderResourceView* vsSrvs[] = {
			m_lastShadowBladesSRV,
			m_lodVisibleSRV[0].Get(),
			m_windNoiseSRV.Get(),
			windFieldSRV,
			clumpTex,
			trailTex
		};
		context->VSSetShaderResources(0, 6, vsSrvs);

		context->VSSetShader(m_shadowVertexShader.Get(), nullptr, 0);
		context->PSSetShader(nullptr, nullptr, 0);
		context->RSSetState(m_rasterizerState.Get());

		const UINT stride = sizeof(GrassBladeVertex);
		const UINT offset = 0;
		ID3D11Buffer* vb = m_lodMeshVB[0].Get();
		context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
		context->IASetIndexBuffer(m_lodMeshIB[0].Get(), DXGI_FORMAT_R32_UINT, 0);

		// Cast shadows using near LOD0 indirect instances only to ground foreground tufts at minimal GPU cost.
		context->DrawIndexedInstancedIndirect(m_lodIndirectArgs[0].Get(), 0u);

		ID3D11ShaderResourceView* nullVsSrvs[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
		context->VSSetShaderResources(0, 6, nullVsSrvs);
		context->RSSetState(gameContext.commonStates.CullCounterClockwise());
	}

	// ==================================================================================
	// TERRAIN QUERYING UTILITIES
	// ==================================================================================

	TerrainComponent* FoliageComponent::FindTerrain(GameContext& gameContext)
	{
		// Honor an explicitly selected target terrain actor (essential in multi-terrain scenes).
		if (!m_targetTerrainActorName.empty() && gameContext.actorManager != nullptr)
		{
			const std::wstring targetTag = StringUtils::ToWString(m_targetTerrainActorName);
			for (const auto& pair : gameContext.actorManager->GetAllActors())
			{
				if (pair.second != nullptr && pair.second->GetTag() == targetTag)
				{
					if (TerrainComponent* t = pair.second->GetComponent<TerrainComponent>())
					{
						m_cachedTerrain = t;
						return t;
					}
				}
			}
		}

		if (m_cachedTerrain != nullptr) return m_cachedTerrain;

		if (m_owner != nullptr)
		{
			if (TerrainComponent* t = m_owner->GetComponent<TerrainComponent>())
			{
				m_cachedTerrain = t;
				return t;
			}
			if (gameContext.actorManager != nullptr && m_owner->GetParentID() != INVALID_ACTOR_ID)
			{
				if (Actor* parent = gameContext.actorManager->GetActor(m_owner->GetParentID()))
				{
					if (TerrainComponent* t = parent->GetComponent<TerrainComponent>())
					{
						m_cachedTerrain = t;
						return t;
					}
				}
			}
		}

		if (gameContext.actorManager != nullptr)
		{
			for (const auto& pair : gameContext.actorManager->GetAllActors())
			{
				if (pair.second != nullptr)
				{
					if (TerrainComponent* t = pair.second->GetComponent<TerrainComponent>())
					{
						m_cachedTerrain = t;
						return t;
					}
				}
			}
		}
		return nullptr;
	}

	bool FoliageComponent::GetLocalTerrainHeightAndNormal(
		TerrainComponent* terrain,
		float localX,
		float localZ,
		float& outLocalHeight,
		DirectX::SimpleMath::Vector3& outLocalNormal)
	{
		if (terrain == nullptr) return false;

		const int width = terrain->GetTerrainWidth();
		const int height = terrain->GetTerrainHeight();
		const float scale = terrain->GetHeightScale();
		const auto& heightMap = terrain->GetHeightMap();

		if (width <= 1 || height <= 1 || heightMap.empty()) return false;

		const float halfWidth = static_cast<float>(width) * 0.5f;
		const float halfDepth = static_cast<float>(height) * 0.5f;
		const float gridX = localX + halfWidth;
		const float gridZ = localZ + halfDepth;

		if (gridX < 0.0f || gridZ < 0.0f || gridX >= (width - 1.001f) || gridZ >= (height - 1.001f))
		{
			return false;
		}

		const int col = static_cast<int>(std::floor(gridX));
		const int row = static_cast<int>(std::floor(gridZ));
		const float dx = gridX - static_cast<float>(col);
		const float dz = gridZ - static_cast<float>(row);

		const int idxBL = (row * width) + col;
		const int idxBR = (row * width) + (col + 1);
		const int idxTL = ((row + 1) * width) + col;
		const int idxTR = ((row + 1) * width) + (col + 1);

		const float h00 = heightMap[idxBL].y * scale;
		const float h10 = heightMap[idxBR].y * scale;
		const float h01 = heightMap[idxTL].y * scale;
		const float h11 = heightMap[idxTR].y * scale;

		const DirectX::SimpleMath::Vector3 n00(heightMap[idxBL].nx, heightMap[idxBL].ny, heightMap[idxBL].nz);
		const DirectX::SimpleMath::Vector3 n10(heightMap[idxBR].nx, heightMap[idxBR].ny, heightMap[idxBR].nz);
		const DirectX::SimpleMath::Vector3 n01(heightMap[idxTL].nx, heightMap[idxTL].ny, heightMap[idxTL].nz);
		const DirectX::SimpleMath::Vector3 n11(heightMap[idxTR].nx, heightMap[idxTR].ny, heightMap[idxTR].nz);

		if (dx + dz <= 1.0f)
		{
			outLocalHeight = h00 + (h10 - h00) * dx + (h01 - h00) * dz;
			outLocalNormal = n00 + (n10 - n00) * dx + (n01 - n00) * dz;
		}
		else
		{
			outLocalHeight = h11 - (h11 - h10) * (1.0f - dz) - (h11 - h01) * (1.0f - dx);
			outLocalNormal = n11 - (n11 - n10) * (1.0f - dz) - (n11 - n01) * (1.0f - dx);
		}
		outLocalNormal.Normalize();
		return true;
	}

	bool FoliageComponent::SampleTerrainHeightAndNormal(
		TerrainComponent* terrain,
		float worldX,
		float worldZ,
		float& outHeight,
		DirectX::SimpleMath::Vector3& outNormal)
	{
		if (terrain == nullptr || terrain->GetOwner() == nullptr) return false;

		TransformComponent* terrainTrans = terrain->GetOwner()->GetComponent<TransformComponent>();
		const DirectX::SimpleMath::Matrix invWorld = terrainTrans
			? terrainTrans->GetWorldMatrix().Invert()
			: DirectX::SimpleMath::Matrix::Identity;

		const DirectX::SimpleMath::Vector3 localPos = DirectX::SimpleMath::Vector3::Transform(
			DirectX::SimpleMath::Vector3(worldX, 0.0f, worldZ), invWorld
		);

		float localHeight = 0.0f;
		DirectX::SimpleMath::Vector3 localNormal = DirectX::SimpleMath::Vector3::Up;
		if (!GetLocalTerrainHeightAndNormal(terrain, localPos.x, localPos.z, localHeight, localNormal))
		{
			return false;
		}

		if (terrainTrans != nullptr)
		{
			const DirectX::SimpleMath::Matrix worldMat = terrainTrans->GetWorldMatrix();
			const DirectX::SimpleMath::Vector3 worldPoint = DirectX::SimpleMath::Vector3::Transform(
				DirectX::SimpleMath::Vector3(localPos.x, localHeight, localPos.z), worldMat
			);
			outHeight = worldPoint.y;
			outNormal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, worldMat);
			outNormal.Normalize();
		}
		else
		{
			outHeight = localHeight;
			outNormal = localNormal;
		}
		return true;
	}

	bool FoliageComponent::RaycastTerrain(
		TerrainComponent* terrain,
		const DirectX::SimpleMath::Vector3& rayOrigin,
		const DirectX::SimpleMath::Vector3& rayDir,
		DirectX::SimpleMath::Vector3& outHitPos,
		DirectX::SimpleMath::Vector3& outHitNormal)
	{
		if (terrain == nullptr || terrain->GetOwner() == nullptr) return false;

		TransformComponent* terrainTrans = terrain->GetOwner()->GetComponent<TransformComponent>();
		const DirectX::SimpleMath::Matrix invWorld = terrainTrans
			? terrainTrans->GetWorldMatrix().Invert()
			: DirectX::SimpleMath::Matrix::Identity;

		const DirectX::SimpleMath::Vector3 localOrigin = DirectX::SimpleMath::Vector3::Transform(rayOrigin, invWorld);
		DirectX::SimpleMath::Vector3 localDir = DirectX::SimpleMath::Vector3::TransformNormal(rayDir, invWorld);
		localDir.Normalize();

		const int width = terrain->GetTerrainWidth();
		const int height = terrain->GetTerrainHeight();
		const float scale = terrain->GetHeightScale();
		if (width <= 1 || height <= 1) return false;

		const float halfW = static_cast<float>(width) * 0.5f;
		const float halfH = static_cast<float>(height) * 0.5f;
		const float maxBoxY = std::max(scale * 2.0f, 1000.0f);
		DirectX::BoundingBox box(
			DirectX::SimpleMath::Vector3(0.0f, maxBoxY * 0.5f, 0.0f),
			DirectX::SimpleMath::Vector3(halfW + 10.0f, maxBoxY * 0.5f + 100.0f, halfH + 10.0f)
		);

		float tDist = 0.0f;
		if (!box.Intersects(localOrigin, localDir, tDist)) return false;

		float t = std::max(tDist, 0.0f);
		const float maxT = t + 1500.0f;
		const float step = 0.5f;
		float prevT = t;
		bool foundIntersection = false;

		while (t < maxT)
		{
			const DirectX::SimpleMath::Vector3 p = localOrigin + localDir * t;
			if (p.x >= -halfW && p.x <= halfW && p.z >= -halfH && p.z <= halfH)
			{
				float terrainLocalY = 0.0f;
				DirectX::SimpleMath::Vector3 dummyNorm;
				if (GetLocalTerrainHeightAndNormal(terrain, p.x, p.z, terrainLocalY, dummyNorm) && p.y <= terrainLocalY)
				{
					foundIntersection = true;
					break;
				}
			}
			else if (t > tDist + 10.0f)
			{
				break;
			}
			prevT = t;
			t += step;
		}
		if (!foundIntersection) return false;

		float t0 = prevT;
		float t1 = t;
		for (int i = 0; i < 8; ++i)
		{
			const float tm = (t0 + t1) * 0.5f;
			const DirectX::SimpleMath::Vector3 pm = localOrigin + localDir * tm;
			float ym = 0.0f;
			DirectX::SimpleMath::Vector3 nm;
			GetLocalTerrainHeightAndNormal(terrain, pm.x, pm.z, ym, nm);
			if (pm.y <= ym) t1 = tm;
			else t0 = tm;
		}

		DirectX::SimpleMath::Vector3 hitLocal = localOrigin + localDir * ((t0 + t1) * 0.5f);
		DirectX::SimpleMath::Vector3 localNormal = DirectX::SimpleMath::Vector3::Up;
		GetLocalTerrainHeightAndNormal(terrain, hitLocal.x, hitLocal.z, hitLocal.y, localNormal);

		if (terrainTrans != nullptr)
		{
			const DirectX::SimpleMath::Matrix worldMat = terrainTrans->GetWorldMatrix();
			outHitPos = DirectX::SimpleMath::Vector3::Transform(hitLocal, worldMat);
			outHitNormal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, worldMat);
			outHitNormal.Normalize();
		}
		else
		{
			outHitPos = hitLocal;
			outHitNormal = localNormal;
		}
		return true;
	}

	// ==================================================================================
	// EDITOR PAINTING, HEIGHT SCULPTING, SPECIES REPAINTING & PROCEDURAL SCATTER
	// ==================================================================================

	void FoliageComponent::PaintInstances(TerrainComponent* terrain, const DirectX::SimpleMath::Vector3& center)
	{
		if (terrain == nullptr) return;

		static std::mt19937 rng(1337u);
		std::uniform_real_distribution<float> dist01(0.0f, 1.0f);

		const float minSpacingSq = m_minSpacing * m_minSpacing;
		const float minNormalY = std::cos(DirectX::XMConvertToRadians(m_maxSlopeDegrees));

		for (int i = 0; i < m_brushDensity; ++i)
		{
			const float r = m_brushRadius * std::sqrt(dist01(rng));
			const float theta = dist01(rng) * DirectX::XM_2PI;
			const float px = center.x + r * std::cos(theta);
			const float pz = center.z + r * std::sin(theta);

			float py = 0.0f;
			DirectX::SimpleMath::Vector3 norm;
			if (!SampleTerrainHeightAndNormal(terrain, px, pz, py, norm)) continue;
			if (norm.y < minNormalY) continue;
			if (HasNearbyBladeWithinSpacing(px, pz, minSpacingSq)) continue;

			const float yaw = m_randomYaw ? (dist01(rng) * DirectX::XM_2PI) : 0.0f;
			const float heightScale = m_minScale + dist01(rng) * (m_maxScale - m_minScale);
			const float widthScale = 0.80f + dist01(rng) * 0.45f;
			const float lean = dist01(rng);

			const GrassSpecies chosenSpecies = (m_brushSpeciesSelection >= 0 && m_brushSpeciesSelection < static_cast<int>(kSpeciesCount))
				? static_cast<GrassSpecies>(m_brushSpeciesSelection)
				: PickNaturalSpeciesForPosition(px, pz, dist01(rng));

			AddGrassBlade(DirectX::SimpleMath::Vector3(px, py, pz), yaw, heightScale, widthScale, lean, norm, chosenSpecies);
		}
	}

	void FoliageComponent::EraseInstances(const DirectX::SimpleMath::Vector3& center)
	{
		if (m_blades.empty()) return;

		const float radiusSq = m_brushRadius * m_brushRadius;
		const size_t beforeCount = m_blades.size();

		m_blades.erase(
			std::remove_if(m_blades.begin(), m_blades.end(), [&](const GrassBladeInstance& blade) {
				const float dx = blade.worldPos.x - center.x;
				const float dz = blade.worldPos.z - center.z;
				return (dx * dx + dz * dz) <= radiusSq;
			}),
			m_blades.end()
		);

		if (m_blades.size() != beforeCount)
		{
			m_spatialGridDirty = true;
			m_chunksDirty = true;
			m_gpuBufferDirty = true;
			m_instancesModified = true;
		}
	}

	void FoliageComponent::SculptHeightInstances(const DirectX::SimpleMath::Vector3& center)
	{
		if (m_blades.empty()) return;

		const float radiusSq = m_brushRadius * m_brushRadius;
		bool changed = false;

		for (auto& blade : m_blades)
		{
			const float dx = blade.worldPos.x - center.x;
			const float dz = blade.worldPos.z - center.z;
			const float distSq = dx * dx + dz * dz;
			if (distSq > radiusSq) continue;

			const float falloff = 1.0f - std::sqrt(distSq) / std::max(0.01f, m_brushRadius);
			const float curScale = UnpackBladeHeightScaleCPU(blade.packedTransform);
			const float step = m_sculptSpeed * (0.35f + 0.65f * falloff);
			const float target = m_sculptRaise ? std::clamp(m_sculptTargetScale, 0.25f, 3.0f) : 0.25f;
			const float nextScale = m_sculptRaise
				? std::min(target, curScale + step)
				: std::max(target, curScale - step);

			if (std::abs(nextScale - curScale) > 0.002f)
			{
				UpdatePackedHeightScale(blade, nextScale);
				changed = true;
			}
		}

		if (changed)
		{
			// Positions did not move, so chunks stay valid; only re-upload packed blade buffer.
			m_gpuBufferDirty = true;
			m_instancesModified = true;
		}
	}

	void FoliageComponent::RepaintSpeciesInstances(const DirectX::SimpleMath::Vector3& center)
	{
		if (m_blades.empty()) return;

		const float radiusSq = m_brushRadius * m_brushRadius;
		bool changed = false;

		for (auto& blade : m_blades)
		{
			const float dx = blade.worldPos.x - center.x;
			const float dz = blade.worldPos.z - center.z;
			if ((dx * dx + dz * dz) > radiusSq) continue;

			const float h = static_cast<float>((blade.packedSurface >> 20u) & 0x3FFu) / 1023.0f;
			const GrassSpecies chosen = (m_brushSpeciesSelection >= 0 && m_brushSpeciesSelection < static_cast<int>(kSpeciesCount))
				? static_cast<GrassSpecies>(m_brushSpeciesSelection)
				: PickNaturalSpeciesForPosition(blade.worldPos.x, blade.worldPos.z, h);

			UpdatePackedSpecies(blade, chosen);
			changed = true;
		}

		if (changed)
		{
			m_gpuBufferDirty = true;
			m_instancesModified = true;
		}
	}

	void FoliageComponent::GenerateProceduralField(TerrainComponent* terrain, int targetBladeCount)
	{
		if (terrain == nullptr || terrain->GetOwner() == nullptr || targetBladeCount <= 0) return;

		TransformComponent* terrainTrans = terrain->GetOwner()->GetComponent<TransformComponent>();
		const DirectX::SimpleMath::Matrix worldMat = terrainTrans
			? terrainTrans->GetWorldMatrix()
			: DirectX::SimpleMath::Matrix::Identity;

		const float halfW = static_cast<float>(terrain->GetTerrainWidth()) * 0.48f;
		const float halfH = static_cast<float>(terrain->GetTerrainHeight()) * 0.48f;
		const float minNormalY = std::cos(DirectX::XMConvertToRadians(m_maxSlopeDegrees));

		std::mt19937 rng(20260717u);
		std::uniform_real_distribution<float> dist01(0.0f, 1.0f);

		ClearAll();
		m_blades.reserve(static_cast<size_t>(targetBladeCount));

		const int maxAttempts = targetBladeCount * 3;
		for (int attempt = 0; attempt < maxAttempts && static_cast<int>(m_blades.size()) < targetBladeCount; ++attempt)
		{
			const float localX = (dist01(rng) * 2.0f - 1.0f) * halfW;
			const float localZ = (dist01(rng) * 2.0f - 1.0f) * halfH;

			float localY = 0.0f;
			DirectX::SimpleMath::Vector3 localNormal = DirectX::SimpleMath::Vector3::Up;
			if (!GetLocalTerrainHeightAndNormal(terrain, localX, localZ, localY, localNormal)) continue;

			const DirectX::SimpleMath::Vector3 worldPos = DirectX::SimpleMath::Vector3::Transform(
				DirectX::SimpleMath::Vector3(localX, localY, localZ), worldMat
			);
			DirectX::SimpleMath::Vector3 worldNormal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, worldMat);
			worldNormal.Normalize();

			if (worldNormal.y < minNormalY) continue;

			const float yaw = dist01(rng) * DirectX::XM_2PI;
			const float heightScale = m_minScale + dist01(rng) * (m_maxScale - m_minScale);
			const float widthScale = 0.80f + dist01(rng) * 0.45f;
			const float lean = dist01(rng);
			const GrassSpecies chosenSpecies = PickNaturalSpeciesForPosition(worldPos.x, worldPos.z, dist01(rng));

			m_blades.push_back(PackGrassBladeInstance(worldPos, yaw, heightScale, widthScale, lean, worldNormal, chosenSpecies));
		}

		m_spatialGridDirty = true;
		m_chunksDirty = true;
		m_gpuBufferDirty = true;
		m_instancesModified = true;
	}

	// ==================================================================================
	// EDITOR INSPECTOR GUI
	// ==================================================================================

#if HEIN_WITH_EDITOR
	void FoliageComponent::OnInspectorGUI(GameContext& gameContext)
	{
		if (!ImGui::CollapsingHeader("Grass Blade System (Chunked GPU-Driven Binary)", ImGuiTreeNodeFlags_DefaultOpen))
		{
			return;
		}

		TerrainComponent* terrain = FindTerrain(gameContext);
		if (gameContext.actorManager != nullptr)
		{
			// Enumerate all TerrainComponents in the scene so multi-terrain scenes can choose the visible target surface.
			struct TerrainOption
			{
				TerrainComponent* comp;
				std::string label;
				std::string actorName;
				float approxMaxY;
			};
			std::vector<TerrainOption> terrainOptions;
			int activeOptionIdx = -1;
			float highestTerrainMaxY = -1e9f;
			float linkedTerrainMaxY = -1e9f;

			for (const auto& pair : gameContext.actorManager->GetAllActors())
			{
				if (!pair.second) continue;
				TerrainComponent* t = pair.second->GetComponent<TerrainComponent>();
				if (!t) continue;

				const std::string actorName = StringUtils::ToString(pair.second->GetTag());
				float minY = 0.0f;
				float maxY = t->GetHeightScale();
				if (TransformComponent* tr = pair.second->GetComponent<TransformComponent>())
				{
					const DirectX::SimpleMath::Matrix wm = tr->GetWorldMatrix();
					const float scaleY = std::max(0.001f, wm.Up().Length());
					minY = wm.Translation().y;
					maxY = minY + t->GetHeightScale() * scaleY;
				}
				highestTerrainMaxY = std::max(highestTerrainMaxY, maxY);
				if (t == terrain)
				{
					activeOptionIdx = static_cast<int>(terrainOptions.size());
					linkedTerrainMaxY = maxY;
				}

				char buf[160];
				snprintf(buf, sizeof(buf), "%s (Y: %.0f..%.0f, %dx%d)", actorName.c_str(), minY, maxY, t->GetTerrainWidth(), t->GetTerrainHeight());
				terrainOptions.push_back({ t, buf, actorName, maxY });
			}

			if (!terrainOptions.empty())
			{
				const char* preview = (activeOptionIdx >= 0) ? terrainOptions[activeOptionIdx].label.c_str() : "None";
				if (ImGui::BeginCombo("Target Terrain", preview))
				{
					for (int i = 0; i < static_cast<int>(terrainOptions.size()); ++i)
					{
						const bool selected = (i == activeOptionIdx);
						if (ImGui::Selectable(terrainOptions[i].label.c_str(), selected))
						{
							m_targetTerrainActorName = terrainOptions[i].actorName;
							m_cachedTerrain = terrainOptions[i].comp;
							m_loadedColorMapPath.clear();
							terrain = m_cachedTerrain;
						}
						if (selected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}

				if (terrainOptions.size() > 1 && linkedTerrainMaxY + 15.0f < highestTerrainMaxY)
				{
					ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.22f, 1.0f),
						"NOTE: Another Terrain sits higher in this scene! Switch 'Target Terrain' if grass grows underground.");
				}
			}
			else
			{
				ImGui::TextColored(ImVec4(1.0f, 0.25f, 0.2f, 1.0f), "WARNING: No TerrainComponent found in scene.");
			}
		}

		// Native Content Browser / AssetRegistry slot (supports drag-and-drop & searchable picker).
		if (AssetPickerWidget::DrawAssetSlot("Foliage Data Asset (.bin)", m_binaryDataPath, AssetType::FoliageData, gameContext, &m_foliageAssetID))
		{
			ClearAll();
			if (!m_binaryDataPath.empty())
			{
				if (!LoadInstancesFromBinary(m_binaryDataPath) &&
					m_binaryDataPath.size() >= 5 &&
					m_binaryDataPath.substr(m_binaryDataPath.size() - 5) == ".json")
				{
					ImportLegacyJson(m_binaryDataPath);
				}
			}
		}

		const char* placementLabels[] = {
			"Baked Binary Field (.bin + Brush)",
			"GPU Procedural World-Space Tiles (Zero-Bake)"
		};
		int placementInt = static_cast<int>(m_placementMode);
		if (ImGui::Combo("Placement Pipeline", &placementInt, placementLabels, IM_ARRAYSIZE(placementLabels)))
		{
			m_placementMode = static_cast<PlacementMode>(placementInt);
			m_hasShadowInputReady = false;
			m_lastShadowBladesSRV = nullptr;
		}

		const uint32_t totalVisible = m_lastVisibleLod0Count + m_lastVisibleLod1Count + m_lastVisibleLod2Count;
		if (m_placementMode == PlacementMode::ProceduralGpuTiles)
		{
			const float poolMB = static_cast<float>(static_cast<size_t>(std::max(16384, m_maxProceduralBlades)) * sizeof(GrassBladeInstance)) / (1024.0f * 1024.0f);
			ImGui::Text("GPU Tile Pool: %u / %d Blades (%.2f MB) | Active Tiles: %u",
				totalVisible, m_maxProceduralBlades, poolMB, m_lastVisibleChunkCount);
			ImGui::Text("3-Tier LOD: LOD0(5-seg)=%u | LOD1(3-seg)=%u | LOD2(1-seg)=%u",
				m_lastVisibleLod0Count, m_lastVisibleLod1Count, m_lastVisibleLod2Count);
			ImGui::SliderFloat("Procedural Tile Size", &m_proceduralTileSize, 8.0f, 64.0f, "%.0f m");
			ImGui::SliderInt("Near Tile Grid Density", &m_proceduralNearGridDim, 8, 64, "%d x %d");
			ImGui::SliderInt("Max GPU Blade Budget", &m_maxProceduralBlades, 32768, 655360);
			ImGui::SliderFloat("Road Splat Exclusion", &m_roadExclusionThreshold, 0.05f, 1.0f, "%.2f");
		}
		else
		{
			const float vramMB = static_cast<float>(m_blades.size() * sizeof(GrassBladeInstance)) / (1024.0f * 1024.0f);
			const float culledPct = m_blades.empty()
				? 0.0f
				: 100.0f * (1.0f - static_cast<float>(totalVisible) / static_cast<float>(m_blades.size()));
			ImGui::Text("Blades: %zu (%.2f MB .bin) | Chunks: %u / %zu Visible",
				m_blades.size(), vramMB, m_lastVisibleChunkCount, m_chunks.size());
			ImGui::Text("3-Tier LOD: LOD0=%u | LOD1=%u | LOD2=%u | Culled=%.1f%%",
				m_lastVisibleLod0Count, m_lastVisibleLod1Count, m_lastVisibleLod2Count, std::max(0.0f, culledPct));
		}

		// Top-level live height & width controls so adjusting grass height is immediate.
		ImGui::Separator();
		ImGui::Text("Live Grass Height & Shape");
		if (ImGui::SliderFloat("Global Height Scale", &m_globalHeightScale, 0.1f, 5.0f, "%.2fx"))
		{
			m_chunksDirty = true;
		}
		if (ImGui::SliderFloat("Base Grass Height", &m_maxGrassHeight, 0.2f, 15.0f, "%.2f m"))
		{
			m_chunksDirty = true;
		}
		ImGui::SliderFloat("Base Grass Width", &m_maxGrassWidth, 0.04f, 1.5f, "%.3f m");

		// Top-level interactive brush controls
		ImGui::Separator();
		if (m_brushActive)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.55f, 0.22f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.65f, 0.28f, 1.0f));
			if (ImGui::Button("BRUSH: ACTIVE (CLICK TO PAUSE)", ImVec2(-1, 30))) m_brushActive = false;
			ImGui::PopStyleColor(2);
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.22f, 0.12f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.65f, 0.28f, 0.18f, 1.0f));
			if (ImGui::Button("BRUSH: PAUSED (CLICK TO ACTIVATE)", ImVec2(-1, 30))) m_brushActive = true;
			ImGui::PopStyleColor(2);
		}

		int modeInt = static_cast<int>(m_brushMode);
		ImGui::RadioButton("Paint", &modeInt, 0);
		ImGui::SameLine();
		ImGui::RadioButton("Erase", &modeInt, 1);
		ImGui::SameLine();
		ImGui::RadioButton("Height Sculpt", &modeInt, 2);
		ImGui::SameLine();
		ImGui::RadioButton("Species", &modeInt, 3);
		m_brushMode = static_cast<BrushMode>(modeInt);

		const char* brushSpeciesLabels[] = {
			"0: Meadow Grass (Lush Green)",
			"1: Tall Pampas Reed (Susuki)",
			"2: Golden Wild Grass (Autumn)",
			"3: Low Groundcover (Carpet)",
			"Mixed Natural Blend (All 4)"
		};
		if (m_brushMode == BrushMode::Paint || m_brushMode == BrushMode::SpeciesPaint)
		{
			ImGui::Combo("Grass Species", &m_brushSpeciesSelection, brushSpeciesLabels, IM_ARRAYSIZE(brushSpeciesLabels));
		}

		ImGui::SliderFloat("Brush Radius", &m_brushRadius, 0.5f, 100.0f, "%.1f m");
		if (m_brushMode == BrushMode::Paint)
		{
			ImGui::SliderInt("Brush Density", &m_brushDensity, 1, 150);
			ImGui::SliderFloat("Min Spacing", &m_minSpacing, 0.0f, 3.0f, "%.2f m");
			ImGui::SliderFloat("Brush Min Height Scale", &m_minScale, 0.25f, 3.0f, "%.2fx");
			ImGui::SliderFloat("Brush Max Height Scale", &m_maxScale, 0.25f, 3.0f, "%.2fx");
			if (m_maxScale < m_minScale) m_maxScale = m_minScale;
			ImGui::Checkbox("Random Yaw", &m_randomYaw);
		}
		else if (m_brushMode == BrushMode::HeightSculpt)
		{
			ImGui::Checkbox("Raise Height (Uncheck = Lower)", &m_sculptRaise);
			if (m_sculptRaise)
			{
				ImGui::SliderFloat("Target Height Scale", &m_sculptTargetScale, 0.4f, 3.0f, "%.2fx");
			}
			ImGui::SliderFloat("Sculpt Strength", &m_sculptSpeed, 0.05f, 1.5f, "%.2f");
		}

		ImGui::Separator();
		if (ImGui::TreeNode("Grass Species Profiles (4 Types)"))
		{
			if (ImGui::Button("Mix Natural 4-Species Across Existing Field", ImVec2(-1, 26)))
			{
				MixSpeciesAcrossField();
			}

			const char* speciesNames[] = { "Meadow Grass", "Tall Pampas Reed", "Golden Wild", "Low Groundcover" };
			ImGui::Combo("Edit Species", &m_inspectorEditSpeciesIdx, speciesNames, IM_ARRAYSIZE(speciesNames));
			m_inspectorEditSpeciesIdx = std::clamp(m_inspectorEditSpeciesIdx, 0, static_cast<int>(kSpeciesCount) - 1);

			GrassSpeciesProfile& sp = m_species[m_inspectorEditSpeciesIdx];
			if (ImGui::SliderFloat("Species Height Multiplier", &sp.heightMultiplier, 0.2f, 4.0f, "%.2fx"))
			{
				m_chunksDirty = true;
			}
			ImGui::SliderFloat("Species Width Multiplier", &sp.widthMultiplier, 0.2f, 3.0f, "%.2fx");
			ImGui::SliderFloat("Species Wind/Bend Multiplier", &sp.bendMultiplier, 0.2f, 2.5f, "%.2fx");
			ImGui::SliderFloat("Species SSS Multiplier", &sp.sssMultiplier, 0.0f, 3.0f, "%.2fx");
			ImGui::ColorEdit3("Root Color", &sp.rootColor.x);
			ImGui::ColorEdit3("Mid Color", &sp.midColor.x);
			ImGui::ColorEdit3("Tip Color", &sp.tipColor.x);
			ImGui::ColorEdit3("Clump Accent Tint", &sp.accentColor.x);

			if (ImGui::Button("Reset All Species Defaults"))
			{
				InitDefaultSpeciesProfiles();
			}
			ImGui::TreePop();
		}

		if (ImGui::TreeNode("Chunking, GPU Culling & LOD Performance"))
		{
			ImGui::Checkbox("Enable Chunk + GPU Frustum Culling", &m_enableFrustumCulling);
			ImGui::Checkbox("Cull to Main Camera (Match Terrain)", &m_cullToMainCamera);
			ImGui::Checkbox("Freeze Culling Frustum", &m_freezeFrustum);
			ImGui::Checkbox("Show Grass Chunk Bounds (Green=Vis, Red=Culled)", &m_showChunkBounds);
			if (ImGui::SliderFloat("Spatial Chunk Size", &m_chunkSize, 32.0f, 512.0f, "%.0f m"))
			{
				m_chunksDirty = true;
			}
			ImGui::SliderFloat("LOD0 -> LOD1 (5-seg -> 3-seg)", &m_lod0Distance, 8.0f, 300.0f, "%.1f m");
			ImGui::SliderFloat("LOD1 -> LOD2 (3-seg -> 1-seg)", &m_lodSwitchDistance, 20.0f, 800.0f, "%.1f m");
			if (m_lodSwitchDistance < m_lod0Distance) m_lodSwitchDistance = m_lod0Distance;
			ImGui::SliderFloat("Far Thinning Start", &m_thinStartDistance, 30.0f, 1500.0f, "%.1f m");
			ImGui::SliderFloat("Max Render Distance", &m_maxRenderDistance, 50.0f, 3000.0f, "%.1f m");
			ImGui::SliderFloat("Min Far Density", &m_minFarDensity, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Far Coverage Width Boost", &m_farWidthBoost, 1.0f, 3.0f, "%.2fx");
			ImGui::SliderFloat("Far Anti-Alias Start", &m_farFilterStart, 10.0f, 200.0f, "%.1f m");
			ImGui::SliderFloat("Far Normal Smoothing", &m_farNormalConvergence, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Min Screen Width (px)", &m_minPixelWidth, 0.0f, 3.0f, "%.2f px");
			ImGui::TreePop();
		}

		if (ImGui::TreeNode("Blade Response, Trails & Shading"))
		{
			ImGui::Text("Quick Mood Presets:");
			if (ImGui::Button("Emerald Meadow")) ApplyVisualPreset(GrassPreset::EmeraldMeadow);
			ImGui::SameLine();
			if (ImGui::Button("Golden Pampas")) ApplyVisualPreset(GrassPreset::GoldenPampas);
			ImGui::SameLine();
			if (ImGui::Button("Silver Twilight")) ApplyVisualPreset(GrassPreset::SilverTwilight);

			ImGui::Separator();
			if (gameContext.windFieldSystem != nullptr && gameContext.windFieldSystem->HasActiveGlobalZone())
			{
				ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f), "Wind Field: Driven by active WindZoneComponent");
			}
			else
			{
				ImGui::TextDisabled("Wind Field: Engine default breeze (Attach WindZoneComponent to author wind)");
				if (m_owner != nullptr && m_owner->GetComponent<WindZoneComponent>() == nullptr)
				{
					if (ImGui::SmallButton("+ Attach WindZoneComponent"))
					{
						m_owner->AddComponent<WindZoneComponent>();
					}
				}
			}

			ImGui::Separator();
			ImGui::SliderFloat("Natural Rest Tilt", &m_restTiltRadians, 0.0f, 1.15f, "%.2f rad");
			ImGui::SliderFloat("Arch Bend Curve", &m_bend, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Secondary Tip Curl", &m_secondaryTipCurl, 0.0f, 1.5f, "%.2f");
			ImGui::SliderFloat("Grazing Anti-Alias Thicken", &m_viewThickenStrength, 0.0f, 2.0f, "%.2f");

			ImGui::Separator();
			ImGui::Checkbox("Persistent Bending Trail Clipmap", &m_enablePersistentTrail);
			if (m_enablePersistentTrail)
			{
				if (ImGui::SliderFloat("Trail Coverage Size", &m_trailWorldSize, 16.0f, 192.0f, "%.0f m"))
				{
					m_trailInitialized = false;
				}
				ImGui::SliderFloat("Trail Spring-Back Rate", &m_trailRecoveryRate, 0.15f, 6.0f, "%.2f /s");
				ImGui::SliderFloat("Trail Vertical Clearance", &m_trailMaxVerticalDist, 1.0f, 12.0f, "%.1f m");
			}

			ImGui::Separator();
			ImGui::SliderFloat("Voronoi Clump Scale", &m_clumpScale, 0.02f, 1.0f, "%.3f");
			ImGui::SliderFloat("Clump Cohesion Strength", &m_clumpStrength, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Clump Color Strength", &m_clumpColorStrength, 0.0f, 1.0f, "%.2f");
			ImGui::Checkbox("Blend Terrain Color Map", &m_useColorMap);
			ImGui::SliderFloat("Terrain Color Blend", &m_colorMapBlend, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Terrain Splat Root Blend", &m_terrainSplatBlend, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Terrain Normal Blend", &m_terrainNormalBlend, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("Root AO Darkness", &m_aoDarkness, 0.05f, 1.0f, "%.2f");
			ImGui::SliderFloat("Root AO Falloff Power", &m_aoPower, 0.3f, 3.0f, "%.2f");
			ImGui::Checkbox("Cast Near-Range Grass Shadows (LOD0)", &m_castShadows);
			ImGui::SliderFloat("Shadow Darkness", &m_shadowDarkness, 0.1f, 1.0f, "%.2f");
			ImGui::ColorEdit4("SSS Translucency (A=Strength)", &m_sssColor.x);
			ImGui::ColorEdit4("Wind Specular Sheen (A=Strength)", &m_specularColor.x);

			ImGui::Separator();
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.4f, 0.0f, 1.0f));
			if (ImGui::Button("Recompile Grass Shaders (CS/VS/PS Hot Reload)", ImVec2(-1, 28)))
			{
				m_isInitialized = false;
			}
			ImGui::PopStyleColor();
			ImGui::TreePop();
		}

		if (ImGui::TreeNode("Binary Data Storage (.bin) & Procedural Scatter"))
		{
			ImGui::InputText("New Asset Name", m_newAssetNameBuf, sizeof(m_newAssetNameBuf));
			if (ImGui::Button("Create & Save New .bin Asset"))
			{
				std::string newName = m_newAssetNameBuf;
				if (!newName.empty())
				{
					if (newName.size() < 4 || newName.substr(newName.size() - 4) != ".bin") newName += ".bin";
					if (newName.find('/') == std::string::npos && newName.find('\\') == std::string::npos)
					{
						newName = "Resources/Data/" + newName;
					}
					m_binaryDataPath = newName;
					m_foliageAssetID = INVALID_ASSET_ID;
					SaveInstancesToBinary(m_binaryDataPath);
				}
			}
			if (ImGui::Button("Save Binary (.bin)")) SaveInstancesToBinary(m_binaryDataPath);
			ImGui::SameLine();
			if (ImGui::Button("Reload Binary")) LoadInstancesFromBinary(m_binaryDataPath);
			ImGui::SameLine();
			if (ImGui::Button("Import JSON -> Bin"))
			{
				if (ImportLegacyJson(m_legacyJsonPath))
				{
					if (terrain)
					{
						for (auto& blade : m_blades)
						{
							float h = 0.0f;
							DirectX::SimpleMath::Vector3 norm = DirectX::SimpleMath::Vector3::Up;
							if (SampleTerrainHeightAndNormal(terrain, blade.worldPos.x, blade.worldPos.z, h, norm))
							{
								UpdatePackedTerrainNormal(blade, norm);
							}
						}
					}
					SaveInstancesToBinary(m_binaryDataPath);
				}
			}

			ImGui::Separator();
			ImGui::SliderInt("Procedural Blade Count", &m_proceduralTargetCount, 10000, 600000);
			ImGui::SliderFloat("Max Terrain Slope", &m_maxSlopeDegrees, 5.0f, 85.0f, "%.1f deg");
			if (ImGui::Button("Generate Multi-Species Procedural Meadow", ImVec2(-1, 26)) && terrain != nullptr)
			{
				GenerateProceduralField(terrain, m_proceduralTargetCount);
			}
			if (ImGui::Button("Clear All Grass Blades"))
			{
				ClearAll();
			}
			ImGui::TreePop();
		}

		// Viewport brush overlay & interactive painting/erasing/sculpting inside docked Scene View
		if (m_brushActive && terrain != nullptr)
		{
			RECT size = gameContext.deviceResources.GetOutputSize();
			float vpX = 0.0f;
			float vpY = 0.0f;
			float vpW = std::max(1.0f, static_cast<float>(size.right - size.left));
			float vpH = std::max(1.0f, static_cast<float>(size.bottom - size.top));

			const bool hasDockedSceneVp = (gameContext.sceneViewport.Width > 10.0f && gameContext.sceneViewport.Height > 10.0f);
			if (hasDockedSceneVp)
			{
				vpX = gameContext.sceneViewport.TopLeftX;
				vpY = gameContext.sceneViewport.TopLeftY;
				vpW = gameContext.sceneViewport.Width;
				vpH = gameContext.sceneViewport.Height;
			}
			else if (m_cachedViewport.Width > 0.0f && m_cachedViewport.Height > 0.0f)
			{
				vpX = m_cachedViewport.TopLeftX;
				vpY = m_cachedViewport.TopLeftY;
				vpW = m_cachedViewport.Width;
				vpH = m_cachedViewport.Height;
			}

			DirectX::SimpleMath::Viewport vp(vpX, vpY, vpW, vpH);
			DirectX::SimpleMath::Matrix view = m_hasSceneViewMatrices ? m_sceneViewMatrix : m_cachedView;
			DirectX::SimpleMath::Matrix proj = m_hasSceneViewMatrices ? m_sceneProjMatrix : m_cachedProj;
			if (std::abs(view.Determinant()) < 1e-5f && gameContext.mainCamera != nullptr)
			{
				view = gameContext.mainCamera->GetCameraData().viewMatrix;
				proj = gameContext.mainCamera->GetCameraData().projMatrix;
			}

			const ImVec2 mousePos = ImGui::GetMousePos();
			const bool mouseInVp = (mousePos.x >= vpX && mousePos.x <= vpX + vpW && mousePos.y >= vpY && mousePos.y <= vpY + vpH);
			const bool allowPaintInput = hasDockedSceneVp ? gameContext.isSceneViewHovered : !ImGui::GetIO().WantCaptureMouse;

			if (mouseInVp && allowPaintInput && std::abs(view.Determinant()) >= 1e-5f)
			{
				const DirectX::SimpleMath::Vector3 rayOrigin = vp.Unproject(DirectX::SimpleMath::Vector3(mousePos.x, mousePos.y, 0.0f), proj, view, DirectX::SimpleMath::Matrix::Identity);
				const DirectX::SimpleMath::Vector3 rayTarget = vp.Unproject(DirectX::SimpleMath::Vector3(mousePos.x, mousePos.y, 1.0f), proj, view, DirectX::SimpleMath::Matrix::Identity);
				DirectX::SimpleMath::Vector3 rayDir = rayTarget - rayOrigin;
				rayDir.Normalize();

				DirectX::SimpleMath::Vector3 hitPos, hitNormal;
				if (RaycastTerrain(terrain, rayOrigin, rayDir, hitPos, hitNormal))
				{
					m_hasTerrainHit = true;
					m_currentHitPos = hitPos;
					m_currentHitNormal = hitNormal;

					ImDrawList* drawList = ImGui::GetForegroundDrawList();
					const int segments = 40;
					std::vector<ImVec2> polyPoints;
					polyPoints.reserve(segments);
					for (int i = 0; i < segments; ++i)
					{
						const float angle = (static_cast<float>(i) / static_cast<float>(segments)) * DirectX::XM_2PI;
						const float px = hitPos.x + m_brushRadius * std::cos(angle);
						const float pz = hitPos.z + m_brushRadius * std::sin(angle);
						float py = hitPos.y;
						DirectX::SimpleMath::Vector3 dummyNorm;
						SampleTerrainHeightAndNormal(terrain, px, pz, py, dummyNorm);
						const DirectX::SimpleMath::Vector3 sp = vp.Project(DirectX::SimpleMath::Vector3(px, py + 0.25f, pz), proj, view, DirectX::SimpleMath::Matrix::Identity);
						if (sp.z > 0.0f && sp.z < 1.0f) polyPoints.push_back(ImVec2(sp.x, sp.y));
					}

					ImU32 outlineColor = IM_COL32(50, 255, 80, 255);
					ImU32 fillColor = IM_COL32(50, 255, 80, 35);
					const char* modeLabel = "PAINT";
					if (m_brushMode == BrushMode::Erase)
					{
						outlineColor = IM_COL32(255, 60, 60, 255);
						fillColor = IM_COL32(255, 60, 60, 35);
						modeLabel = "ERASE";
					}
					else if (m_brushMode == BrushMode::HeightSculpt)
					{
						outlineColor = IM_COL32(80, 180, 255, 255);
						fillColor = IM_COL32(80, 180, 255, 35);
						modeLabel = m_sculptRaise ? "HEIGHT +" : "HEIGHT -";
					}
					else if (m_brushMode == BrushMode::SpeciesPaint)
					{
						outlineColor = IM_COL32(255, 200, 60, 255);
						fillColor = IM_COL32(255, 200, 60, 35);
						modeLabel = "SPECIES";
					}

					if (polyPoints.size() >= 3)
					{
						drawList->AddConvexPolyFilled(polyPoints.data(), static_cast<int>(polyPoints.size()), fillColor);
						drawList->AddPolyline(polyPoints.data(), static_cast<int>(polyPoints.size()), outlineColor, ImDrawFlags_Closed, 2.5f);
					}

					const DirectX::SimpleMath::Vector3 centerSp = vp.Project(
						DirectX::SimpleMath::Vector3(hitPos.x, hitPos.y + 0.3f, hitPos.z),
						proj, view, DirectX::SimpleMath::Matrix::Identity
					);
					if (centerSp.z > 0.0f && centerSp.z < 1.0f)
					{
						const ImVec2 c(centerSp.x, centerSp.y);
						drawList->AddCircleFilled(c, 5.0f, IM_COL32(255, 255, 0, 255));
						char badge[96];
						snprintf(badge, sizeof(badge), "[%s] (R: %.1fm)", modeLabel, m_brushRadius);
						const ImVec2 txtSz = ImGui::CalcTextSize(badge);
						const ImVec2 txtPos(c.x + 14.0f, c.y - 12.0f);
						drawList->AddRectFilled(ImVec2(txtPos.x - 4.0f, txtPos.y - 2.0f), ImVec2(txtPos.x + txtSz.x + 4.0f, txtPos.y + txtSz.y + 2.0f), IM_COL32(15, 15, 15, 220), 4.0f);
						drawList->AddText(txtPos, outlineColor, badge);
					}

					if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && m_paintCooldown <= 0.0f)
					{
						if (m_brushMode == BrushMode::Paint) PaintInstances(terrain, hitPos);
						else if (m_brushMode == BrushMode::Erase) EraseInstances(hitPos);
						else if (m_brushMode == BrushMode::HeightSculpt) SculptHeightInstances(hitPos);
						else if (m_brushMode == BrushMode::SpeciesPaint) RepaintSpeciesInstances(hitPos);
						m_paintCooldown = 0.035f;
					}
				}
				else
				{
					m_hasTerrainHit = false;
				}
			}
		}
	}
#else
	void FoliageComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

	// ==================================================================================
	// BINARY SERIALIZATION (GRAS v3) & LEGACY MIGRATION
	// ==================================================================================

	std::string FoliageComponent::ResolveDataPath(const std::string& path, bool forWriting) const
	{
		namespace fs = std::filesystem;
		if (path.empty()) return path;

		const std::string filename = StringUtils::PathToUtf8(StringUtils::Utf8ToPath(path).filename());
		const std::string canonicalVirtual = (path.find('/') == std::string::npos && path.find('\\') == std::string::npos)
			? ("Resources/Data/" + filename)
			: path;

		if (forWriting)
		{
			return AssetRegistry::ResolveWritePath(canonicalVirtual);
		}

		std::error_code ec;
		const std::string resolved = AssetRegistry::ResolvePath(canonicalVirtual);
		if (!resolved.empty() && fs::exists(StringUtils::Utf8ToPath(resolved), ec)) return resolved;

		const std::string byDataDir = AssetRegistry::ResolvePath("Resources/Data/" + filename);
		if (!byDataDir.empty() && fs::exists(StringUtils::Utf8ToPath(byDataDir), ec)) return byDataDir;

		return path;
	}

	bool FoliageComponent::SaveInstancesToBinary(const std::string& path)
	{
		namespace fs = std::filesystem;
		const std::string resolvedPath = ResolveDataPath(path, true);
		const fs::path resolvedDiskPath = StringUtils::Utf8ToPath(resolvedPath);

		std::error_code ec;
		const fs::path parentDir = resolvedDiskPath.parent_path();
		if (!parentDir.empty())
		{
			fs::create_directories(parentDir, ec);
		}

		std::ofstream file(resolvedDiskPath, std::ios::binary | std::ios::trunc);
		if (!file.is_open())
		{
			OutputDebugStringA(("[FoliageComponent] Failed to write binary file: " + resolvedPath + "\n").c_str());
			return false;
		}

		// Header: 4-byte magic 'GRAS', version 3 (multi-species packed 20-byte instances), count, reserved.
		const char magic[4] = { 'G', 'R', 'A', 'S' };
		const uint32_t version = 3u;
		const uint32_t count = static_cast<uint32_t>(m_blades.size());
		const uint32_t reserved = 0u;

		file.write(magic, 4);
		file.write(reinterpret_cast<const char*>(&version), sizeof(version));
		file.write(reinterpret_cast<const char*>(&count), sizeof(count));
		file.write(reinterpret_cast<const char*>(&reserved), sizeof(reserved));

		if (count > 0u)
		{
			file.write(reinterpret_cast<const char*>(m_blades.data()), static_cast<std::streamsize>(count) * sizeof(GrassBladeInstance));
		}

		file.close();
		m_instancesModified = false;

		// Register or update the saved binary asset in AssetRegistry so Content Browser & Asset Picker show it immediately.
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			const std::string filename = StringUtils::PathToUtf8(StringUtils::Utf8ToPath(path).filename());
			const std::string canonicalVirtual = (path.find('/') == std::string::npos && path.find('\\') == std::string::npos)
				? ("Resources/Data/" + filename)
				: path;
			m_foliageAssetID = registry->GetOrRegisterPath(canonicalVirtual);
			registry->SaveRegistryIndex();
		}
		return true;
	}

	bool FoliageComponent::LoadInstancesFromBinary(const std::string& path)
	{
		const std::string resolvedPath = ResolveDataPath(path, false);
		std::ifstream file(StringUtils::Utf8ToPath(resolvedPath), std::ios::binary);
		if (!file.is_open()) return false;

		char magic[4] = {};
		file.read(magic, 4);
		if (file.gcount() != 4) return false;

		uint32_t version = 0u;
		uint32_t count = 0u;
		uint32_t reserved = 0u;
		file.read(reinterpret_cast<char*>(&version), sizeof(version));
		file.read(reinterpret_cast<char*>(&count), sizeof(count));
		file.read(reinterpret_cast<char*>(&reserved), sizeof(reserved));

		if (magic[0] == 'G' && magic[1] == 'R' && magic[2] == 'A' && magic[3] == 'S' && version == 3u)
		{
			m_blades.resize(count);
			if (count > 0u)
			{
				file.read(reinterpret_cast<char*>(m_blades.data()), static_cast<std::streamsize>(count) * sizeof(GrassBladeInstance));
			}
			m_spatialGridDirty = true;
			m_chunksDirty = true;
			m_gpuBufferDirty = true;
			m_instancesModified = false;
			m_needsNormalBakeFromTerrain = false;
			return true;
		}

		// Upgrade GRAS v2 -> v3 in-place: shift 12-bit hash down to 10 bits and clear top 2 species bits cleanly.
		if (magic[0] == 'G' && magic[1] == 'R' && magic[2] == 'A' && magic[3] == 'S' && version == 2u)
		{
			m_blades.resize(count);
			if (count > 0u)
			{
				file.read(reinterpret_cast<char*>(m_blades.data()), static_cast<std::streamsize>(count) * sizeof(GrassBladeInstance));
				for (auto& blade : m_blades)
				{
					const uint32_t normals = blade.packedSurface & 0xFFFFFu;
					const uint32_t hash10 = ((blade.packedSurface >> 22u) & 0x3FFu);
					const GrassSpecies sp = PickNaturalSpeciesForPosition(blade.worldPos.x, blade.worldPos.z, static_cast<float>(hash10) / 1023.0f);
					blade.packedSurface = normals | (hash10 << 20u) | ((static_cast<uint32_t>(sp) & 0x3u) << 30u);
				}
			}
			m_spatialGridDirty = true;
			m_chunksDirty = true;
			m_gpuBufferDirty = true;
			m_instancesModified = true;
			m_needsNormalBakeFromTerrain = false;
			return true;
		}

		if (magic[0] == 'F' && magic[1] == 'O' && magic[2] == 'L' && magic[3] == 'I' && version == 1u)
		{
			std::vector<LegacyFoliageInstanceV1> legacy(count);
			if (count > 0u)
			{
				file.read(reinterpret_cast<char*>(legacy.data()), static_cast<std::streamsize>(count) * sizeof(LegacyFoliageInstanceV1));
			}
			m_blades.clear();
			m_blades.reserve(count);
			for (const auto& inst : legacy)
			{
				if (inst.type != 0u) continue;
				const float hScale = std::clamp(inst.scale, 0.25f, 3.0f);
				const float lean = ComputeDeterministicBladeHash(inst.worldPos.x, inst.worldPos.z, inst.rotation);
				const GrassSpecies sp = PickNaturalSpeciesForPosition(inst.worldPos.x, inst.worldPos.z, lean);
				m_blades.push_back(PackGrassBladeInstance(inst.worldPos, inst.rotation, hScale, 1.0f, lean, DirectX::SimpleMath::Vector3::Up, sp));
			}
			m_spatialGridDirty = true;
			m_chunksDirty = true;
			m_gpuBufferDirty = true;
			m_instancesModified = true;
			m_needsNormalBakeFromTerrain = true;
			return true;
		}

		return false;
	}

	bool FoliageComponent::ImportLegacyJson(const std::string& path)
	{
		const std::string resolvedPath = ResolveDataPath(path, false);
		std::string text;
		{
			std::ifstream file(resolvedPath, std::ios::binary | std::ios::ate);
			if (!file.is_open()) return false;
			const std::streamsize size = file.tellg();
			if (size <= 0) return false;
			text.resize(static_cast<size_t>(size));
			file.seekg(0, std::ios::beg);
			if (!file.read(text.data(), size)) return false;
		}

		const size_t instKey = text.find("\"Instances\"");
		if (instKey == std::string::npos) return false;
		const size_t arrStart = text.find('[', instKey);
		if (arrStart == std::string::npos) return false;

		m_blades.clear();
		const size_t countKey = text.find("\"Count\"");
		if (countKey != std::string::npos && countKey < instKey)
		{
			const size_t colon = text.find(':', countKey);
			if (colon != std::string::npos)
			{
				const unsigned long hint = std::strtoul(text.c_str() + colon + 1, nullptr, 10);
				if (hint > 0ul && hint < 10000000ul) m_blades.reserve(hint);
			}
		}

		const char* s = text.c_str() + arrStart + 1;
		const char* end = text.c_str() + text.size();
		auto skipSep = [&s, end]()
		{
			while (s < end && (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t' || *s == ',')) ++s;
		};

		while (true)
		{
			skipSep();
			if (s >= end || *s == ']') break;
			if (*s != '[') break;
			++s;

			float vals[6] = {};
			bool ok = true;
			for (int n = 0; n < 6; ++n)
			{
				skipSep();
				char* next = nullptr;
				vals[n] = std::strtof(s, &next);
				if (next == s)
				{
					ok = false;
					break;
				}
				s = next;
			}
			while (s < end && *s != ']') ++s;
			if (s < end) ++s;
			if (!ok) break;

			if (static_cast<uint32_t>(vals[5]) != 0u) continue;
			const DirectX::SimpleMath::Vector3 pos(vals[0], vals[1], vals[2]);
			const float yaw = vals[3];
			const float hScale = std::clamp(vals[4], 0.25f, 3.0f);
			const float lean = ComputeDeterministicBladeHash(pos.x, pos.z, yaw);
			const float wScale = 0.85f + 0.35f * ComputeDeterministicBladeHash(pos.z, pos.x, yaw + 1.7f);
			const GrassSpecies sp = PickNaturalSpeciesForPosition(pos.x, pos.z, lean);
			m_blades.push_back(PackGrassBladeInstance(pos, yaw, hScale, wScale, lean, DirectX::SimpleMath::Vector3::Up, sp));
		}

		m_spatialGridDirty = true;
		m_chunksDirty = true;
		m_gpuBufferDirty = true;
		m_instancesModified = true;
		m_needsNormalBakeFromTerrain = true;
		return !m_blades.empty();
	}

	nlohmann::json FoliageComponent::Serialize()
	{
		nlohmann::json j;
		j["BinaryDataPath"] = m_binaryDataPath;
		j["BinaryAssetID"] = m_foliageAssetID;
		if (!m_targetTerrainActorName.empty())
		{
			j["TargetTerrainActor"] = m_targetTerrainActorName;
		}
		j["SecondaryTipCurl"] = m_secondaryTipCurl;
		j["EnablePersistentTrail"] = m_enablePersistentTrail;
		j["TrailWorldSize"] = m_trailWorldSize;
		j["TrailRecoveryRate"] = m_trailRecoveryRate;
		j["TrailMaxVerticalDist"] = m_trailMaxVerticalDist;

		j["ClumpScale"] = m_clumpScale;
		j["ClumpStrength"] = m_clumpStrength;
		j["ClumpColorStrength"] = m_clumpColorStrength;
		j["UseColorMap"] = m_useColorMap;
		j["ColorMapBlend"] = m_colorMapBlend;
		j["TerrainSplatBlend"] = m_terrainSplatBlend;
		j["CastShadows"] = m_castShadows;
		j["TerrainNormalBlend"] = m_terrainNormalBlend;
		j["AODarkness"] = m_aoDarkness;
		j["AOPower"] = m_aoPower;
		j["ShadowDarkness"] = m_shadowDarkness;
		j["ViewThickenStrength"] = m_viewThickenStrength;

		j["SSSColor"] = { m_sssColor.x, m_sssColor.y, m_sssColor.z, m_sssColor.w };
		j["SpecularColor"] = { m_specularColor.x, m_specularColor.y, m_specularColor.z, m_specularColor.w };

		nlohmann::json speciesArr = nlohmann::json::array();
		for (uint32_t s = 0; s < kSpeciesCount; ++s)
		{
			nlohmann::json sp;
			sp["RootColor"] = { m_species[s].rootColor.x, m_species[s].rootColor.y, m_species[s].rootColor.z, m_species[s].rootColor.w };
			sp["MidColor"] = { m_species[s].midColor.x, m_species[s].midColor.y, m_species[s].midColor.z, m_species[s].midColor.w };
			sp["TipColor"] = { m_species[s].tipColor.x, m_species[s].tipColor.y, m_species[s].tipColor.z, m_species[s].tipColor.w };
			sp["AccentColor"] = { m_species[s].accentColor.x, m_species[s].accentColor.y, m_species[s].accentColor.z, m_species[s].accentColor.w };
			sp["HeightMultiplier"] = m_species[s].heightMultiplier;
			sp["WidthMultiplier"] = m_species[s].widthMultiplier;
			sp["BendMultiplier"] = m_species[s].bendMultiplier;
			sp["SSSMultiplier"] = m_species[s].sssMultiplier;
			speciesArr.push_back(sp);
		}
		j["SpeciesProfiles"] = speciesArr;

		j["MaxGrassHeight"] = m_maxGrassHeight;
		j["GlobalHeightScale"] = m_globalHeightScale;
		j["MaxGrassWidth"] = m_maxGrassWidth;
		j["RestTiltRadians"] = m_restTiltRadians;
		j["Bend"] = m_bend;

		j["PlacementMode"] = static_cast<int>(m_placementMode);
		j["ProceduralTileSize"] = m_proceduralTileSize;
		j["ProceduralNearGridDim"] = m_proceduralNearGridDim;
		j["RoadExclusionThreshold"] = m_roadExclusionThreshold;
		j["MaxProceduralBlades"] = m_maxProceduralBlades;
		j["ChunkSize"] = m_chunkSize;
		j["Lod0Distance"] = m_lod0Distance;
		j["LodSwitchDistance"] = m_lodSwitchDistance;
		j["ThinStartDistance"] = m_thinStartDistance;
		j["MaxRenderDistance"] = m_maxRenderDistance;
		j["MinFarDensity"] = m_minFarDensity;
		j["FarWidthBoost"] = m_farWidthBoost;
		j["FarFilterStart"] = m_farFilterStart;
		j["FarNormalConvergence"] = m_farNormalConvergence;
		j["MinPixelWidth"] = m_minPixelWidth;
		j["EnableFrustumCulling"] = m_enableFrustumCulling;
		j["CullToMainCamera"] = m_cullToMainCamera;

		if (m_instancesModified || !std::filesystem::exists(ResolveDataPath(m_binaryDataPath, false)))
		{
			SaveInstancesToBinary(m_binaryDataPath);
		}
		return j;
	}

	void FoliageComponent::Deserialize(const nlohmann::json& data)
	{
		InitDefaultSpeciesProfiles();

		if (data.contains("SecondaryTipCurl")) m_secondaryTipCurl = data["SecondaryTipCurl"].get<float>();
		if (data.contains("EnablePersistentTrail")) m_enablePersistentTrail = data["EnablePersistentTrail"].get<bool>();
		if (data.contains("TrailWorldSize")) m_trailWorldSize = data["TrailWorldSize"].get<float>();
		if (data.contains("TrailRecoveryRate")) m_trailRecoveryRate = data["TrailRecoveryRate"].get<float>();
		if (data.contains("TrailMaxVerticalDist")) m_trailMaxVerticalDist = data["TrailMaxVerticalDist"].get<float>();

		if (data.contains("ClumpScale")) m_clumpScale = data["ClumpScale"].get<float>();
		if (data.contains("ClumpStrength")) m_clumpStrength = data["ClumpStrength"].get<float>();
		if (data.contains("ClumpColorStrength")) m_clumpColorStrength = data["ClumpColorStrength"].get<float>();
		if (data.contains("UseColorMap")) m_useColorMap = data["UseColorMap"].get<bool>();
		if (data.contains("ColorMapBlend")) m_colorMapBlend = data["ColorMapBlend"].get<float>();
		if (data.contains("TerrainSplatBlend")) m_terrainSplatBlend = data["TerrainSplatBlend"].get<float>();
		if (data.contains("CastShadows")) m_castShadows = data["CastShadows"].get<bool>();
		if (data.contains("TerrainNormalBlend")) m_terrainNormalBlend = data["TerrainNormalBlend"].get<float>();
		if (data.contains("AODarkness")) m_aoDarkness = data["AODarkness"].get<float>();
		if (data.contains("AOPower")) m_aoPower = data["AOPower"].get<float>();
		if (data.contains("ShadowDarkness")) m_shadowDarkness = data["ShadowDarkness"].get<float>();
		if (data.contains("ViewThickenStrength")) m_viewThickenStrength = data["ViewThickenStrength"].get<float>();

		auto readVec4FromObj = [](const nlohmann::json& obj, const char* key, DirectX::SimpleMath::Vector4& target)
		{
			if (obj.contains(key) && obj[key].is_array() && obj[key].size() >= 4)
			{
				const auto& c = obj[key];
				target = DirectX::SimpleMath::Vector4(c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), c[3].get<float>());
			}
		};

		readVec4FromObj(data, "SSSColor", m_sssColor);
		readVec4FromObj(data, "SpecularColor", m_specularColor);

		if (data.contains("SpeciesProfiles") && data["SpeciesProfiles"].is_array())
		{
			const auto& arr = data["SpeciesProfiles"];
			const size_t n = std::min(arr.size(), static_cast<size_t>(kSpeciesCount));
			for (size_t i = 0; i < n; ++i)
			{
				const auto& sp = arr[i];
				readVec4FromObj(sp, "RootColor", m_species[i].rootColor);
				readVec4FromObj(sp, "MidColor", m_species[i].midColor);
				readVec4FromObj(sp, "TipColor", m_species[i].tipColor);
				readVec4FromObj(sp, "AccentColor", m_species[i].accentColor);
				if (sp.contains("HeightMultiplier")) m_species[i].heightMultiplier = sp["HeightMultiplier"].get<float>();
				if (sp.contains("WidthMultiplier")) m_species[i].widthMultiplier = sp["WidthMultiplier"].get<float>();
				if (sp.contains("BendMultiplier")) m_species[i].bendMultiplier = sp["BendMultiplier"].get<float>();
				if (sp.contains("SSSMultiplier")) m_species[i].sssMultiplier = sp["SSSMultiplier"].get<float>();
			}
		}
		else if (data.contains("GrassRootColor") || data.contains("GrassTipColor"))
		{
			// Backwards-compatible mapping of legacy root/tip colors into Species 0 (Meadow Grass).
			readVec4FromObj(data, "GrassRootColor", m_species[0].rootColor);
			readVec4FromObj(data, "GrassTipColor", m_species[0].tipColor);
			m_species[0].midColor = DirectX::SimpleMath::Vector4::Lerp(m_species[0].rootColor, m_species[0].tipColor, 0.55f);
		}

		if (data.contains("MaxGrassHeight")) m_maxGrassHeight = data["MaxGrassHeight"].get<float>();
		if (data.contains("GlobalHeightScale")) m_globalHeightScale = data["GlobalHeightScale"].get<float>();
		if (data.contains("MaxGrassWidth")) m_maxGrassWidth = data["MaxGrassWidth"].get<float>();
		if (data.contains("RestTiltRadians")) m_restTiltRadians = data["RestTiltRadians"].get<float>();
		if (data.contains("Bend")) m_bend = data["Bend"].get<float>();

		if (data.contains("PlacementMode") && data["PlacementMode"].is_number_integer())
		{
			m_placementMode = static_cast<PlacementMode>(std::clamp(data["PlacementMode"].get<int>(), 0, 1));
		}
		if (data.contains("ProceduralTileSize")) m_proceduralTileSize = data["ProceduralTileSize"].get<float>();
		if (data.contains("ProceduralNearGridDim")) m_proceduralNearGridDim = data["ProceduralNearGridDim"].get<int>();
		if (data.contains("RoadExclusionThreshold")) m_roadExclusionThreshold = data["RoadExclusionThreshold"].get<float>();
		if (data.contains("MaxProceduralBlades")) m_maxProceduralBlades = data["MaxProceduralBlades"].get<int>();
		if (data.contains("ChunkSize")) m_chunkSize = data["ChunkSize"].get<float>();
		if (data.contains("Lod0Distance")) m_lod0Distance = data["Lod0Distance"].get<float>();
		if (data.contains("LodSwitchDistance")) m_lodSwitchDistance = data["LodSwitchDistance"].get<float>();
		if (data.contains("ThinStartDistance")) m_thinStartDistance = data["ThinStartDistance"].get<float>();
		if (data.contains("MaxRenderDistance")) m_maxRenderDistance = data["MaxRenderDistance"].get<float>();
		if (data.contains("MinFarDensity")) m_minFarDensity = data["MinFarDensity"].get<float>();
		if (data.contains("FarWidthBoost")) m_farWidthBoost = data["FarWidthBoost"].get<float>();
		if (data.contains("FarFilterStart")) m_farFilterStart = data["FarFilterStart"].get<float>();
		if (data.contains("FarNormalConvergence")) m_farNormalConvergence = data["FarNormalConvergence"].get<float>();
		if (data.contains("MinPixelWidth")) m_minPixelWidth = data["MinPixelWidth"].get<float>();
		if (data.contains("EnableFrustumCulling")) m_enableFrustumCulling = data["EnableFrustumCulling"].get<bool>();
		if (data.contains("CullToMainCamera")) m_cullToMainCamera = data["CullToMainCamera"].get<bool>();

		ClearAll();
		m_cachedTerrain = nullptr;
		m_foliageAssetID = INVALID_ASSET_ID;
		m_targetTerrainActorName.clear();

		if (data.contains("TargetTerrainActor") && data["TargetTerrainActor"].is_string())
		{
			m_targetTerrainActorName = data["TargetTerrainActor"].get<std::string>();
		}

		if (data.contains("BinaryAssetID") && data["BinaryAssetID"].is_number_unsigned())
		{
			m_foliageAssetID = data["BinaryAssetID"].get<AssetID>();
		}

		if (data.contains("BinaryDataPath"))
		{
			m_binaryDataPath = data["BinaryDataPath"].get<std::string>();
		}
		else if (data.contains("FoliageDataPath"))
		{
			m_legacyJsonPath = data["FoliageDataPath"].get<std::string>();
			if (m_legacyJsonPath.size() >= 5 && m_legacyJsonPath.substr(m_legacyJsonPath.size() - 5) == ".json")
			{
				m_binaryDataPath = m_legacyJsonPath.substr(0, m_legacyJsonPath.size() - 5) + ".bin";
			}
		}

		// Resolve latest virtual path from AssetRegistry if tracked by AssetID (survives Content Browser renames/moves).
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			if (m_foliageAssetID != INVALID_ASSET_ID)
			{
				if (const AssetMetadata* meta = registry->FindByID(m_foliageAssetID))
				{
					m_binaryDataPath = meta->virtualPath;
				}
			}
			else if (!m_binaryDataPath.empty())
			{
				if (const AssetMetadata* meta = registry->FindByPath(m_binaryDataPath))
				{
					m_foliageAssetID = meta->id;
				}
			}
		}

		bool loaded = LoadInstancesFromBinary(m_binaryDataPath);
		if (!loaded && !m_legacyJsonPath.empty())
		{
			loaded = ImportLegacyJson(m_legacyJsonPath);
		}
	}

	void FoliageComponent::InitializeAfterDeserialize(GameContext& gameContext)
	{
		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
		InitializeResources(device);

		TerrainComponent* terrain = FindTerrain(gameContext);
		SyncTerrainColorMap(device, terrain);

		if (m_needsNormalBakeFromTerrain && !m_blades.empty())
		{
			if (terrain != nullptr)
			{
				for (auto& blade : m_blades)
				{
					float sampledY = 0.0f;
					DirectX::SimpleMath::Vector3 sampledNorm = DirectX::SimpleMath::Vector3::Up;
					if (SampleTerrainHeightAndNormal(terrain, blade.worldPos.x, blade.worldPos.z, sampledY, sampledNorm))
					{
						UpdatePackedTerrainNormal(blade, sampledNorm);
					}
				}
			}
			m_needsNormalBakeFromTerrain = false;
			SaveInstancesToBinary(m_binaryDataPath);
		}
		else if (m_instancesModified && !m_blades.empty())
		{
			// Persist upgraded GRAS v3 binary cleanly after migrating from v2.
			SaveInstancesToBinary(m_binaryDataPath);
		}

		m_blades.shrink_to_fit();
		m_chunksDirty = true;
		m_gpuBufferDirty = true;
		UploadBladeBufferToGPU(device);
	}
}
