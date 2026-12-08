#pragma once
#include "Camera/ICameraMode.h"
#include "Entities/Actor.h"
#include "SimpleMath.h"

namespace HEIN
{
	class ActorManager;

	enum class TransitCameraPhase
	{
		Aim,
		Flight,
		Intercept
	};

	struct TransitCameraConfig
	{
		float aimFollowDistance = 42.0f;
		float aimHeightOffset = 18.0f;
		float aimShoulderOffset = 4.0f;
		float aimFovDegrees = 58.0f;
		float aimMaxDrawFovDegrees = 52.0f;
		float aimMouseSensitivity = 0.0028f;
		float aimFocusBias = 0.72f;
		float flightFollowDistance = 30.0f;
		float flightHeightOffset = 13.0f;
		float flightShoulderOffset = 3.0f;
		float flightFovDegrees = 62.0f;
		float flightFocusBias = 0.72f;
		float interceptFollowDistance = 22.0f;
		float interceptHeightOffset = 8.0f;
		float interceptFovDegrees = 44.0f;
		float interceptShakeAmplitude = 1.4f;
		float positionSmoothSpeed = 16.0f;
		float lookSmoothSpeed = 24.0f;
		float fovSmoothSpeed = 14.0f;
	};

	/**
	 * @class TransitCameraMode
	 * @brief Generic, actor-agnostic transit camera supporting tactical slow-mo aiming,
	 * tight bullet-cam flight chasing a moving actor with optional threat glance bias,
	 * and dramatic intercept framing.
	 */
	class TransitCameraMode : public ICameraMode
	{
	private:
		ActorManager* m_manager = nullptr;
		TransitCameraConfig m_config;
		TransitCameraPhase m_phase = TransitCameraPhase::Aim;

		DirectX::SimpleMath::Vector3 m_sourcePos = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_targetPos = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_transitPos = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_flightDir = DirectX::SimpleMath::Vector3::UnitZ;
		DirectX::SimpleMath::Vector3 m_threatPos = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_interceptPos = DirectX::SimpleMath::Vector3::Zero;
		ActorID m_ignoredActorID = INVALID_ACTOR_ID;
		bool m_hasThreat = false;
		float m_aimTensionRatio = 0.0f;
		float m_interceptTimer = 0.0f;

		float m_aimYaw = 0.0f;
		float m_aimPitch = 0.25f;
		float m_manualYawOffset = 0.0f;
		float m_manualPitchOffset = 0.0f;
		bool m_isInitialized = false;
		DirectX::SimpleMath::Vector3 m_currentPos = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_currentLook = DirectX::SimpleMath::Vector3::Zero;
		float m_currentFovDeg = 55.0f;

	public:
		TransitCameraMode(ActorManager* manager, const TransitCameraConfig& config = TransitCameraConfig{});

		void OnEnter(CameraData& data) override;
		void ProcessInput(const CameraInputState& input) override;
		void Update(CameraData& outData, float deltaTime, ICameraController& controller) override;

		bool RequiresRelativeMouse() const override { return true; }
		bool LocksPlayerRotation() const override { return false; }
		CameraType GetType() const override { return CameraType::Transit; }

		void SetConfig(const TransitCameraConfig& config) noexcept { m_config = config; }
		const TransitCameraConfig& GetConfig() const noexcept { return m_config; }

		void SetPhase(TransitCameraPhase phase) noexcept;
		TransitCameraPhase GetPhase() const noexcept { return m_phase; }

		void SetFramingAnchors(
			const DirectX::SimpleMath::Vector3& sourcePos,
			const DirectX::SimpleMath::Vector3& targetPos,
			const DirectX::SimpleMath::Vector3& transitPos,
			const DirectX::SimpleMath::Vector3& flightDir,
			ActorID ignoredActorID = INVALID_ACTOR_ID
		) noexcept;

		void SetThreatFocus(bool hasThreat, const DirectX::SimpleMath::Vector3& threatPos) noexcept;
		void SetAimTensionRatio(float ratio) noexcept;
		void SetInterceptPoint(const DirectX::SimpleMath::Vector3& interceptPos) noexcept;

		DirectX::SimpleMath::Vector3 GetAimForward() const noexcept;
	};
}
