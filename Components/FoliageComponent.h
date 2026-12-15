#pragma once
#include "IComponent.h"
#include "Assets/AssetTypes.h"
#include "SimpleMath.h"
#include "Common/json.hpp"
#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

namespace HEIN
{
	class TerrainComponent;

	/// <summary>
	/// Four distinct procedural grass blade species inspired by Ghost of Tsushima fields.
	/// </summary>
	enum class GrassSpecies : uint32_t
	{
		Meadow = 0,        // Lush emerald mid-height curved meadow blade
		TallPampas = 1,    // Tall sweeping Susuki pampas reed with feathered sunlit plume
		GoldenWild = 2,    // Warm autumn golden-ochre wild grass
		LowGroundcover = 3,// Short broad ground-hugging carpet tuft
		Count = 4
	};

	/// <summary>
	/// Compact 20-byte per-blade grass instance layout shared identically between
	/// binary disk storage, CPU arrays, and GPU StructuredBuffers.
	/// </summary>
	struct GrassBladeInstance
	{
		DirectX::XMFLOAT3 worldPos{ 0.0f, 0.0f, 0.0f }; // 12 bytes: World-space blade root position
		uint32_t packedTransform = 0;                    // 4 bytes: bits 0..11 yaw, 12..19 heightScale, 20..25 widthScale, 26..31 lean
		uint32_t packedSurface = 0;                      // 4 bytes: bits 0..9 normalX, 10..19 normalZ, 20..29 bladeHash, 30..31 speciesId
	};
	static_assert(sizeof(GrassBladeInstance) == 20, "GrassBladeInstance must remain 20 bytes to match HLSL StructuredBuffer layout.");

	/// <summary>
	/// Lightweight 12-byte vertex layout for procedural pointed-tip grass blade LOD meshes.
	/// </summary>
	struct GrassBladeVertex
	{
		float side;    // -1.0 left edge, 0.0 pointed tip, +1.0 right edge
		float heightT; // 0.0 root -> 1.0 tip
		float texU;    // 0.0 left -> 0.5 tip -> 1.0 right
	};

	/// <summary>
	/// Spatial world-space chunk partitioning blades into contiguous GPU buffer ranges
	/// for fast coarse CPU frustum/distance culling before per-blade GPU compute culling.
	/// </summary>
	struct GrassChunk
	{
		DirectX::BoundingBox worldBounds;
		uint32_t startIndex = 0;
		uint32_t bladeCount = 0;
		bool visibleThisFrame = false;
	};

	/// <summary>
	/// Editable, serializable visual & shape profile for each procedural grass species.
	/// </summary>
	struct GrassSpeciesProfile
	{
		DirectX::SimpleMath::Vector4 rootColor = DirectX::SimpleMath::Vector4(0.09f, 0.24f, 0.07f, 1.0f);
		DirectX::SimpleMath::Vector4 midColor = DirectX::SimpleMath::Vector4(0.24f, 0.52f, 0.12f, 1.0f);
		DirectX::SimpleMath::Vector4 tipColor = DirectX::SimpleMath::Vector4(0.56f, 0.74f, 0.22f, 1.0f);
		DirectX::SimpleMath::Vector4 accentColor = DirectX::SimpleMath::Vector4(0.95f, 0.86f, 0.48f, 1.0f);
		float heightMultiplier = 1.0f;
		float widthMultiplier = 1.0f;
		float bendMultiplier = 1.0f;
		float sssMultiplier = 1.0f;
	};

	/// <summary>
	/// High-performance Chunked + GPU-Driven Multi-Species Procedural Grass System:
	/// binary v3 storage, 2-level spatial chunk + GPU compute culling, 2-tier indirect LOD,
	/// 4 Ghost of Tsushima grass species, Voronoi clumping, arc-preserving dual-layer wind,
	/// opaque Early-Z shading, live height sculpting, and generic actor trampling.
	/// </summary>
	class FoliageComponent : public IComponent
	{
	public:
		enum class BrushMode
		{
			Paint = 0,
			Erase = 1,
			HeightSculpt = 2,
			SpeciesPaint = 3
		};

		enum class PlacementMode
		{
			BakedBinary = 0,
			ProceduralGpuTiles = 1
		};

		enum class GrassPreset
		{
			EmeraldMeadow = 0,
			GoldenPampas = 1,
			SilverTwilight = 2
		};

