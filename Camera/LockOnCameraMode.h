#pragma once
#include "Camera/ICameraMode.h"
#include "Entities/Actor.h"
#include <functional>

namespace HEIN
{
	class ActorManager;
	class TransformComponent;

	// Generic game-layer targeting bridge so LockOnCameraMode stays free of combat/faction dependencies.
	struct LockOnTargetProvider
	{
		std::function<DirectX::SimpleMath::Vector3(Actor* target, const DirectX::SimpleMath::Vector3& defaultOffset)> resolveAnchorOffset;
		std::function<bool(Actor* owner, Actor* candidate)> isValidTarget;
		std::function<void(ActorManager* manager, Actor* owner, const std::function<void(Actor*)>& visitor)> forEachCandidate;
		std::function<bool(Actor* owner)> canOwnerLockOn;
		std::function<void(Actor* owner, bool locked, ActorID targetID, bool updateTargetID)> syncOwnerLockState;
	};

	struct LockOnCameraConfig
	{
		float followFrequency = 8.0f;
		float baseFollowDistance = 32.0f;
		float minFollowDistance = 30.0f;
		float maxFollowDistance = 60.0f;
		float separationDistanceScale = 0.35f;
		float heightOffset = 14.0f;
		float shoulderOffsetX = 2.5f;
		float fovDegrees = 50.0f;
		float orbitFollowSpeed = 8.0f;
		float lookTargetBias = 0.65f;
		float maxLockRange = 600.0f;
		float switchFlickThreshold = 18.0f;
		bool autoRetargetOnDeath = true;
	};

	class LockOnCameraMode : public ICameraMode
	{
	private:

		static constexpr float DAMPING = 2.0f;
		static constexpr float DEFAULT_FRE = 8.0f;
		static constexpr float MIN_FOLLOW_DISTANCE = 30.0f;
		static constexpr float MAX_FOLLOW_DISTANCE = 60.0f;
		static constexpr float BASE_FOLLOW_DISTANCE = 32.0f;
		static constexpr float MAX_LOCK_RANGE = 600.0f;
		static constexpr float FLICK_THRESHOLD = 18.0f;

	private:

		HEIN::ActorManager* m_manager;
		HEIN::ActorID m_ownerID = HEIN::INVALID_ACTOR_ID;
		HEIN::ActorID m_targetID = HEIN::INVALID_ACTOR_ID;

		DirectX::SimpleMath::Vector3 m_currentPosition;
		DirectX::SimpleMath::Vector3 m_positionVelocity;
		DirectX::SimpleMath::Vector3 m_currentLookTarget;
		DirectX::SimpleMath::Vector3 m_currentOrbitDir;
		float m_currentFollowDistance;
		float m_currentFov;
		float m_manualPitchOffset = 0.0f;
		float m_manualYawOffset = 0.0f;
		float m_switchCooldown;
		float m_stiffness;
		float m_damping;
		bool  m_isInitialized;
		bool  m_isLookTargetInitialized;
		int   m_invalidFrames;
		bool  m_autoRetargetOnDeath;
		LockOnCameraConfig m_config;

	public:

		LockOnCameraMode(
			HEIN::ActorManager* manager,
			HEIN::ActorID ownerID,
			HEIN::ActorID targetID,
			float freq = DEFAULT_FRE
		);

		void OnEnter(CameraData& data) override;
		void OnExit(CameraData& data) override;

		void ProcessInput(const CameraInputState& input) override;
		void Update(
			CameraData& outData,
			float deltaTime, 
			ICameraController& controller
		) override;
	
		void SetFrequency(float freq);
		const LockOnCameraConfig& GetConfig() const noexcept { return m_config; }
		void SetConfig(const LockOnCameraConfig& config);

		bool RequiresRelativeMouse() const override { return true; }
		bool LocksPlayerRotation() const override { return false; }

		CameraType GetType() const override { return CameraType::LockOn; }
		
		HEIN::ActorID GetTargetID() const { return m_targetID; }
		void SetTargetID(HEIN::ActorID target);
		void SnapOrbitBehindOwner();

		bool IsAutoRetargetOnDeath() const { return m_autoRetargetOnDeath; }
		void SetAutoRetargetOnDeath(bool enable) { m_autoRetargetOnDeath = enable; }

		static void SetTargetProvider(LockOnTargetProvider provider);

		static HEIN::ActorID FindBestLockOnTarget(
			HEIN::ActorManager* manager,
			HEIN::ActorID ownerID,
			const DirectX::SimpleMath::Vector3& camPos,
			const DirectX::SimpleMath::Vector3& camForward,
			float maxRange = MAX_LOCK_RANGE
		);

	private:

		HEIN::ActorID FindSwitchTarget(float flickDirection) const;
		HEIN::ActorID FindNextAutoTarget() const;

		void UpdateSpring(
			const DirectX::SimpleMath::Vector3& target,
			DirectX::SimpleMath::Vector3& current,
			DirectX::SimpleMath::Vector3& velocity,
			float elapsedTime) const;
	};
}
