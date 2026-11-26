#pragma once
#include "IPoseSource.h"
#include "MotionDatabase.h"

namespace HEIN
{
	// Unreal GASP-style Motion Matching pose source implementing IPoseSource with zero gameplay coupling.
	class MotionMatchingPoseSource : public IPoseSource
	{
	private:
		MotionMatchingConfig m_config;
		MotionDatabase m_database;
		bool m_configDirty = true;
		float m_searchTimer = 0.0f;
		DirectX::SimpleMath::Vector3 m_prevBonePosA = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_prevBonePosB = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_currBoneVelA = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_currBoneVelB = DirectX::SimpleMath::Vector3::Zero;
		bool m_hasPrevBoneSample = false;
		bool m_nearClipEndSearched = false;
		ClipHandle m_lastClipForTailCheck;
		DirectX::SimpleMath::Vector3 m_lastQueryDesiredVel = DirectX::SimpleMath::Vector3::Zero;
		TagBitset m_lastQueryRequiredTags;
		TagBitset m_lastQueryForbiddenTags;
		MotionQueryResult m_lastResult;
		DirectX::SimpleMath::Vector3 m_builtActorScale = DirectX::SimpleMath::Vector3::One;

	public:
		const MotionMatchingConfig& GetConfig() const noexcept { return m_config; }
		MotionMatchingConfig& EditConfig() noexcept { return m_config; }
		void SetConfig(const MotionMatchingConfig& config);
		bool IsConfigDirty() const noexcept { return m_configDirty; }
		void MarkConfigDirty() noexcept { m_configDirty = true; }

		const MotionDatabase& GetDatabase() const noexcept { return m_database; }
		bool HasRootMotionClips() const noexcept { return m_database.HasRootMotionClips(); }
		const MotionQueryResult& GetLastQueryResult() const noexcept { return m_lastResult; }

		void OnAnimSetChanged(const AnimatorComponent& animator) override;
		void Evaluate(
			float deltaTime,
			const LocomotionIntent& intent,
			const DirectX::SimpleMath::Vector3& actorForward,
			const DirectX::SimpleMath::Vector3& actorRight,
			const PoseQueryContext& context,
			PoseSourceCommand& outCommand
		) override;
		const char* GetTypeName() const noexcept override { return "MotionMatchingPoseSource"; }
	};
}
