#pragma once
#include "Components/IComponent.h"
#include "Entities/Actor.h"
#include <SimpleMath.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace HEIN
{
	class ActorManager;
	class TransformComponent;

	/**
	 * @brief Stores team/channel bits, target query bits, runtime padlock locks, and optional spatial target tracking for any actor.
	 */
	class FactionComponent : public IComponent
	{
	public:
		static constexpr size_t kMaxDisplayedChannels = 8;

	private:
		uint32_t m_factionMask = 1u;
		uint32_t m_hostileMask = 0u;

		// Designer's saved master switch (true = this actor can normally be targeted)
		bool m_isTargetable = true;
		DirectX::SimpleMath::Vector3 m_lockOnOffset = DirectX::SimpleMath::Vector3(0.0f, 8.0f, 0.0f);

		// Temporary padlocks placed by any system using its own "this" pointer.
		// Because locks are just caller addresses, the engine never hardcodes game state names.
		std::vector<const void*> m_targetLocks;

		// Human-readable channel labels configured by the game project (replaces "Faction 0..7").
		static std::array<std::string, kMaxDisplayedChannels> s_channelNames;

		// Optional spatial target sensor & lock-on tracking state
		ActorManager* m_actorManager = nullptr;
		TransformComponent* m_transform = nullptr;
		ActorID m_targetID = INVALID_ACTOR_ID;
		DirectX::SimpleMath::Vector3 m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
		float m_distanceToTarget = 0.0f;
		bool m_isLockedOn = false;
		float m_maxTrackingRange = 600.0f;
		bool m_autoAcquire = false;
		float m_retargetInterval = 0.25f;
		float m_switchHysteresis = 0.80f;
		float m_retargetTimer = 0.0f;

	public:
		explicit FactionComponent(Actor* owner, ActorManager* manager = nullptr);

		void Start() override;
		void Update(float deltaTime) override;
		TickPhase GetTickPhase() const noexcept override { return TickPhase::Intent; }
		std::string GetComponentName() const override { return "FactionComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		uint32_t GetFactionMask() const noexcept { return m_factionMask; }
		void SetFactionMask(uint32_t mask) noexcept { m_factionMask = mask; }

		uint32_t GetHostileMask() const noexcept { return m_hostileMask; }
		void SetHostileMask(uint32_t mask) noexcept { m_hostileMask = mask; }

		bool IsAuthoredTargetable() const noexcept { return m_isTargetable; }
		bool IsTargetable() const noexcept;
		void SetTargetable(bool targetable) noexcept { m_isTargetable = targetable; }

		void AddTargetLock(const void* lockOwner);
		void RemoveTargetLock(const void* lockOwner);
		void ClearTargetLocks() noexcept { m_targetLocks.clear(); }
		size_t GetTargetLockCount() const noexcept { return m_targetLocks.size(); }

		DirectX::SimpleMath::Vector3 GetLockOnOffset() const noexcept { return m_lockOnOffset; }
		void SetLockOnOffset(const DirectX::SimpleMath::Vector3& offset) noexcept { m_lockOnOffset = offset; }

		bool IsHostileTo(const FactionComponent* other) const noexcept;

		bool IsTargetValid(Actor* candidate, float* outDistSq = nullptr) const;
		void RefreshTargetDirectionAndDistance();
		ActorID FindBestTarget() const;

		ActorID GetTargetID() const noexcept { return m_targetID; }
		void SetTargetID(ActorID id);

		DirectX::SimpleMath::Vector3 GetDirToTarget() const noexcept { return m_dirToTarget; }
		float GetDistanceToTarget() const noexcept { return m_distanceToTarget; }
		bool IsLockedOn() const noexcept { return m_isLockedOn; }
		void SetLockedOn(bool locked) noexcept { m_isLockedOn = locked; }

		// Remap internal target IDs when duplicated together; otherwise drop stale combat lock
		void RemapActorReferences(const ActorRemapTable& remap) override
		{
			m_targetID = remap.HasID(m_targetID) ? remap.RemapID(m_targetID) : INVALID_ACTOR_ID;
			m_isLockedOn = false;
		}

		float GetMaxTrackingRange() const noexcept { return m_maxTrackingRange; }
		void SetMaxTrackingRange(float range) noexcept { m_maxTrackingRange = (range > 1.0f) ? range : 1.0f; }

		bool IsAutoAcquireEnabled() const noexcept { return m_autoAcquire; }
		void SetAutoAcquire(bool autoAcquire) noexcept { m_autoAcquire = autoAcquire; }

		float GetRetargetInterval() const noexcept { return m_retargetInterval; }
		void SetRetargetInterval(float interval) noexcept { m_retargetInterval = (interval >= 0.0f) ? interval : 0.0f; }

		float GetSwitchHysteresis() const noexcept { return m_switchHysteresis; }
		void SetSwitchHysteresis(float ratio) noexcept { m_switchHysteresis = ratio; }

		static void SetChannelName(size_t bitIndex, const std::string& name);
		static const std::string& GetChannelName(size_t bitIndex);
	};
}