		static constexpr uint32_t kSpeciesCount = static_cast<uint32_t>(GrassSpecies::Count);

		// Top-level modifiable blade shape parameters exported live to the vertex shader.
		float m_maxGrassHeight = 2.6f;
		float m_globalHeightScale = 1.0f;
		float m_maxGrassWidth = 0.26f;
		float m_restTiltRadians = 0.40f;
		float m_bend = 0.55f;

	private:
		static constexpr uint32_t kLodCount = 3;
		static constexpr uint32_t kTelemetryRingCount = 2;
		static constexpr uint32_t kTrailResolution = 512u;
		static constexpr uint32_t kMaxTrailInteractors = 128u;
		static constexpr float kSpatialCellSize = 8.0f;

		// D3D11 Shaders & Pipeline States
		Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_cullShader;
		Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_placeShader;
		Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_trailUpdateShader;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> m_shadowVertexShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout;

		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cullConstantBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_placeConstantBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_trailConstantBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_shadowConstantBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_perFrameBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_settingsBuffer;

		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerWrap;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerClamp;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerPointWrap;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_shadowSampler;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizerState;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depthStencilState;

		// 3-Tier Procedural Pointed-Tip Blade Meshes (LOD0: 5-seg near, LOD1: 3-seg mid, LOD2: 1-seg far)
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_lodMeshVB[kLodCount];
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_lodMeshIB[kLodCount];
		uint32_t m_lodIndexCount[kLodCount] = {};

		// GPU-Driven Chunked / Procedural Tile Instance & Indirect Culling Buffers
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_allBladesBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_allBladesSRV;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_proceduralBladesBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_proceduralBladesSRV;
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_proceduralBladesUAV;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_proceduralCounterBuffer;
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_proceduralCounterUAV;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_lodVisibleBuffer[kLodCount];
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_lodVisibleSRV[kLodCount];
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_lodVisibleUAV[kLodCount];
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_lodIndirectArgs[kLodCount];
		uint32_t m_gpuBladeCapacity = 0;
		uint32_t m_lodVisibleCapacity = 0;
		uint32_t m_proceduralPoolCapacity = 0;
		bool m_gpuBufferDirty = true;
		bool m_chunksDirty = true;

#if HEIN_WITH_EDITOR
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_telemetryStaging[kTelemetryRingCount];
		uint32_t m_telemetryWriteSlot = 0;
		bool m_telemetryPending[kTelemetryRingCount] = {};
		uint32_t m_lastVisibleLod0Count = 0;
		uint32_t m_lastVisibleLod1Count = 0;
		uint32_t m_lastVisibleLod2Count = 0;
		uint32_t m_lastVisibleChunkCount = 0;
		uint32_t m_lastVisibleChunkBladeCount = 0;
		bool m_showChunkBounds = false;
#endif

		// CPU Master Blade Storage + Spatial Chunks + Editor Spacing Spatial Hash
		std::vector<GrassBladeInstance> m_blades;
		std::vector<GrassChunk> m_chunks;
		float m_chunkSize = 128.0f;
		std::unordered_map<uint64_t, std::vector<uint32_t>> m_spatialGrid;
		bool m_spatialGridDirty = true;

		// Textures & SRVs (Procedural wind noise, pre-baked Voronoi clump map, persistent trail clipmap, terrain color map)
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_windNoiseSRV;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_clumpMapSRV;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_colorMapSRV;
		std::wstring m_loadedColorMapPath;

		// Persistent World-Space Deformation Trail Clipmap (Ping-Pong 512x512 R16G16B16A16F)
		Microsoft::WRL::ComPtr<ID3D11Texture2D> m_trailTex[2];
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_trailSRV[2];
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_trailUAV[2];
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_interactorBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_interactorSRV;
		uint32_t m_trailReadIdx = 0u;
		float m_trailOriginX = 0.0f;
		float m_trailOriginZ = 0.0f;
		float m_trailWorldSize = 64.0f;
		float m_trailRecoveryRate = 1.25f;
		float m_trailMaxVerticalDist = 3.5f;
		float m_pendingTrailDeltaTime = 0.0f;
		bool m_enablePersistentTrail = true;
		bool m_trailInitialized = false;

