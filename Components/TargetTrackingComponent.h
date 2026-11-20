#pragma once
#include "Components/IComponent.h"
#include "Entities/Actor.h"

namespace HEIN
{
	class ActorManager;
	class TransformComponent;

	/**
	 * @brief Generic spatial target tracker using FactionComponent channels (or legacy ActorType).
	 */
	class TargetTrackingComponent : public IComponent
	{
	private:
		HEIN::ActorManager* m_actorManager = nullptr;
		HEIN::TransformComponent* m_transform = nullptr;
		HEIN::ActorID m_targetID = HEIN::INVALID_ACTOR_ID;
		DirectX::SimpleMath::Vector3 m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
		float m_distanceToTarget = 0.0f;
		bool m_isLockedOn = false;
		HEIN::ActorType m_targetTypeToFind = HEIN::ActorType::Default;

		// Data-driven sensor settings so any actor or genre can configure tracking behavior
		float m_maxTrackingRange = 600.0f;
		bool m_autoAcquire = false;
		float m_retargetInterval = 0.25f;
		float m_switchHysteresis = 0.80f;
		float m_retargetTimer = 0.0f;

	public:
		TargetTrackingComponent(Actor* owner, ActorManager* manager, HEIN::ActorType targetType = HEIN::ActorType::Default);

		void Start() override;
		void Update(float deltaTime) override;

		bool IsTargetValid(Actor* candidate, float* outDistSq = nullptr) const;
		void RefreshTargetDirectionAndDistance();
		HEIN::ActorID FindBestTarget() const;

		std::string GetComponentName() const override { return "TargetTrackingComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		ActorID GetTargetID() const { return m_targetID; }
		void SetTargetID(ActorID id);

		DirectX::SimpleMath::Vector3 GetDirToTarget() const { return m_dirToTarget; }
		float GetDistanceToTarget() const { return m_distanceToTarget; }
		bool IsLockedOn() const { return m_isLockedOn; }
		void SetLockedOn(bool locked) { m_isLockedOn = locked; }

		// Remap internal target IDs when duplicated together; otherwise drop stale combat lock
		void RemapActorReferences(const ActorRemapTable& remap) override
		{
			m_targetID = remap.HasID(m_targetID) ? remap.RemapID(m_targetID) : HEIN::INVALID_ACTOR_ID;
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
	};
}
