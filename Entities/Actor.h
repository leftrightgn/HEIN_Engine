#pragma once
#include "../Components/IComponent.h"
#include "../Common/EngineTypes.h"
#include "Common/json.hpp"
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct GameContext;

namespace HEIN
{
	enum class ActorType
	{
		Default = 0,
		Player = 1,
		Enemy = 2,
		Items = 3,
		Enviroment = 4,
		Ghost = 5
	};

	class IComponent;
	class ActorManager;
	class SkinnedModelComponent;

	/// <summary>
	/// Represents an entity in the game world using a handle-based architecture.
	/// Actors are organized in a parent-child scene graph and do not hold direct pointers to each other.
	/// Relying on ActorIDs prevents dangling references and provides memory stability.
	/// </summary>
	class Actor
	{
	private:

		ActorID m_id;
		ActorType m_type;
		ActorManager* m_manager = nullptr;
		ActorID m_ownerID = INVALID_ACTOR_ID;
		ActorID m_parentID = INVALID_ACTOR_ID;
		std::vector<ActorID> m_childrensID;

		// Active SkinnedModel tracking for toggling between models (e.g. root motion vs non-root motion)
		int m_activeSkinnedModelIndex = 0;

		// Unity-style Visibility and Active state
		bool m_isVisible = true;
		bool m_isActive = true;
		bool m_enableFrustumCulling = true;
		bool m_isDestroying = false;

		// Per-Actor Time Dilation (Anticipation Wind-Up Pause) & Hitstop (Hit Freeze)
		float m_localTimeScale = 1.0f;
		float m_hitstopTimer = 0.0f;
		float m_unscaledDeltaTime = 0.016f;
		float m_effectiveDeltaTime = 0.016f;

		// Memory safe Array of Components
		std::vector<std::unique_ptr<HEIN::IComponent>> m_components;
		std::wstring m_tag;

		// Optional lineage back to the source .prefab.json asset when spawned via InstantiatePrefab.
		std::string m_sourcePrefabPath;
		std::wstring m_sourcePrefabRootTag;

	public:
		Actor(ActorID id, const std::wstring& tag = L"Actor");
		~Actor();
		bool IsDestroying() const noexcept { return m_isDestroying; }

		void BeginFrameTick(float deltaTime);
		void UpdatePhase(TickPhase phase);
		void EvaluateAnimationPhase();
		void LateUpdatePhase(TickPhase phase, float deltaTime);

		void Update(float deltaTime);
		void UpdatePaused(float rawDeltaTime);

