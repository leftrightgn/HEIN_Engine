#pragma once
#include "Common/json.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>

#ifndef HEIN_WITH_EDITOR
#define HEIN_WITH_EDITOR 1
#endif

struct GameContext;

namespace HEIN
{
	class Actor;

	/**
	 * @brief Maps source actor IDs and tags to their cloned counterparts during duplication.
	 */
	struct ActorRemapTable
	{
		std::unordered_map<uint32_t, uint32_t> idMap;
		std::unordered_map<std::wstring, std::wstring> tagMap;

		bool HasID(uint32_t oldID) const { return idMap.find(oldID) != idMap.end(); }

		// Swap an old actor ID for its newly duplicated copy if it belonged to the cloned tree
		uint32_t RemapID(uint32_t oldID) const
		{
			auto it = idMap.find(oldID);
			return (it != idMap.end()) ? it->second : oldID;
		}

		bool HasTag(const std::wstring& oldTag) const { return tagMap.find(oldTag) != tagMap.end(); }

		// Swap an old actor tag for its newly duplicated copy if it belonged to the cloned tree
		std::wstring RemapTag(const std::wstring& oldTag) const
		{
			auto it = tagMap.find(oldTag);
			return (it != tagMap.end()) ? it->second : oldTag;
		}
	};

	/**
	 * @brief Deterministic per-frame execution phases so simulation order never depends on component attachment order.
	 */
	enum class TickPhase : uint8_t
	{
		Intent = 0,
		StateAndLoadout = 1,
		Animation = 2,
		Locomotion = 3,
		Default = 4,
		PostPhysicsIK = 5,
		Attachments = 6
	};

	/**
	 * @brief Interface for all components attached to an Actor.
	 * 
	 * Provides lifecycle methods such as Update, Start, Draw, and serialization.
	 */
	class IComponent
	{
	protected:
		/** @brief Pointer to the Actor that owns this component. */
		Actor* m_owner;

	public:
		/**
		 * @brief Constructs the component with an owner.
		 * @param owner The Actor this component is attached to.
		 */
		IComponent(Actor* owner)
			: m_owner(owner)
		{
		}

		/** @brief Virtual destructor. */
		virtual ~IComponent() = default;

		/** @brief Declares which deterministic simulation phase owns this component's tick. */
		virtual TickPhase GetTickPhase() const noexcept { return TickPhase::Default; }

		/** @brief Opt-in flag allowing a component (e.g. pause menu controller) to update while simulation is paused. */
		virtual bool TickWhilePaused() const noexcept { return false; }

		/**
		 * @brief Updates the component.
		 * @param deltaTime The time elapsed since the last frame.
		 */
		virtual void Update(float deltaTime) = 0;

		/**
		 * @brief Late update called after all normal updates.
		 * @param deltaTime The time elapsed since the last frame.
		 */
		virtual void LateUpdate(float /*deltaTime*/) {}

		/** @brief Called when the component starts. */
		virtual void Start() {}

		/**
		 * @brief Draws the component (3D).
		 * @param gameContext The current game context.
		 * @param world The world matrix.
		 * @param view The view matrix.
		 * @param proj The projection matrix.
		 */
		virtual void Draw(
			GameContext& /*gameContext*/, 
			const DirectX::SimpleMath::Matrix& /*world*/, 
			const DirectX::SimpleMath::Matrix& /*view*/, 
			const DirectX::SimpleMath::Matrix& /*proj*/
		) {}

		virtual void DrawShadow(
			GameContext& /*gameContext*/, 
			const DirectX::SimpleMath::Matrix& /*lightViewProj*/
		) {}

		/**
		 * @brief Renders depth-only for the Z-prepass with null pixel shader for double rasterization rate.
		 */
		virtual void DrawDepthOnly(
			GameContext& /*gameContext*/,
			const DirectX::SimpleMath::Matrix& /*world*/,
			const DirectX::SimpleMath::Matrix& /*view*/,
			const DirectX::SimpleMath::Matrix& /*proj*/
		) {}

		/**
		 * @brief Draws transparent 3D VFX (e.g. weapon ribbon trails) after all opaque 3D geometry.
		 */
		virtual void DrawTransparent(
			GameContext& /*gameContext*/,
			const DirectX::SimpleMath::Matrix& /*world*/,
			const DirectX::SimpleMath::Matrix& /*view*/,
			const DirectX::SimpleMath::Matrix& /*proj*/
		) {}
		/** @brief Checks if this component draws dynamic world-space elements outside owner bounds (e.g. projectiles, waves). */
		virtual bool HasWorldSpaceDynamicDraw() const { return false; }

		/** @brief Checks if this component requires 2D drawing. */
		virtual bool Is2D() const { return false; }
		
		/**
		 * @brief Draws the component (2D).
		 * @param gameContext The current game context.
		 */
		virtual void Draw2D(GameContext& /*gameContext*/) {}

		/**
		 * @brief Draws properties in the inspector GUI.
		 * @param gameContext The current game context.
		 */
		virtual void OnInspectorGUI(GameContext& /*gamecontext*/) {}

		/** @brief Gets the name of the component. */
		virtual std::string GetComponentName() const { return "Unknown"; }

		/** @brief Serializes the component data to JSON. */
		virtual nlohmann::json Serialize() { return nlohmann::json(); }

		/** @brief Deserializes the component data from JSON. */
		virtual void Deserialize(const nlohmann::json& /*data*/) {}

		/** @brief Initializes the component after deserialization. */
		virtual void InitializeAfterDeserialize(GameContext& /*gameContext*/) {}

		/** @brief Rewires stored actor IDs or tags after an actor hierarchy is duplicated. */
		virtual void RemapActorReferences(const ActorRemapTable& /*remap*/) {}

		/** @brief Gets the owner Actor. */
		Actor* GetOwner() const { return m_owner; }

		/** @brief Gets the active GameContext bound to the owning ActorManager, or nullptr if unbound. */
		GameContext* GetGameContext() const noexcept;
	};
}