		// Binary Data Storage (connected to AssetRegistry / Content Browser + legacy JSON migration)
		AssetID m_foliageAssetID = INVALID_ASSET_ID;
		std::string m_binaryDataPath = "Resources/Data/FoliageData.bin";
		std::string m_legacyJsonPath = "Resources/Data/FoliageData.json";
		std::string m_targetTerrainActorName;
		char m_newAssetNameBuf[128] = "SceneFoliageData.bin";
		bool m_needsNormalBakeFromTerrain = false;

		// Blade Wind-Response Animation Controls (Global/Local Wind is authored via WindZoneComponent)
		float m_secondaryTipCurl = 0.35f;
		float m_timeAccumulator = 0.0f;

		// 4 Grass Species Profiles & Painterly Shading Settings
		GrassSpeciesProfile m_species[kSpeciesCount];
		float m_clumpScale = 0.10f;
		float m_clumpStrength = 0.65f;
		float m_clumpColorStrength = 0.32f;
		DirectX::SimpleMath::Vector4 m_sssColor = DirectX::SimpleMath::Vector4(0.88f, 0.96f, 0.42f, 0.65f);
		DirectX::SimpleMath::Vector4 m_specularColor = DirectX::SimpleMath::Vector4(1.0f, 0.96f, 0.84f, 0.28f);
		float m_aoDarkness = 0.52f;
		float m_aoPower = 1.05f;
		float m_terrainNormalBlend = 0.68f;
		float m_colorMapBlend = 0.40f;
		float m_terrainSplatBlend = 0.55f;
		float m_shadowDarkness = 0.48f;
		float m_viewThickenStrength = 0.70f;
		bool m_useColorMap = true;
		bool m_castShadows = false;
		bool m_hasShadowInputReady = false;
		ID3D11ShaderResourceView* m_lastShadowBladesSRV = nullptr;

		// Hierarchical Chunk / GPU Procedural Tile Culling & 3-Tier Distance LOD Settings
		PlacementMode m_placementMode = PlacementMode::BakedBinary;
		float m_proceduralTileSize = 16.0f;
		int m_proceduralNearGridDim = 32;
		float m_roadExclusionThreshold = 0.35f;
		int m_maxProceduralBlades = 262144;
		bool m_enableFrustumCulling = true;
		bool m_cullToMainCamera = true;
		bool m_freezeFrustum = false;
		DirectX::SimpleMath::Vector4 m_frozenPlanes[6] = {};
		DirectX::SimpleMath::Vector3 m_frozenCameraPos = DirectX::SimpleMath::Vector3::Zero;
		float m_lod0Distance = 35.0f;
		float m_lodSwitchDistance = 140.0f;
		float m_thinStartDistance = 280.0f;
		float m_maxRenderDistance = 900.0f;
		float m_minFarDensity = 0.28f;
		float m_farWidthBoost = 1.65f;
		float m_farFilterStart = 30.0f;
		float m_farNormalConvergence = 0.85f;
		float m_minPixelWidth = 1.15f;

		// Editor Brush, Height Sculpt & Procedural Scatter Settings
		bool m_brushActive = true;
		BrushMode m_brushMode = BrushMode::Paint;
		int m_brushSpeciesSelection = 4; // 0..3 = specific species, 4 = Mixed Natural Blend
		bool m_sculptRaise = true;
		float m_sculptTargetScale = 2.0f;
		float m_sculptSpeed = 0.45f;
		float m_brushRadius = 15.0f;
		int m_brushDensity = 36;
		float m_minSpacing = 0.25f;
		float m_minScale = 0.80f;
		float m_maxScale = 1.35f;
		float m_maxSlopeDegrees = 65.0f;
		int m_proceduralTargetCount = 150000;
		bool m_randomYaw = true;
		float m_paintCooldown = 0.0f;
		int m_inspectorEditSpeciesIdx = 0;

		// Cached Terrain & Separate Scene View Camera State for Editor Raycasting
		TerrainComponent* m_cachedTerrain = nullptr;
		DirectX::SimpleMath::Matrix m_sceneViewMatrix = DirectX::SimpleMath::Matrix::Identity;
		DirectX::SimpleMath::Matrix m_sceneProjMatrix = DirectX::SimpleMath::Matrix::Identity;
		bool m_hasSceneViewMatrices = false;
		DirectX::SimpleMath::Matrix m_cachedView = DirectX::SimpleMath::Matrix::Identity;
		DirectX::SimpleMath::Matrix m_cachedProj = DirectX::SimpleMath::Matrix::Identity;
		D3D11_VIEWPORT m_cachedViewport = {};
		bool m_hasTerrainHit = false;
		DirectX::SimpleMath::Vector3 m_currentHitPos = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_currentHitNormal = DirectX::SimpleMath::Vector3::Up;

