#pragma once
#include "AnimationTypes.h"

namespace HEIN
{
	// Pure CPU pose math with zero rendering or gameplay dependencies.
	class PoseBlender
	{
	public:
		static void BlendPose(
			const AnimationPose& poseA,
			const AnimationPose& poseB,
			float alpha,
			AnimationPose& outPose
		);

		static void BlendMaskedOverride(
			AnimationPose& inOutBase,
			const AnimationPose& overlay,
			const BoneMaskAsset& mask,
			float layerWeight,
			const int* parentBoneIndices = nullptr,
			int stabilizeNeckBoneIdx = -1,
			int stabilizeHeadBoneIdx = -1
		);

		static void BlendMaskedMeshSpaceOverride(
			AnimationPose& inOutBase,
			const AnimationPose& overlay,
			const BoneMaskAsset& mask,
			const int* parentBoneIndices,
			float layerWeight,
			float meshSpaceWeight = 1.0f,
			float autoReleaseStartDeg = 37.5f,
			float autoReleaseEndDeg = 75.0f
		);

		static void ComputeAdditiveDelta(
			const AnimationPose& sourcePose,
			const AnimationPose& referencePose,
			int rootBoneIndex,
			bool rotationOnlyChildren,
			AnimationPose& outDelta
		);

		static void ApplyAdditive(
			AnimationPose& inOutBase,
			const AnimationPose& additiveDelta,
			const BoneMaskAsset* optionalMask,
			float layerWeight
		);

		static void ConvertTRSToMatrices(
			const AnimationPose& pose,
			DirectX::XMMATRIX* outMatrices,
			size_t maxCount
		);

		static void ConvertMatricesToTRS(
			const DirectX::XMMATRIX* inMatrices,
			size_t boneCount,
			AnimationPose& outPose
		);
	};
}
