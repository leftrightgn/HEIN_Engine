#pragma once
#include "../Animation/AnimationTypes.h"
#include "../Animation/IPoseSource.h"
#include "IComponent.h"
#include <memory>
#include <string>

namespace HEIN
{
	class DirectionalLocomotionPoseSource;
	class MotionMatchingPoseSource;
	class SkinnedModelComponent;

	enum class PoseSourceType
	{
		Directional = 0,
		MotionMatching = 1
	};

	// Genre-agnostic animation driver bridging LocomotionIntent and any IPoseSource to SkinnedModelComponent.
	class AnimatorComponent : public IComponent
	{
	private:
		LocomotionIntent m_intent;
		PoseSourceType m_poseSourceType = PoseSourceType::Directional;
		std::unique_ptr<IPoseSource> m_poseSource;
		const SkinnedModelComponent* m_boundModel = nullptr;
		uint32_t m_boundAnimSetVersion = 0;
		bool m_locomotionDriven = false;
		bool m_autoPredictTrajectory = true;
		float m_trajectoryResponsiveness = 12.0f;
		float m_defaultBlendDuration = 0.14f;

	private:
		void PredictFutureTrajectory(
			const DirectX::SimpleMath::Vector3& actorForward,
			const DirectX::SimpleMath::Vector3& actorRight
		);

	public:
		AnimatorComponent(Actor* owner);

		void Update(float /*deltaTime*/) override {}
		void SetLocomotionIntent(const LocomotionIntent& intent) noexcept { m_intent = intent; }
		const LocomotionIntent& GetLocomotionIntent() const noexcept { return m_intent; }
		LocomotionIntent& EditLocomotionIntent() noexcept { return m_intent; }

		void SetLocomotionDriven(bool enabled) noexcept { m_locomotionDriven = enabled; }
		bool IsLocomotionDriven() const noexcept { return m_locomotionDriven; }

		void SetAutoPredictTrajectory(bool enabled) noexcept { m_autoPredictTrajectory = enabled; }
		bool IsAutoPredictTrajectoryEnabled() const noexcept { return m_autoPredictTrajectory; }

		PoseSourceType GetPoseSourceType() const noexcept { return m_poseSourceType; }
		void SetPoseSourceType(PoseSourceType type);
		void SetPoseSource(std::unique_ptr<IPoseSource> source);
		IPoseSource* GetPoseSource() const noexcept { return m_poseSource.get(); }
		DirectionalLocomotionPoseSource* GetDirectionalPoseSource() const noexcept;
		MotionMatchingPoseSource* GetMotionMatchingPoseSource() const noexcept;
		bool HasRootMotionLocomotion() const noexcept;

		void DriveModel(SkinnedModelComponent* model, float deltaTime);

		std::string GetComponentName() const override { return "AnimatorComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;
	};
}