		void LateUpdate(float deltaTime);

		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		void DrawComponents3D(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		void DrawDepthOnly(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		void DrawTransparent(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		);

		void Draw2D(GameContext& gameContext);

		void Start();

		#if HEIN_WITH_EDITOR
		void DrawInspector(GameContext& gameContext);
#else
		inline void DrawInspector(GameContext&) noexcept {}
#endif

		nlohmann::json Serialize(ActorManager* manager = nullptr);
		void Deserialize(const nlohmann::json& actorData, ActorManager* manager = nullptr);
		void InitializeAfterDeserialize(GameContext& gameContext);
		void RemapComponentActorReferences(const ActorRemapTable& remap);

		ActorID GetID() const { return m_id; }
		std::wstring GetTag() const { return m_tag; }
		void SetTag(const std::wstring& tag) { m_tag = tag; }

		void SetParent(ActorID id) { m_parentID = id; }
		ActorID GetParentID() const { return m_parentID; }
		
		void SetOwnerID(ActorID id) { m_ownerID = id; }
		ActorID GetOwnerID() const { return m_ownerID; }

		void SetActorType(ActorType type) { m_type = type; }
		ActorType GetActorType() const { return m_type; }

		ActorManager* GetActorManager() const noexcept { return m_manager; }
		void SetActorManager(ActorManager* manager) noexcept { m_manager = manager; }
		GameContext* GetGameContext() const noexcept;
		bool HasWorldSpaceDynamicDraw() const;

		// Unity-style Visibility & Active controls
		bool IsVisible() const { return m_isVisible; }
		void SetVisible(bool visible) { m_isVisible = visible; }
		bool IsActive() const { return m_isActive; }
		void SetActive(bool active);
		bool IsFrustumCullingEnabled() const { return m_enableFrustumCulling; }
		void SetEnableFrustumCulling(bool enable) { m_enableFrustumCulling = enable; }

		// Per-Actor Time-Scale & Hitstop (Hit Freeze) API
		void SetLocalTimeScale(float scale) { m_localTimeScale = std::max(0.0f, scale); }
		float GetLocalTimeScale() const { return m_localTimeScale; }
		void TriggerHitstop(float durationSeconds) { m_hitstopTimer = std::max(m_hitstopTimer, durationSeconds); }
		void TriggerHitstopFrames(int frames, float fps = 60.0f)
		{
			if (frames > 0 && fps > 0.0f)
			{
				TriggerHitstop(static_cast<float>(frames) / fps);
			}
		}
		bool IsHitstopped() const { return m_hitstopTimer > 0.0f; }
		float GetHitstopTimer() const { return m_hitstopTimer; }
		float GetEffectiveTimeScale() const { return (m_hitstopTimer > 0.0f) ? 0.0f : m_localTimeScale; }
		float GetUnscaledDeltaTime() const { return m_unscaledDeltaTime; }

		/// <summary>
		/// Adds a child to this actor's scene graph hierarchy.
		/// Used during CascadeTransforms to recursively calculate the world matrix:
		/// M_world = M_local * M_parent_world.
		/// </summary>
		void AddChild(ActorID id) { m_childrensID.push_back(id); }
		void RemoveChild(ActorID id)
		{
			m_childrensID.erase(
				std::remove(m_childrensID.begin(), m_childrensID.end(), id),
				m_childrensID.end()
			);
		}
		const std::vector<ActorID>& GetChildren() const { return m_childrensID; }
		
		// Template  Components
		// Creates a component, adds it to the Actor, and returns a pointer to it
		template <typename T, typename... TArgs>
		T* AddComponent(TArgs&&... mArgs)
		{
			// Create the new component, passing 'this' as the owner, plus any other arguments
			std::unique_ptr<T> newComponent = std::make_unique<T>(this, std::forward<TArgs>(mArgs)...);
			T* result = newComponent.get();

			m_components.push_back(std::move(newComponent));
			return result;
		}

		// Searches the Actor for a specific component type
		template <typename T>
		T* GetComponent()
		{
			if (m_isDestroying) return nullptr;
			for (std::unique_ptr<HEIN::IComponent>& comp : m_components)
			{
				if (!comp) continue;
				T* target = dynamic_cast<T*>(comp.get());
				if (target != nullptr)
				{
					return target;
				}
			}
			return nullptr;
		}

		// Searches the Actor for a read-only component type
		template <typename T>
		const T* GetComponent() const
		{
			if (m_isDestroying) return nullptr;
			for (const std::unique_ptr<HEIN::IComponent>& comp : m_components)
			{
				if (!comp) continue;
				const T* target = dynamic_cast<const T*>(comp.get());
				if (target != nullptr)
				{
					return target;
				}
			}
			return nullptr;
		}

		void RemoveComponent(HEIN::IComponent* componentToRemove)
		{
			if (!componentToRemove || m_isDestroying) return;
			for (auto it = m_components.begin(); it != m_components.end(); ++it)
			{
				if (it->get() == componentToRemove)
				{
					// Detach from vector before destroying so its destructor never sees a stale slot
					std::unique_ptr<HEIN::IComponent> doomed = std::move(*it);
					m_components.erase(it);
					doomed.reset();
					return;
				}
			}
		}

		template <typename T>
		std::vector<T*> GetComponents()
		{
			std::vector<T*> result;
			if (m_isDestroying) return result;
			for (std::unique_ptr<HEIN::IComponent>& comp : m_components)
			{
				if (!comp) continue;
				T* target = dynamic_cast<T*>(comp.get());
				if (target != nullptr)
				{
					result.push_back(target);
				}
			}
			return result;
		}

		/**
		 * @brief Visits every component of type T without allocating a temporary vector.
		 */
		template <typename T, typename Func>
		void ForEachComponent(Func&& func)
		{
			if (m_isDestroying) return;
			for (std::unique_ptr<HEIN::IComponent>& comp : m_components)
			{
				if (!comp) continue;
				if (T* target = dynamic_cast<T*>(comp.get()))
				{
					func(target);
				}
			}
		}

		// Skinned Model Management (Support switching between multiple models, e.g. with and without root motion)
		HEIN::SkinnedModelComponent* GetActiveSkinnedModel();
		int GetActiveSkinnedModelIndex() const { return m_activeSkinnedModelIndex; }
		void SetActiveSkinnedModelIndex(int index);
		void ToggleSkinnedModel();

		void SetSourcePrefab(const std::string& virtualPath, const std::wstring& rootTag)
		{
			m_sourcePrefabPath = virtualPath;
			m_sourcePrefabRootTag = rootTag;
		}
		const std::string& GetSourcePrefabPath() const noexcept { return m_sourcePrefabPath; }
		const std::wstring& GetSourcePrefabRootTag() const noexcept { return m_sourcePrefabRootTag; }
		bool HasSourcePrefab() const noexcept { return !m_sourcePrefabPath.empty(); }

	};

	// Explicit specialization so GetComponent<SkinnedModelComponent>() returns the active / visible model
	template <>
	HEIN::SkinnedModelComponent* Actor::GetComponent<HEIN::SkinnedModelComponent>();

}