#pragma once
#include "AnimationTypes.h"

namespace HEIN
{
	class SkinnedModelComponent;

	// Zero-allocation command emitted by any pose source (directional locomotion or Motion Matching).
	struct PoseSourceCommand
	{
		ClipHandle clip;
		float blendDuration = 0.14f;
		float seekTime = -1.0f;
		bool forceRestart = false;
		bool hasCommand = false;
	};

	// Pluggable locomotion strategy interface allowing any genre or solver without engine coupling.
	class IPoseSource
	{
	public:
		virtual ~IPoseSource() = default;

		virtual void OnAnimSetChanged(const SkinnedModelComponent& model) = 0;
		virtual void Evaluate(
			float deltaTime,
			const LocomotionIntent& intent,
			const DirectX::SimpleMath::Vector3& actorForward,
			const DirectX::SimpleMath::Vector3& actorRight,
			PoseSourceCommand& outCommand
		) = 0;
		virtual const char* GetTypeName() const noexcept = 0;
	};
}
