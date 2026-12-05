#pragma once
#include "AnimationTypes.h"
#include <cstdint>
#include <string>
#include <vector>

namespace HEIN
{
	class AnimatorComponent;

	// Fixed 39-float feature vector: 2x2 pastPos + 4x2 futPos + 4x2 futFacing + 3 rootVel + 2x3 bonePos + 2x3 boneVel + 2x2 pastFacing.
	static constexpr size_t MOTION_FEATURE_DIM = 39;
	static constexpr size_t MOTION_CHUNK_SIZE = 16;
	static constexpr float MOTION_FEATURE_QUANT_RANGE = 16.0f;
	static constexpr float MOTION_FEATURE_QUANT_SCALE = 2047.0f;
	static constexpr float MOTION_FEATURE_DEQUANT_SCALE = 1.0f / 2047.0f;

	struct MotionChunkBounds
	{
		float minBound[MOTION_FEATURE_DIM] = {};
		float maxBound[MOTION_FEATURE_DIM] = {};
		float minCostBias = 0.0f;
		TagBitset tagUnion;
		uint32_t startFrame = 0;
		uint32_t frameCount = 0;
		uint32_t minClipIndex = 0xFFFFFFFFu;
		uint32_t maxClipIndex = 0;
	};

	struct ClipFrameRange
	{
		uint32_t startFrame = 0;
		uint32_t frameCount = 0;
		float duration = 0.0f;
	};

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
		std::string motionSetPath;
		std::wstring featureBoneAName;
		std::wstring featureBoneBName;
		float sampleRateHz = 30.0f;
		float searchInterval = 0.12f;
		float blendDuration = 0.18f;
		float continuingPoseCostBias = -0.85f;
		float minSameClipJumpDelta = 0.25f;
		float defaultWalkSpeed = 30.0f;
		float defaultRunSpeed = 55.0f;
		float pastTrajectoryPositionWeight = 1.0f;
		float pastTrajectoryFacingWeight = 0.5f;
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
		std::vector<int16_t> m_quantizedFeatures;
		std::vector<MotionChunkBounds> m_chunks;
		std::vector<ClipFrameRange> m_clipRanges;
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
			const AnimatorComponent& animator,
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
			MotionQueryResult& outResult,
			float excludeCurrentClipAfterTime = -1.0f,
			float nonLoopingCostPenalty = 0.0f,
			bool ignoreBoneFeatures = false
		) const noexcept;

		bool IsEmpty() const noexcept { return m_frames.empty(); }
		bool HasRootMotionClips() const noexcept { return m_hasRootMotionClips; }
		size_t GetFrameCount() const noexcept { return m_frames.size(); }
		uint32_t GetIndexedClipCount() const noexcept { return m_indexedClipCount; }
		int GetRootBoneIndex() const noexcept { return m_rootBoneIndex; }
		int GetFeatureBoneAIndex() const noexcept { return m_featureBoneA; }
		int GetFeatureBoneBIndex() const noexcept { return m_featureBoneB; }
		bool GetFrameLooping(uint32_t frameIndex) const noexcept
		{
			return (frameIndex < m_frames.size()) ? m_frames[frameIndex].looping : true;
		}
	};
}
