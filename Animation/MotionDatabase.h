#pragma once
#include "AnimationTypes.h"
#include <cstdint>
#include <string>
#include <vector>

namespace HEIN
{
	class SkinnedModelComponent;

	// Fixed 31-float feature vector: 4x2 trajPos + 4x2 trajFacing + 3 rootVel + 2x3 bonePos + 2x3 boneVel.
	static constexpr size_t MOTION_FEATURE_DIM = 31;

	struct MotionClipEntry
	{
		std::string clipName;
		std::vector<std::string> tags;
		// Used when a clip is authored in-place (root horizontal speed < 0.15 units/s).
		DirectX::SimpleMath::Vector3 fallbackLocalVelocity = DirectX::SimpleMath::Vector3::Zero;
		bool looping = true;
		float costBias = 0.0f;
	};

	struct MotionMatchingConfig
	{
		std::vector<MotionClipEntry> clipEntries;
		std::wstring featureBoneAName;
		std::wstring featureBoneBName;
		float sampleRateHz = 30.0f;
		float searchInterval = 0.12f;
		float blendDuration = 0.18f;
		float continuingPoseCostBias = -0.85f;
		float minSameClipJumpDelta = 0.25f;
		float defaultWalkSpeed = 30.0f;
		float defaultRunSpeed = 55.0f;
		float trajectoryPositionWeight = 1.5f;
		float trajectoryFacingWeight = 0.75f;
		float rootVelocityWeight = 1.0f;
		float bonePositionWeight = 0.85f;
		float boneVelocityWeight = 0.65f;
		float velocityChangeTrigger = 1.25f;
	};

	struct MotionPoseMetadata
	{
		ClipHandle clip;
		float time = 0.0f;
		float clipDuration = 0.0f;
		bool looping = true;
		TagBitset tags;
		float costBias = 0.0f;
	};

	struct MotionQueryResult
	{
		ClipHandle clip;
		float time = 0.0f;
		float bestCost = 0.0f;
		uint32_t frameIndex = 0;
		bool found = false;
	};

	// Cache-contiguous pose feature database with group Z-score normalization and tag filtering.
	class MotionDatabase
	{
	private:
		std::vector<MotionPoseMetadata> m_frames;
		std::vector<float> m_normalizedFeatures;
		float m_featureMean[MOTION_FEATURE_DIM] = {};
		float m_featureScale[MOTION_FEATURE_DIM] = {};
		TagBitset m_databaseTagUnion;
		int m_rootBoneIndex = -1;
		int m_featureBoneA = -1;
		int m_featureBoneB = -1;
		uint32_t m_indexedClipCount = 0;
		bool m_hasRootMotionClips = false;

	public:
		static DirectX::SimpleMath::Vector3 ComputeBoneModelPosition(
			const AnimationPose& pose,
			const int* parentIndices,
			size_t boneCount,
			int boneIndex
		) noexcept;

		static DirectX::SimpleMath::Vector3 ComputeRootRelativeBonePosition(
			const AnimationPose& pose,
			const int* parentIndices,
			size_t boneCount,
			int boneIndex,
			int rootBoneIndex,
			const DirectX::SimpleMath::Vector3& actorScale
		) noexcept;

		void Clear();

		void Build(
			const SkinnedModelComponent& model,
			const MotionMatchingConfig& config,
			const DirectX::SimpleMath::Vector3& actorScale
		);

		void QueryBestMatch(
			const float rawQuery[MOTION_FEATURE_DIM],
			const TagBitset& requiredTags,
			const TagBitset& forbiddenTags,
			ClipHandle currentClip,
			float currentTime,
			float continuingCostBias,
			float minSameClipJumpDelta,
			MotionQueryResult& outResult
		) const noexcept;

		bool IsEmpty() const noexcept { return m_frames.empty(); }
		bool HasRootMotionClips() const noexcept { return m_hasRootMotionClips; }
		size_t GetFrameCount() const noexcept { return m_frames.size(); }
		uint32_t GetIndexedClipCount() const noexcept { return m_indexedClipCount; }
		int GetRootBoneIndex() const noexcept { return m_rootBoneIndex; }
		int GetFeatureBoneAIndex() const noexcept { return m_featureBoneA; }
		int GetFeatureBoneBIndex() const noexcept { return m_featureBoneB; }
	};
}
