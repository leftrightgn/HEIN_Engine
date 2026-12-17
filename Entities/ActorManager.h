#pragma once
#include "Entities/Actor.h"
#include "Assets/AssetTypes.h"
#include "Common/ShaderStructures.h"
#include <cstdint>
#include <typeindex>
#include <vector>

namespace HEIN
{
	class ColliderComponent;
	class ICollisionShapeProvider;
	class LightComponent;
	class FogComponent;
	class StaticModelComponent;
	class SkinnedModelComponent;
	class TerrainComponent;
	class ParticleComponent;

	struct RenderProxy
	{
		DirectX::SimpleMath::Matrix worldMatrix = DirectX::SimpleMath::Matrix::Identity;
		DirectX::BoundingSphere worldBounds{ DirectX::SimpleMath::Vector3::Zero, 1.0f };
		Actor* actor = nullptr;
		StaticModelComponent* staticModel = nullptr;
		SkinnedModelComponent* skinnedModel = nullptr;
		TerrainComponent* terrain = nullptr;
		ParticleComponent* particle = nullptr;
		LightComponent* light = nullptr;
		std::vector<ICollisionShapeProvider*> shapeProviders;
		float sqDistToCam = 0.0f;
		bool isGhost = false;
		bool canCull = false;
	};

	struct alignas(16) SIMDFrustumPlanes
	{
		DirectX::XMMATRIX first4T = DirectX::XMMatrixIdentity();
		DirectX::XMMATRIX last2T = DirectX::XMMatrixIdentity();

		static SIMDFrustumPlanes FromViewProj(const DirectX::SimpleMath::Matrix& vp) noexcept
		{
			const DirectX::XMVECTOR left = DirectX::XMPlaneNormalize(
				DirectX::XMVectorSet(vp._14 + vp._11, vp._24 + vp._21, vp._34 + vp._31, vp._44 + vp._41));
			const DirectX::XMVECTOR right = DirectX::XMPlaneNormalize(
				DirectX::XMVectorSet(vp._14 - vp._11, vp._24 - vp._21, vp._34 - vp._31, vp._44 - vp._41));
			const DirectX::XMVECTOR bottom = DirectX::XMPlaneNormalize(
				DirectX::XMVectorSet(vp._14 + vp._12, vp._24 + vp._22, vp._34 + vp._32, vp._44 + vp._42));
			const DirectX::XMVECTOR top = DirectX::XMPlaneNormalize(
				DirectX::XMVectorSet(vp._14 - vp._12, vp._24 - vp._22, vp._34 - vp._32, vp._44 - vp._42));
			const DirectX::XMVECTOR nearP = DirectX::XMPlaneNormalize(
				DirectX::XMVectorSet(vp._13, vp._23, vp._33, vp._43));
			const DirectX::XMVECTOR farP = DirectX::XMPlaneNormalize(
				DirectX::XMVectorSet(vp._14 - vp._13, vp._24 - vp._23, vp._34 - vp._33, vp._44 - vp._43));

			SIMDFrustumPlanes out;
			out.first4T = DirectX::XMMatrixTranspose(DirectX::XMMATRIX(left, right, bottom, top));
			out.last2T = DirectX::XMMatrixTranspose(DirectX::XMMATRIX(nearP, farP, farP, farP));
			return out;
		}

		bool IntersectsSphere(const DirectX::BoundingSphere& sphere) const noexcept
		{
			const DirectX::XMVECTOR cx = DirectX::XMVectorReplicate(sphere.Center.x);
			const DirectX::XMVECTOR cy = DirectX::XMVectorReplicate(sphere.Center.y);
			const DirectX::XMVECTOR cz = DirectX::XMVectorReplicate(sphere.Center.z);
			const DirectX::XMVECTOR negR = DirectX::XMVectorReplicate(-sphere.Radius);

			DirectX::XMVECTOR d0 = DirectX::XMVectorMultiplyAdd(cx, first4T.r[0], first4T.r[3]);
			d0 = DirectX::XMVectorMultiplyAdd(cy, first4T.r[1], d0);
			d0 = DirectX::XMVectorMultiplyAdd(cz, first4T.r[2], d0);
			if (!DirectX::XMVector4GreaterOrEqual(d0, negR))
			{
				return false;
			}

			DirectX::XMVECTOR d1 = DirectX::XMVectorMultiplyAdd(cx, last2T.r[0], last2T.r[3]);
			d1 = DirectX::XMVectorMultiplyAdd(cy, last2T.r[1], d1);
			d1 = DirectX::XMVectorMultiplyAdd(cz, last2T.r[2], d1);
			return DirectX::XMVector4GreaterOrEqual(d1, negR);
		}
	};

