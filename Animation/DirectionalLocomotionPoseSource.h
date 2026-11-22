#pragma once
#include "IPoseSource.h"
#include <string>

namespace HEIN
{
	struct DirectionalLocomotionConfig
	{
		std::string idleClip = "Idle";
		std::string walkFallbackClip = "Walk";
		std::string walkClips[4] = { "Walk_Fwd", "Walk_Bwd", "Walk_Left", "Walk_Right" };
		std::string runClips[4] = { "Run_Fwd", "Run_Bwd", "Run_Left", "Run_Right" };
		std::string sprintTag = "Sprint";
		std::string strafeTag = "Strafe";
		float moveSpeedThreshold = 0.05f;
		float blendDuration = 0.14f;
	};

	// Data-driven 8-way directional locomotion pose source using cached ClipHandle and TagBitset indices.
	class DirectionalLocomotionPoseSource : public IPoseSource
	{
	private:
		DirectionalLocomotionConfig m_config;
		ClipHandle m_idleHandle;
		ClipHandle m_walkFallbackHandle;
		ClipHandle m_walkHandles[4];
		ClipHandle m_runHandles[4];
		uint8_t m_sprintTagBit = TagBitset::INVALID_BIT;
		uint8_t m_strafeTagBit = TagBitset::INVALID_BIT;
		bool m_configDirty = true;

	public:
		const DirectionalLocomotionConfig& GetConfig() const noexcept { return m_config; }
		void SetConfig(const DirectionalLocomotionConfig& config);
		bool IsConfigDirty() const noexcept { return m_configDirty; }
		void MarkConfigDirty() noexcept { m_configDirty = true; }

		void OnAnimSetChanged(const SkinnedModelComponent& model) override;
		void Evaluate(
			float deltaTime,
			const LocomotionIntent& intent,
			const DirectX::SimpleMath::Vector3& actorForward,
			const DirectX::SimpleMath::Vector3& actorRight,
			PoseSourceCommand& outCommand
		) override;
		const char* GetTypeName() const noexcept override { return "DirectionalLocomotionPoseSource"; }
	};
}
