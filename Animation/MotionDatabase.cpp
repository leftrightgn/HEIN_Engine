#include "pch.h"
#include "MotionDatabase.h"
#include "../Components/AnimatorComponent.h"
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace HEIN
{
	static DirectX::SimpleMath::Matrix ComputeBoneModelMatrix(
		const AnimationPose& pose,
		const int* parentIndices,
		size_t boneCount,
		int boneIndex
	) noexcept
	{
		if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= boneCount || static_cast<size_t>(boneIndex) >= pose.BoneCount())
		{
			return DirectX::SimpleMath::Matrix::Identity;
		}
		if (!parentIndices)
		{
			return DirectX::SimpleMath::Matrix(pose.localBones[static_cast<size_t>(boneIndex)].ToMatrix());
		}

		// Walk ancestors onto a fixed stack buffer to avoid heap allocations per bone query.
		static constexpr size_t MAX_CHAIN = 256;
		int chain[MAX_CHAIN];
		size_t depth = 0;
		int curr = boneIndex;
		while (curr >= 0 && static_cast<size_t>(curr) < boneCount && depth < MAX_CHAIN)
		{
			chain[depth++] = curr;
			curr = parentIndices[static_cast<size_t>(curr)];
		}

		DirectX::XMMATRIX modelMat = DirectX::XMMatrixIdentity();
		for (size_t k = depth; k > 0; --k)
		{
			const size_t idx = static_cast<size_t>(chain[k - 1]);
			if (idx < pose.BoneCount())
			{
				modelMat = DirectX::XMMatrixMultiply(pose.localBones[idx].ToMatrix(), modelMat);
			}
		}
		return DirectX::SimpleMath::Matrix(modelMat);
	}

	static DirectX::SimpleMath::Vector3 ExtractHorizontalForward(const DirectX::SimpleMath::Matrix& mat) noexcept
	{
		DirectX::SimpleMath::Vector3 fwd = DirectX::SimpleMath::Vector3::TransformNormal(
			DirectX::SimpleMath::Vector3::Forward,
			mat
		);
		fwd.y = 0.0f;
		if (fwd.LengthSquared() > 0.0001f)
		{
			fwd.Normalize();
			return fwd;
		}
		return DirectX::SimpleMath::Vector3::Forward;
	}

	// Shortest time gap between two points on a clip, wrapping across the seam when the clip loops.
	static float ComputeClipTimeDelta(float a, float b, float duration, bool looping) noexcept
	{
		const float delta = std::abs(a - b);
		if (looping && duration > 0.0001f)
		{
			return std::min(delta, std::max(0.0f, duration - delta));
		}
		return delta;
	}

	static std::vector<MotionClipEntry> BuildDefaultEntriesForAnimator(
		const AnimatorComponent& animator,
		const MotionMatchingConfig& config
	)
	{
		const float walkSpeed = std::max(0.1f, config.defaultWalkSpeed);
		const float runSpeed = std::max(walkSpeed, config.defaultRunSpeed);

		struct CandidateClip
		{
			const char* name;
			const char* tag;
			float vx;
			float vz;
		};

		const float walkDiag = walkSpeed * 0.70710678f;
		const float runDiag = runSpeed * 0.70710678f;
		// Index any cardinal or diagonal looping locomotion clips loaded on the actor so 4-way and 8-way sets both work automatically.
		const CandidateClip candidates[] =
		{
			{ "Idle",           "",       0.0f,       0.0f },
			{ "Walk_Fwd",       "",       0.0f,       walkSpeed },
			{ "Walk_Bwd",       "",       0.0f,      -walkSpeed },
			{ "Walk_Left",      "",      -walkSpeed,  0.0f },
			{ "Walk_Right",     "",       walkSpeed,  0.0f },
			{ "Walk_Fwd_Left",  "",      -walkDiag,   walkDiag },
			{ "Walk_Fwd_Right", "",       walkDiag,   walkDiag },
			{ "Walk_Bwd_Left",  "",      -walkDiag,  -walkDiag },
			{ "Walk_Bwd_Right", "",       walkDiag,  -walkDiag },
			{ "Run_Fwd",        "Sprint", 0.0f,       runSpeed },
			{ "Run_Bwd",        "Sprint", 0.0f,      -runSpeed },
			{ "Run_Left",       "Sprint",-runSpeed,   0.0f },
			{ "Run_Right",      "Sprint", runSpeed,   0.0f },
			{ "Run_Fwd_Left",   "Sprint",-runDiag,    runDiag },
			{ "Run_Fwd_Right",  "Sprint", runDiag,    runDiag },
			{ "Run_Bwd_Left",   "Sprint",-runDiag,   -runDiag },
			{ "Run_Bwd_Right",  "Sprint", runDiag,   -runDiag },
			{ "RunRoot",        "Sprint", 0.0f,       runSpeed }
		};

		std::vector<MotionClipEntry> entries;
		bool hasWalkFwd = false;
		for (const CandidateClip& cand : candidates)
		{
			if (!animator.GetClipHandle(cand.name).IsValid()) continue;
			if (std::string(cand.name) == "Walk_Fwd") hasWalkFwd = true;

			MotionClipEntry entry;
			entry.clipName = cand.name;
			if (cand.tag[0] != '\0')
			{
				entry.tags.push_back(cand.tag);
			}
			entry.fallbackLocalVelocity = DirectX::SimpleMath::Vector3(cand.vx, 0.0f, cand.vz);
			entry.looping = true;
			entries.push_back(std::move(entry));
		}

		// Add generic Walk fallback only if Walk_Fwd wasn't already indexed to avoid duplicate frames.
		if (!hasWalkFwd && animator.GetClipHandle("Walk").IsValid())
		{
			MotionClipEntry walkEntry;
			walkEntry.clipName = "Walk";
			walkEntry.fallbackLocalVelocity = DirectX::SimpleMath::Vector3(0.0f, 0.0f, walkSpeed);
			walkEntry.looping = true;
			entries.push_back(std::move(walkEntry));
		}

		return entries;
	}

	static void SampleWrappedRootTranslation(
		const AnimatorComponent& animator,
		ClipHandle clip,
		float duration,
		bool looping,
		float queryTime,
		const DirectX::SimpleMath::Vector3& cycleDisp,
		DirectX::SimpleMath::Vector3& outPos
	)
	{
		if (looping && duration > 0.0001f)
		{
			const int wraps = static_cast<int>(std::floor(queryTime / duration));
			const float wrapped = queryTime - static_cast<float>(wraps) * duration;
			animator.GetClipRootTranslationAtTime(clip, wrapped, outPos);
			outPos += cycleDisp * static_cast<float>(wraps);
			return;
		}
		const float clamped = std::clamp(queryTime, 0.0f, duration);
		animator.GetClipRootTranslationAtTime(clip, clamped, outPos);
	}

	static float ComputeGroupStdDev(
		const std::vector<float>& rawFeatures,
		size_t frameCount,
		size_t startDim,
		size_t dimCount,
		const float mean[MOTION_FEATURE_DIM]
	) noexcept
	{
		if (frameCount == 0 || dimCount == 0) return 1.0f;

		double varianceSum = 0.0;
		for (size_t f = 0; f < frameCount; ++f)
		{
			const float* feat = &rawFeatures[f * MOTION_FEATURE_DIM];
			for (size_t d = 0; d < dimCount; ++d)
			{
				const double diff = static_cast<double>(feat[startDim + d]) - static_cast<double>(mean[startDim + d]);
				varianceSum += diff * diff;
			}
		}
		const double avgVariance = varianceSum / static_cast<double>(frameCount * dimCount);
		// Floor group std-dev at 0.05 so near-constant channels never amplify floating-point noise.
		return std::max(0.05f, static_cast<float>(std::sqrt(avgVariance)));
	}

	DirectX::SimpleMath::Vector3 MotionDatabase::ComputeBoneModelPosition(
		const AnimationPose& pose,
		const int* parentIndices,
		size_t boneCount,
		int boneIndex
	) noexcept
	{
		return ComputeBoneModelMatrix(pose, parentIndices, boneCount, boneIndex).Translation();
	}

	DirectX::SimpleMath::Vector3 MotionDatabase::ComputeRootRelativeBonePosition(
		const AnimationPose& pose,
		const int* parentIndices,
		size_t boneCount,
		int boneIndex,
		int rootBoneIndex,
		const DirectX::SimpleMath::Vector3& actorScale
	) noexcept
	{
		const DirectX::SimpleMath::Vector3 bonePos = ComputeBoneModelPosition(pose, parentIndices, boneCount, boneIndex);
		const DirectX::SimpleMath::Vector3 rootPos = (rootBoneIndex >= 0)
			? ComputeBoneModelPosition(pose, parentIndices, boneCount, rootBoneIndex)
			: DirectX::SimpleMath::Vector3::Zero;
		return (bonePos - rootPos) * actorScale;
	}

	void MotionDatabase::Clear()
	{
		m_frames.clear();
		m_normalizedFeatures.clear();
		std::fill(std::begin(m_featureMean), std::end(m_featureMean), 0.0f);
		std::fill(std::begin(m_featureScale), std::end(m_featureScale), 1.0f);
		m_databaseTagUnion.Clear();
		m_rootBoneIndex = -1;
		m_featureBoneA = -1;
		m_featureBoneB = -1;
		m_indexedClipCount = 0;
		m_hasRootMotionClips = false;
	}

	void MotionDatabase::Build(
		const AnimatorComponent& animator,
		const MotionMatchingConfig& config,
		const DirectX::SimpleMath::Vector3& actorScale
	)
	{
		Clear();

		const size_t boneCount = animator.GetBoneCount();
		if (boneCount == 0) return;

		m_rootBoneIndex = animator.GetRootBoneIndex();
		const SkeletonProfile& profile = animator.GetSkeletonProfile();
		const std::wstring& boneNameA = config.featureBoneAName.empty() ? profile.leftFoot : config.featureBoneAName;
		const std::wstring& boneNameB = config.featureBoneBName.empty() ? profile.rightFoot : config.featureBoneBName;
		m_featureBoneA = animator.GetBoneIndexConst(boneNameA);
		m_featureBoneB = animator.GetBoneIndexConst(boneNameB);

		const std::vector<MotionClipEntry> effectiveEntries = config.clipEntries.empty()
			? BuildDefaultEntriesForAnimator(animator, config)
			: config.clipEntries;
		if (effectiveEntries.empty()) return;

		const std::vector<int>& parentVec = animator.GetParentBoneIndices();
		const int* parentIndices = (parentVec.size() == boneCount) ? parentVec.data() : nullptr;

		const float sampleHz = std::clamp(config.sampleRateHz, 10.0f, 120.0f);
		const float dt = 1.0f / sampleHz;
		static constexpr float kTrajTimes[4] = { 0.15f, 0.30f, 0.45f, 0.60f };

		std::vector<float> rawFeatures;
		AnimationPose poseCurr;
		AnimationPose posePrev;
		AnimationPose poseNext;
		AnimationPose poseYawCheck;
		poseCurr.Resize(boneCount);
		posePrev.Resize(boneCount);
		poseNext.Resize(boneCount);
		poseYawCheck.Resize(boneCount);

		for (const MotionClipEntry& entry : effectiveEntries)
		{
			const ClipHandle clipHandle = animator.GetClipHandle(entry.clipName);
			if (!clipHandle.IsValid()) continue;

			const float duration = animator.GetClipDuration(clipHandle);
			if (duration <= 0.001f) continue;

			const TagBitset entryTags = TagRegistry::Instance().MakeMask(entry.tags);
			m_databaseTagUnion = m_databaseTagUnion | entryTags;

			DirectX::SimpleMath::Vector3 rootStart = DirectX::SimpleMath::Vector3::Zero;
			DirectX::SimpleMath::Vector3 rootEnd = DirectX::SimpleMath::Vector3::Zero;
			animator.GetClipRootTranslationAtTime(clipHandle, 0.0, rootStart);
			animator.GetClipRootTranslationAtTime(clipHandle, duration, rootEnd);
			const DirectX::SimpleMath::Vector3 cycleDisp = rootEnd - rootStart;

			// Measure horizontal root travel across the clip to decide real root motion vs in-place fallback.
			float maxHorizTravelSq = 0.0f;
			DirectX::SimpleMath::Vector3 minRoot = rootStart;
			DirectX::SimpleMath::Vector3 maxRoot = rootStart;
			const uint32_t probeCount = std::max(2u, static_cast<uint32_t>(std::ceil(duration * sampleHz)));
			for (uint32_t p = 0; p <= probeCount; ++p)
			{
				const float pt = std::min(duration, static_cast<float>(p) * dt);
				DirectX::SimpleMath::Vector3 rp = DirectX::SimpleMath::Vector3::Zero;
				animator.GetClipRootTranslationAtTime(clipHandle, pt, rp);
				minRoot.x = std::min(minRoot.x, rp.x);
				minRoot.z = std::min(minRoot.z, rp.z);
				maxRoot.x = std::max(maxRoot.x, rp.x);
				maxRoot.z = std::max(maxRoot.z, rp.z);
			}
			const DirectX::SimpleMath::Vector3 spanScaled = (maxRoot - minRoot) * actorScale;
			maxHorizTravelSq = spanScaled.x * spanScaled.x + spanScaled.z * spanScaled.z;
			const float avgHorizSpeed = std::sqrt(maxHorizTravelSq) / duration;
			// For looping clips use net start-to-end displacement so idle hip sway never pretends to be locomotion.
			const DirectX::SimpleMath::Vector3 cycleScaled = cycleDisp * actorScale;
			const float netHorizSpeed = std::sqrt(cycleScaled.x * cycleScaled.x + cycleScaled.z * cycleScaled.z) / duration;
			const bool hasRealRootMotion = entry.looping ? (netHorizSpeed >= 0.5f) : (avgHorizSpeed >= 0.5f);
			if (hasRealRootMotion)
			{
				m_hasRootMotionClips = true;
			}

			// Only non-looping turn/mocap clips rotate the local trajectory frame; looping strafe clips stay actor-aligned.
			bool hasTurningRoot = false;
			if (!entry.looping && hasRealRootMotion && m_rootBoneIndex >= 0)
			{
				animator.SampleClipLocalTRS(clipHandle, 0.0, entry.looping, poseYawCheck);
				const DirectX::SimpleMath::Vector3 fwd0 = ExtractHorizontalForward(
					ComputeBoneModelMatrix(poseYawCheck, parentIndices, boneCount, m_rootBoneIndex)
				);
				float minDot = 1.0f;
				for (uint32_t p = 1; p <= probeCount; ++p)
				{
					const float pt = std::min(duration, static_cast<float>(p) * dt);
					animator.SampleClipLocalTRS(clipHandle, pt, entry.looping, poseYawCheck);
					const DirectX::SimpleMath::Vector3 fwdP = ExtractHorizontalForward(
						ComputeBoneModelMatrix(poseYawCheck, parentIndices, boneCount, m_rootBoneIndex)
					);
					minDot = std::min(minDot, fwd0.Dot(fwdP));
				}
				hasTurningRoot = (minDot < 0.90f);
			}

			// Trim tail frames of long non-looping clips so 0.60s future trajectory queries never clamp at clip end.
			const float effectiveSampleDuration = (!entry.looping && duration > 1.0f)
				? std::max(0.1f, duration - 0.65f)
				: duration;
			const uint32_t sampleCount = std::max(1u, static_cast<uint32_t>(std::floor(effectiveSampleDuration * sampleHz)));
			++m_indexedClipCount;

			for (uint32_t s = 0; s < sampleCount; ++s)
			{
				const float t = static_cast<float>(s) * dt;
				if (!animator.SampleClipLocalTRS(clipHandle, t, entry.looping, poseCurr)) continue;

				const float tPrev = entry.looping
					? (t - dt < 0.0f ? duration + (t - dt) : t - dt)
					: std::max(0.0f, t - dt);
				const float tNext = entry.looping
					? std::fmod(t + dt, duration)
					: std::min(duration, t + dt);
				const float boneVelSpan = (tNext > tPrev) ? (tNext - tPrev) : (2.0f * dt);

				animator.SampleClipLocalTRS(clipHandle, tPrev, entry.looping, posePrev);
				animator.SampleClipLocalTRS(clipHandle, tNext, entry.looping, poseNext);

				float feat[MOTION_FEATURE_DIM] = {};

				// Determine frame-t horizontal basis for rotation-invariant trajectory projection.
				DirectX::SimpleMath::Vector3 frameFwd = DirectX::SimpleMath::Vector3::Forward;
				DirectX::SimpleMath::Vector3 frameRight = DirectX::SimpleMath::Vector3::Right;
				if (hasTurningRoot && m_rootBoneIndex >= 0)
				{
					frameFwd = ExtractHorizontalForward(
						ComputeBoneModelMatrix(poseCurr, parentIndices, boneCount, m_rootBoneIndex)
					);
					frameRight = DirectX::SimpleMath::Vector3(-frameFwd.z, 0.0f, frameFwd.x);
					if (frameRight.LengthSquared() > 0.0001f) frameRight.Normalize();
				}

				// Trajectory positions (0..7) and trajectory facings (8..15).
				if (hasRealRootMotion)
				{
					DirectX::SimpleMath::Vector3 pNow = DirectX::SimpleMath::Vector3::Zero;
					animator.GetClipRootTranslationAtTime(clipHandle, t, pNow);

					for (size_t k = 0; k < 4; ++k)
					{
						DirectX::SimpleMath::Vector3 pFut = DirectX::SimpleMath::Vector3::Zero;
						SampleWrappedRootTranslation(animator, clipHandle, duration, entry.looping, t + kTrajTimes[k], cycleDisp, pFut);
						const DirectX::SimpleMath::Vector3 disp = (pFut - pNow) * actorScale;
						feat[k * 2 + 0] = disp.Dot(frameRight);
						feat[k * 2 + 1] = disp.Dot(frameFwd);

						DirectX::SimpleMath::Vector3 futFwd(0.0f, 0.0f, 1.0f);
						if (hasTurningRoot && m_rootBoneIndex >= 0)
						{
							const float wrappedT = entry.looping
								? std::fmod(t + kTrajTimes[k], duration)
								: std::min(duration, t + kTrajTimes[k]);
							animator.SampleClipLocalTRS(clipHandle, wrappedT, entry.looping, poseYawCheck);
							const DirectX::SimpleMath::Vector3 worldFutFwd = ExtractHorizontalForward(
								ComputeBoneModelMatrix(poseYawCheck, parentIndices, boneCount, m_rootBoneIndex)
							);
							futFwd.x = worldFutFwd.Dot(frameRight);
							futFwd.z = worldFutFwd.Dot(frameFwd);
						}
						feat[8 + k * 2 + 0] = futFwd.x;
						feat[8 + k * 2 + 1] = futFwd.z;
					}

					DirectX::SimpleMath::Vector3 pBack = DirectX::SimpleMath::Vector3::Zero;
					DirectX::SimpleMath::Vector3 pAhead = DirectX::SimpleMath::Vector3::Zero;
					SampleWrappedRootTranslation(animator, clipHandle, duration, entry.looping, t - dt, cycleDisp, pBack);
					SampleWrappedRootTranslation(animator, clipHandle, duration, entry.looping, t + dt, cycleDisp, pAhead);
					const DirectX::SimpleMath::Vector3 rootVel = ((pAhead - pBack) * actorScale) / (2.0f * dt);
					feat[16] = rootVel.Dot(frameRight);
					feat[17] = rootVel.y;
					feat[18] = rootVel.Dot(frameFwd);
				}
				else
				{
					const DirectX::SimpleMath::Vector3& fbVel = entry.fallbackLocalVelocity;
					for (size_t k = 0; k < 4; ++k)
					{
						feat[k * 2 + 0] = fbVel.x * kTrajTimes[k];
						feat[k * 2 + 1] = fbVel.z * kTrajTimes[k];
						feat[8 + k * 2 + 0] = 0.0f;
						feat[8 + k * 2 + 1] = 1.0f;
					}
					feat[16] = fbVel.x;
					feat[17] = fbVel.y;
					feat[18] = fbVel.z;
				}

				// Feature bone positions (19..24) and velocities (25..30) relative to root bone.
				const DirectX::SimpleMath::Vector3 posACurr = (m_featureBoneA >= 0)
					? ComputeRootRelativeBonePosition(poseCurr, parentIndices, boneCount, m_featureBoneA, m_rootBoneIndex, actorScale)
					: DirectX::SimpleMath::Vector3::Zero;
				const DirectX::SimpleMath::Vector3 posBCurr = (m_featureBoneB >= 0)
					? ComputeRootRelativeBonePosition(poseCurr, parentIndices, boneCount, m_featureBoneB, m_rootBoneIndex, actorScale)
					: DirectX::SimpleMath::Vector3::Zero;

				const DirectX::SimpleMath::Vector3 posAPrev = (m_featureBoneA >= 0)
					? ComputeRootRelativeBonePosition(posePrev, parentIndices, boneCount, m_featureBoneA, m_rootBoneIndex, actorScale)
					: DirectX::SimpleMath::Vector3::Zero;
				const DirectX::SimpleMath::Vector3 posANext = (m_featureBoneA >= 0)
					? ComputeRootRelativeBonePosition(poseNext, parentIndices, boneCount, m_featureBoneA, m_rootBoneIndex, actorScale)
					: DirectX::SimpleMath::Vector3::Zero;

				const DirectX::SimpleMath::Vector3 posBPrev = (m_featureBoneB >= 0)
					? ComputeRootRelativeBonePosition(posePrev, parentIndices, boneCount, m_featureBoneB, m_rootBoneIndex, actorScale)
					: DirectX::SimpleMath::Vector3::Zero;
				const DirectX::SimpleMath::Vector3 posBNext = (m_featureBoneB >= 0)
					? ComputeRootRelativeBonePosition(poseNext, parentIndices, boneCount, m_featureBoneB, m_rootBoneIndex, actorScale)
					: DirectX::SimpleMath::Vector3::Zero;

				const DirectX::SimpleMath::Vector3 velA = (posANext - posAPrev) / std::max(0.001f, boneVelSpan);
				const DirectX::SimpleMath::Vector3 velB = (posBNext - posBPrev) / std::max(0.001f, boneVelSpan);

				feat[19] = posACurr.x;
				feat[20] = posACurr.y;
				feat[21] = posACurr.z;
				feat[22] = posBCurr.x;
				feat[23] = posBCurr.y;
				feat[24] = posBCurr.z;
				feat[25] = velA.x;
				feat[26] = velA.y;
				feat[27] = velA.z;
				feat[28] = velB.x;
				feat[29] = velB.y;
				feat[30] = velB.z;

				MotionPoseMetadata meta;
				meta.clip = clipHandle;
				meta.time = t;
				meta.clipDuration = duration;
				meta.looping = entry.looping;
				meta.tags = entryTags;
				meta.costBias = entry.costBias;
				m_frames.push_back(meta);
				rawFeatures.insert(rawFeatures.end(), feat, feat + MOTION_FEATURE_DIM);
			}
		}

		const size_t frameCount = m_frames.size();
		if (frameCount == 0) return;

		// Compute per-dimension mean across all indexed poses.
		double meanAccum[MOTION_FEATURE_DIM] = {};
		for (size_t f = 0; f < frameCount; ++f)
		{
			const float* feat = &rawFeatures[f * MOTION_FEATURE_DIM];
			for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
			{
				meanAccum[d] += static_cast<double>(feat[d]);
			}
		}
		for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
		{
			m_featureMean[d] = static_cast<float>(meanAccum[d] / static_cast<double>(frameCount));
		}

		// Standardize using isotropic group std-dev so XYZ/XZ axes keep true physical proportions.
		const float stdTrajPos = ComputeGroupStdDev(rawFeatures, frameCount, 0, 8, m_featureMean);
		const float stdTrajFacing = ComputeGroupStdDev(rawFeatures, frameCount, 8, 8, m_featureMean);
		const float stdRootVel = ComputeGroupStdDev(rawFeatures, frameCount, 16, 3, m_featureMean);
		const float stdBonePos = ComputeGroupStdDev(rawFeatures, frameCount, 19, 6, m_featureMean);
		const float stdBoneVel = ComputeGroupStdDev(rawFeatures, frameCount, 25, 6, m_featureMean);

		const float sTrajPos = config.trajectoryPositionWeight / stdTrajPos;
		const float sTrajFacing = config.trajectoryFacingWeight / stdTrajFacing;
		const float sRootVel = config.rootVelocityWeight / stdRootVel;
		const float sBonePos = config.bonePositionWeight / stdBonePos;
		const float sBoneVel = config.boneVelocityWeight / stdBoneVel;

		for (size_t d = 0; d < 8; ++d) m_featureScale[d] = sTrajPos;
		for (size_t d = 8; d < 16; ++d) m_featureScale[d] = sTrajFacing;
		for (size_t d = 16; d < 19; ++d) m_featureScale[d] = sRootVel;
		for (size_t d = 19; d < 25; ++d) m_featureScale[d] = sBonePos;
		for (size_t d = 25; d < 31; ++d) m_featureScale[d] = sBoneVel;

		m_normalizedFeatures.resize(frameCount * MOTION_FEATURE_DIM);
		for (size_t f = 0; f < frameCount; ++f)
		{
			const float* src = &rawFeatures[f * MOTION_FEATURE_DIM];
			float* dst = &m_normalizedFeatures[f * MOTION_FEATURE_DIM];
			for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
			{
				dst[d] = (src[d] - m_featureMean[d]) * m_featureScale[d];
			}
		}
	}

	void MotionDatabase::QueryBestMatch(
		const float rawQuery[MOTION_FEATURE_DIM],
		const TagBitset& requiredTags,
		const TagBitset& forbiddenTags,
		ClipHandle currentClip,
		float currentTime,
		float continuingCostBias,
		float minSameClipJumpDelta,
		MotionQueryResult& outResult
	) const noexcept
	{
		outResult = MotionQueryResult{};
		const size_t frameCount = m_frames.size();
		if (frameCount == 0 || m_normalizedFeatures.size() < frameCount * MOTION_FEATURE_DIM)
		{
			return;
		}

		float queryNorm[MOTION_FEATURE_DIM];
		for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
		{
			queryNorm[d] = (rawQuery[d] - m_featureMean[d]) * m_featureScale[d];
		}

		// Ignore requested tags absent from every indexed clip so e.g. unused "Strafe" never drops "Sprint".
		const TagBitset effectiveRequired = requiredTags & m_databaseTagUnion;

		float bestCost = FLT_MAX;
		uint32_t bestIndex = 0;
		bool foundTagged = false;

		for (size_t f = 0; f < frameCount; ++f)
		{
			const MotionPoseMetadata& meta = m_frames[f];
			if (!meta.tags.Matches(effectiveRequired, forbiddenTags)) continue;

			const float* feat = &m_normalizedFeatures[f * MOTION_FEATURE_DIM];
			float cost = meta.costBias;
			for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
			{
				const float diff = feat[d] - queryNorm[d];
				cost += diff * diff;
			}

			// Hysteresis bonus prevents tiny cost ties from triggering constant micro-cuts.
			if (meta.clip == currentClip &&
				ComputeClipTimeDelta(meta.time, currentTime, meta.clipDuration, meta.looping) <= minSameClipJumpDelta)
			{
				cost += continuingCostBias;
			}

			if (cost < bestCost)
			{
				bestCost = cost;
				bestIndex = static_cast<uint32_t>(f);
				foundTagged = true;
			}
		}

		// Fallback to untagged search if a requested tag combination has zero clips in the database.
		if (!foundTagged && (!effectiveRequired.IsEmpty() || !forbiddenTags.IsEmpty()))
		{
			for (size_t f = 0; f < frameCount; ++f)
			{
				const MotionPoseMetadata& meta = m_frames[f];
				const float* feat = &m_normalizedFeatures[f * MOTION_FEATURE_DIM];
				float cost = meta.costBias;
				for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
				{
					const float diff = feat[d] - queryNorm[d];
					cost += diff * diff;
				}
				if (meta.clip == currentClip &&
					ComputeClipTimeDelta(meta.time, currentTime, meta.clipDuration, meta.looping) <= minSameClipJumpDelta)
				{
					cost += continuingCostBias;
				}
				if (cost < bestCost)
				{
					bestCost = cost;
					bestIndex = static_cast<uint32_t>(f);
					foundTagged = true;
				}
			}
		}

		if (foundTagged)
		{
			const MotionPoseMetadata& winner = m_frames[bestIndex];
			outResult.clip = winner.clip;
			outResult.time = winner.time;
			outResult.bestCost = bestCost;
			outResult.frameIndex = bestIndex;
			outResult.found = true;
		}
	}
}