	struct CachedLightingEnvironment
	{
		LightComponent* directionalLight = nullptr;
		int pointLightCount = 0;
		PointLightData pointLights[8] = {};
		FogComponent* fog = nullptr;
		DirectX::SimpleMath::Vector4 SH_Ar = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.2f);
		DirectX::SimpleMath::Vector4 SH_Ag = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.2f);
		DirectX::SimpleMath::Vector4 SH_Ab = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.2f);
		DirectX::SimpleMath::Vector4 indirectParams = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 0.2f, 0.0f);
		bool useDirectOverride = false;
		DirectX::SimpleMath::Vector3 overrideLightPos = DirectX::SimpleMath::Vector3(0.0f, 10.0f, 0.0f);
		DirectX::SimpleMath::Vector3 overrideLightDir = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f);
		DirectX::SimpleMath::Vector4 overrideLightColor = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
		float overrideLightIntensity = 1.0f;
		DirectX::SimpleMath::Vector4 overrideGroundAmbient = DirectX::SimpleMath::Vector4(0.35f, 0.35f, 0.40f, 1.0f);
		DirectX::SimpleMath::Vector4 overrideSkyAmbient = DirectX::SimpleMath::Vector4(0.55f, 0.58f, 0.65f, 1.0f);
	};

	// Primary storage container and lifecycle manager for all entities in the scene.
	// Uses a handle-based memory layout (ActorID map) to ensure memory stability.
	// Systems pass ActorID (uint32_t) integers instead of raw pointers to prevent dangling references.
	class ActorManager
	{
	private:

		ActorID m_nextID = 1;
		GameContext* m_gameContext = nullptr;

		std::unordered_map<ActorID, std::unique_ptr<Actor>> m_actors;

		std::vector<ActorID> m_pendingDestorys;

		Actor* DuplicateActorHierarchyPass(
			Actor* sourceActor,
			ActorID newParentID,
			ActorRemapTable& remap,
			std::vector<Actor*>& outClonedActors
		);

	public:

		ActorManager() = default;
		~ActorManager() = default;

		void SetGameContext(GameContext* context) noexcept { m_gameContext = context; }
		GameContext* GetGameContext() const noexcept { return m_gameContext; }

		Actor* CreateActor(const std::wstring& tag);

		// Queues an actor for destruction at the end of the frame (Phase D).
		// Ensures no dangling pointers during the current frame's iteration.
		void DestroyID(ActorID id);
		void DeleteActor(ActorID id);

		Actor* GetActor(ActorID id);
		bool HasActor(ActorID id) const { return m_actors.find(id) != m_actors.end(); }
		Actor* GetActorByName(const std::wstring& name);
		Actor* GetFirstActorByType(ActorType type) const;
		std::vector<Actor*> GetActorsByType(ActorType type) const;

		void BeginFrameTickAll(float deltaTime);
		void UpdatePhaseAll(TickPhase phase);
		void EvaluateAnimationsAll();
		void LateUpdatePhaseAll(TickPhase phase, float deltaTime);

		void UpdateAll(float deltaTime);
		void UpdatePausedAll(float rawDeltaTime);

		void LateUpdateAll(float deltaTime);

		// Traverses the parent-child scene graph and recalculates world matrices.
		// Formula: M_world = M_local * M_parent_world (if parent exists)
		void UpdateAllHierarchies();
		void BuildRenderProxies();
		void DispatchSkinningAll(GameContext& gameContext);
		void DrawAll(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		void Draw3D(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		// Builds queues and draws front-to-back opaque geometry.
		void DrawOpaque3D(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		// Draws queued ghost actors and 3D particles back-to-front over opaque and skybox pixels.
		void DrawTransparent3D(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		void DrawDepthPrePass(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		void Draw2DAll(
			GameContext& gameContext
		);

		void DrawAllShadows(
			GameContext& gameContext, 
			const DirectX::SimpleMath::Matrix& lightViewProj
		);
		// Called at the end of the frame (Phase D) to safely delete all queued actors.
		void CleanUpDestroyedActors();

		const std::unordered_map<ActorID, std::unique_ptr<Actor>>& GetAllActors() const { return m_actors; }

		nlohmann::json Serialize();
		void Deserialize(const nlohmann::json& sceneData);
		void InitializeAfterDeserialize(GameContext& gameContext);

		Actor* DuplicateActor(Actor* sourceActor, GameContext& gameContext, ActorID newParentID = INVALID_ACTOR_ID);

		Actor* InstantiatePrefab(
			const AssetRef& prefabRef,
			GameContext& gameContext,
			const DirectX::SimpleMath::Vector3* worldSpawnPos = nullptr,
			ActorID parentID = INVALID_ACTOR_ID
		);

		bool SaveActorAsPrefab(
			Actor* rootActor,
			GameContext& gameContext,
			const std::string& virtualPath,
			AssetID* outAssetID = nullptr,
			std::string* outError = nullptr
		);

		// Walks parent links upward to locate the owning prefab root actor (if spawned from a prefab).
		Actor* FindPrefabRoot(Actor* actor) const;

		// Writes the owning prefab root hierarchy cleanly back to its source .prefab.json asset.
		bool ApplyActorToSourcePrefab(
			Actor* anyActorInPrefab,
			GameContext& gameContext,
			std::string* outError = nullptr
		);

		void SetParent(ActorID childID, ActorID newParentID, bool keepWorldTransform = true);
		bool IsDescendantOf(ActorID potentialChild, ActorID potentialParent) const;

		void ClearAllActors();
		void ReleaseEditorResources();

		void RefreshLightingCache(const DirectX::BoundingFrustum* cameraFrustum = nullptr);
		const CachedLightingEnvironment& GetCachedLighting() const noexcept { return m_cachedLighting; }

		void InvalidateComponentCache() const noexcept
		{
			m_componentCacheDirty = true;
			m_renderProxiesDirty = true;
		}

		template <typename T>
		const std::vector<T*>& GetActiveComponents() const
		{
			if (m_componentCacheDirty)
			{
				m_componentCache.clear();
				m_componentCacheDirty = false;
			}
			const std::type_index key(typeid(T));
			auto it = m_componentCache.find(key);
			if (it == m_componentCache.end())
			{
				std::vector<void*>& rawVec = m_componentCache[key];
				for (const auto& [id, actor] : m_actors)
				{
					if (!actor || !actor->IsActive()) continue;
					for (T* comp : actor->GetComponents<T>())
					{
						if (comp)
						{
							rawVec.push_back(static_cast<void*>(comp));
						}
					}
				}
				it = m_componentCache.find(key);
			}
			return reinterpret_cast<const std::vector<T*>&>(it->second);
		}

	private:

		CachedLightingEnvironment m_cachedLighting = {};
		mutable std::unordered_map<std::type_index, std::vector<void*>> m_componentCache;
		mutable bool m_componentCacheDirty = true;

		std::vector<RenderProxy> m_renderProxies;
		std::vector<uint32_t> m_opaqueIndices;
		std::vector<uint32_t> m_ghostIndices;
		std::vector<uint32_t> m_transparentIndices;
		mutable bool m_renderProxiesDirty = true;

		// internal helper for scene graph map: recursively applies parent transform to children
		void CascadeTransforms(ActorID parentID);
	};
}
