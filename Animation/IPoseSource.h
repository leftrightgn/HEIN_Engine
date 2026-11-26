#pragma once
#include "AnimationTypes.h"

namespace HEIN
{
	class AnimatorComponent;

	// Zero-allocation command emitted by any pose source (directional locomotion or Motion Matching).
	struct PoseSourceCommand
	{
		ClipHandle clip;
		float blendDuration = 0.14f;
		float seekTime = -1.0f;
		bool forceRestart = false;
		bool looping = true;
		bool hasCommand = false;
	};

	// Read-only runtime pose snapshot passed to pose sources for continuity-aware matching.
	struct PoseQueryContext
	{
		const AnimationPose* currentPose = nullptr;
		const int* parentBoneIndices = nullptr;
		size_t boneCount = 0;
		ClipHandle currentClip;
		float currentAnimTime = 0.0f;
		float currentClipDuration = 0.0f;
		bool currentClipLooping = true;
		DirectX::SimpleMath::Vector3 actorScale = DirectX::SimpleMath::Vector3::One;
	};

	// Pluggable locomotion strategy interface allowing any genre or solver without engine coupling.
	class IPoseSource
	{
	public:
		virtual ~IPoseSource() = default;

		virtual void OnAnimSetChanged(const AnimatorComponent& animator) = 0;
		virtual void Evaluate(
			float deltaTime,
			const LocomotionIntent& intent,
			const DirectX::SimpleMath::Vector3& actorForward,
			const DirectX::SimpleMath::Vector3& actorRight,
			const PoseQueryContext& context,
			PoseSourceCommand& outCommand
		) = 0;
		virtual const char* GetTypeName() const noexcept = 0;
	};
}