		bool m_isInitialized = false;
		bool m_instancesModified = false;

	public:
		FoliageComponent(Actor* owner);
		~FoliageComponent() = default;

		std::string GetComponentName() const override { return "FoliageComponent"; }

		void Start() override;
		void Update(float deltaTime) override;
		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;
		void DrawShadow(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& lightViewProj
		) override;

		void OnInspectorGUI(GameContext& gameContext) override;
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void InitializeAfterDeserialize(GameContext& gameContext) override;

		// Grass Blade Management API
		void AddGrassBlade(
			const DirectX::SimpleMath::Vector3& position,
			float yawRadians,
			float heightScale,
			float widthScale,
			float stiffnessLean,
			const DirectX::SimpleMath::Vector3& terrainNormal,
			GrassSpecies species = GrassSpecies::Meadow
		);
		void ClearAll();
		size_t GetBladeCount() const { return m_blades.size(); }
		size_t GetChunkCount() const { return m_chunks.size(); }
		void ApplyVisualPreset(GrassPreset preset);
		void MixSpeciesAcrossField();

		// Binary Data Storage API (with Legacy JSON / v1 / v2 Migration)
		bool SaveInstancesToBinary(const std::string& path);
		bool LoadInstancesFromBinary(const std::string& path);
		bool ImportLegacyJson(const std::string& path);
		std::string ResolveDataPath(const std::string& path, bool forWriting) const;
		const std::string& GetBinaryDataPath() const { return m_binaryDataPath; }
		void SetBinaryDataPath(const std::string& path) { m_binaryDataPath = path; }

		// Procedural Multi-Species Field Population
		void GenerateProceduralField(TerrainComponent* terrain, int targetBladeCount);

	private:
		void InitDefaultSpeciesProfiles();
		bool InitializeResources(ID3D11Device* device);
		void BuildBladeLodMeshes(ID3D11Device* device);
		void BuildProceduralWindTexture(ID3D11Device* device);
		void BuildVoronoiClumpTexture(ID3D11Device* device);
		void UpdatePersistentTrail(
			ID3D11DeviceContext* context,
			GameContext& gameContext,
			const DirectX::SimpleMath::Vector3& focusPos
		);
		void SyncTerrainColorMap(ID3D11Device* device, TerrainComponent* terrain);
		void RebuildSpatialChunks();
		void EnsureLodVisibleBuffers(ID3D11Device* device, uint32_t requiredCapacity);
		void EnsureProceduralGpuBuffers(ID3D11Device* device, uint32_t requiredCapacity);
		void UploadBladeBufferToGPU(ID3D11Device* device);
		bool LoadTexture(ID3D11Device* device, const std::wstring& path, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& outSrv);

		// Editor Spatial Grid Helpers
		uint64_t ComputeSpatialKey(float worldX, float worldZ) const;
		void EnsureSpatialGridBuilt();
		bool HasNearbyBladeWithinSpacing(float worldX, float worldZ, float minSpacingSq);

		// Terrain Query Helpers
		TerrainComponent* FindTerrain(GameContext& gameContext);
		bool RaycastTerrain(
			TerrainComponent* terrain,
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			DirectX::SimpleMath::Vector3& outHitPos,
			DirectX::SimpleMath::Vector3& outHitNormal
		);
		bool GetLocalTerrainHeightAndNormal(
			TerrainComponent* terrain,
			float localX,
			float localZ,
			float& outLocalHeight,
			DirectX::SimpleMath::Vector3& outLocalNormal
		);
		bool SampleTerrainHeightAndNormal(
			TerrainComponent* terrain,
			float worldX,
			float worldZ,
			float& outHeight,
			DirectX::SimpleMath::Vector3& outNormal
		);

		// Editor Painting, Sculpting & Species Repainting Helpers
		GrassSpecies PickNaturalSpeciesForPosition(float worldX, float worldZ, float randVal) const;
		void PaintInstances(TerrainComponent* terrain, const DirectX::SimpleMath::Vector3& center);
		void EraseInstances(const DirectX::SimpleMath::Vector3& center);
		void SculptHeightInstances(const DirectX::SimpleMath::Vector3& center);
		void RepaintSpeciesInstances(const DirectX::SimpleMath::Vector3& center);
	};
}
