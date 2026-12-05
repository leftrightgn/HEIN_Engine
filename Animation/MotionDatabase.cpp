#include "pch.h"
#include "MotionDatabase.h"
#include "../Assets/AssetRegistry.h"
#include "../Common/json.hpp"
#include "../Components/AnimatorComponent.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <fstream>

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

	static DirectX::SimpleMath::Vector3 ExtractHorizontalForwardFromQuat(const DirectX::SimpleMath::Quaternion& q) noexcept
	{
		DirectX::SimpleMath::Vector3 fwd = DirectX::SimpleMath::Vector3::Transform(
			DirectX::SimpleMath::Vector3::Forward,
			q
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

	static DirectX::SimpleMath::Vector3 SampleTrajectoryFacingLocal(
		const AnimatorComponent& animator,
		ClipHandle clip,
		float duration,
		bool looping,
		bool hasTurningRoot,
		float queryTime,
		const DirectX::SimpleMath::Vector3& frameRight,
		const DirectX::SimpleMath::Vector3& frameFwd
	)
	{
		DirectX::SimpleMath::Vector3 localFacing(0.0f, 0.0f, 1.0f);
		if (!hasTurningRoot) return localFacing;

		float sampleT = queryTime;
		if (looping && duration > 0.0001f)
		{
			sampleT = std::fmod(queryTime, duration);
			if (sampleT < 0.0f) sampleT += duration;
		}
		else
		{
			sampleT = std::clamp(queryTime, 0.0f, duration);
		}
		DirectX::SimpleMath::Quaternion rootRot = DirectX::SimpleMath::Quaternion::Identity;
		if (!animator.GetClipRootRotationAtTime(clip, sampleT, rootRot)) return localFacing;
		const DirectX::SimpleMath::Vector3 worldFwd = ExtractHorizontalForwardFromQuat(rootRot);
		localFacing.x = worldFwd.Dot(frameRight);
		localFacing.z = worldFwd.Dot(frameFwd);
		return localFacing;
	}

	// Load reusable MotionClipEntry list from an external MotionDB JSON file.
	static bool LoadMotionClipEntriesFromFile(
		const std::string& path,
		std::vector<MotionClipEntry>& outEntries
	)
	{
		outEntries.clear();
		if (path.empty()) return false;

		const std::string resolvedPath = AssetRegistry::ResolvePath(path);
		std::ifstream in(resolvedPath);
		if (!in.is_open() && resolvedPath != path)
		{
			in.open(path);
		}
		if (!in.is_open()) return false;

		try
		{
			nlohmann::json rootJson;
			in >> rootJson;
			const char* arrKey = rootJson.contains("ClipEntries") ? "ClipEntries"
				: (rootJson.contains("clipEntries") ? "clipEntries" : nullptr);
			if (!arrKey || !rootJson[arrKey].is_array()) return false;

			for (const auto& entryJson : rootJson[arrKey])
			{
				if (!entryJson.is_object()) continue;
				MotionClipEntry entry;
				entry.clipName = entryJson.value("ClipName", entryJson.value("clipName", std::string()));
				if (entry.clipName.empty()) continue;

				const char* tagsKey = entryJson.contains("Tags") ? "Tags"
					: (entryJson.contains("tags") ? "tags" : nullptr);
				if (tagsKey && entryJson[tagsKey].is_array())
				{
					for (const auto& tagVal : entryJson[tagsKey])
					{
						if (tagVal.is_string()) entry.tags.push_back(tagVal.get<std::string>());
					}
				}
				const char* fbKey = entryJson.contains("FallbackVelocity") ? "FallbackVelocity"
					: (entryJson.contains("fallbackVelocity") ? "fallbackVelocity" : nullptr);
				if (fbKey && entryJson[fbKey].is_array() && entryJson[fbKey].size() >= 3)
				{
					entry.fallbackLocalVelocity.x = entryJson[fbKey][0].get<float>();
					entry.fallbackLocalVelocity.y = entryJson[fbKey][1].get<float>();
					entry.fallbackLocalVelocity.z = entryJson[fbKey][2].get<float>();
				}
				entry.looping = entryJson.value("Looping", entryJson.value("looping", true));
				entry.costBias = entryJson.value("CostBias", entryJson.value("costBias", 0.0f));
				outEntries.push_back(std::move(entry));
			}
			return !outEntries.empty();
		}
		catch (...)
		{
			outEntries.clear();
			return false;
		}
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
		if (rootBoneIndex < 0)
		{
			return bonePos * actorScale;
		}
		const DirectX::SimpleMath::Matrix rootMat = ComputeBoneModelMatrix(pose, parentIndices, boneCount, rootBoneIndex);
		const DirectX::SimpleMath::Vector3 rel = (bonePos - rootMat.Translation()) * actorScale;
		const DirectX::SimpleMath::Vector3 rootFwd = ExtractHorizontalForward(rootMat);
		DirectX::SimpleMath::Vector3 rootRight(-rootFwd.z, 0.0f, rootFwd.x);
		if (rootRight.LengthSquared() > 0.0001f)
		{
			rootRight.Normalize();
		}
		// Express foot positions in root-facing space so curved arcs match the root-locked live skeleton.
		return DirectX::SimpleMath::Vector3(rel.Dot(rootRight), rel.y, -rel.Dot(rootFwd));
	}

	void MotionDatabase::Clear()
	{
		m_frames.clear();
		m_quantizedFeatures.clear();
		m_chunks.clear();
		m_clipRanges.clear();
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

		std::vector<MotionClipEntry> effectiveEntries = config.clipEntries;
		if (effectiveEntries.empty() && !config.motionSetPath.empty())
		{
			LoadMotionClipEntriesFromFile(config.motionSetPath, effectiveEntries);
		}
		if (effectiveEntries.empty())
		{
			effectiveEntries = BuildDefaultEntriesForAnimator(animator, config);
		}
		if (effectiveEntries.empty()) return;

		const std::vector<int>& parentVec = animator.GetParentBoneIndices();
		const int* parentIndices = (parentVec.size() == boneCount) ? parentVec.data() : nullptr;

		const float sampleHz = std::clamp(config.sampleRateHz, 10.0f, 120.0f);
		const float dt = 1.0f / sampleHz;
		static constexpr float kPastTimes[2] = { -0.30f, -0.15f };
		static constexpr float kTrajTimes[4] = { 0.15f, 0.30f, 0.45f, 0.60f };

		std::vector<float> rawFeatures;
		AnimationPose poseCurr;
		AnimationPose posePrev;
		AnimationPose poseNext;
		poseCurr.Resize(boneCount);
		posePrev.Resize(boneCount);
		poseNext.Resize(boneCount);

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

			// Query root rotation directly so retargeted separate-ground-root clips preserve their true turn trajectory.
			bool hasTurningRoot = false;
			if (!entry.looping && m_rootBoneIndex >= 0)
			{
				DirectX::SimpleMath::Quaternion rootRot0 = DirectX::SimpleMath::Quaternion::Identity;
				animator.GetClipRootRotationAtTime(clipHandle, 0.0, rootRot0);
				const DirectX::SimpleMath::Vector3 fwd0 = ExtractHorizontalForwardFromQuat(rootRot0);
				float minDot = 1.0f;
				for (uint32_t p = 1; p <= probeCount; ++p)
				{
					const float pt = std::min(duration, static_cast<float>(p) * dt);
					DirectX::SimpleMath::Quaternion rootRotP = DirectX::SimpleMath::Quaternion::Identity;
					animator.GetClipRootRotationAtTime(clipHandle, pt, rootRotP);
					const DirectX::SimpleMath::Vector3 fwdP = ExtractHorizontalForwardFromQuat(rootRotP);
					minDot = std::min(minDot, fwd0.Dot(fwdP));
				}
				hasTurningRoot = (minDot < 0.90f);
			}

			// Trim a gentle tail margin on non-looping Start/Stop/Pivot clips so short transition clips stay searchable.
			const float trimTail = std::min(0.35f, duration * 0.25f);
			const float effectiveSampleDuration = (!entry.looping && duration > 0.5f)
				? std::max(0.1f, duration - trimTail)
				: duration;
			const uint32_t sampleCount = std::max(1u, static_cast<uint32_t>(std::floor(effectiveSampleDuration * sampleHz)));
			const uint32_t clipRangeStart = static_cast<uint32_t>(m_frames.size());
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
					DirectX::SimpleMath::Quaternion rootRotCurr = DirectX::SimpleMath::Quaternion::Identity;
					if (animator.GetClipRootRotationAtTime(clipHandle, t, rootRotCurr))
					{
						frameFwd = ExtractHorizontalForwardFromQuat(rootRotCurr);
					}
					frameRight = DirectX::SimpleMath::Vector3(-frameFwd.z, 0.0f, frameFwd.x);
					if (frameRight.LengthSquared() > 0.0001f) frameRight.Normalize();
				}

				// Past trajectory (0..3 pos, 35..38 facing), future trajectory (4..11 pos, 12..19 facing), root velocity (20..22).
				if (hasRealRootMotion)
				{
					DirectX::SimpleMath::Vector3 pNow = DirectX::SimpleMath::Vector3::Zero;
					animator.GetClipRootTranslationAtTime(clipHandle, t, pNow);

					for (size_t k = 0; k < 2; ++k)
					{
						DirectX::SimpleMath::Vector3 pPast = DirectX::SimpleMath::Vector3::Zero;
						SampleWrappedRootTranslation(animator, clipHandle, duration, entry.looping, t + kPastTimes[k], cycleDisp, pPast);
						const DirectX::SimpleMath::Vector3 dispPast = (pPast - pNow) * actorScale;
						feat[k * 2 + 0] = dispPast.Dot(frameRight);
						feat[k * 2 + 1] = dispPast.Dot(frameFwd);

						const DirectX::SimpleMath::Vector3 pastFacing = SampleTrajectoryFacingLocal(
							animator, clipHandle, duration, entry.looping, hasTurningRoot,
							t + kPastTimes[k], frameRight, frameFwd
						);
						feat[35 + k * 2 + 0] = pastFacing.x;
						feat[35 + k * 2 + 1] = pastFacing.z;
					}

					for (size_t k = 0; k < 4; ++k)
					{
						DirectX::SimpleMath::Vector3 pFut = DirectX::SimpleMath::Vector3::Zero;
						SampleWrappedRootTranslation(animator, clipHandle, duration, entry.looping, t + kTrajTimes[k], cycleDisp, pFut);
						const DirectX::SimpleMath::Vector3 disp = (pFut - pNow) * actorScale;
						feat[4 + k * 2 + 0] = disp.Dot(frameRight);
						feat[4 + k * 2 + 1] = disp.Dot(frameFwd);

						const DirectX::SimpleMath::Vector3 futFwd = SampleTrajectoryFacingLocal(
							animator, clipHandle, duration, entry.looping, hasTurningRoot,
							t + kTrajTimes[k], frameRight, frameFwd
						);
						feat[12 + k * 2 + 0] = futFwd.x;
						feat[12 + k * 2 + 1] = futFwd.z;
					}

					DirectX::SimpleMath::Vector3 pBack = DirectX::SimpleMath::Vector3::Zero;
					DirectX::SimpleMath::Vector3 pAhead = DirectX::SimpleMath::Vector3::Zero;
					SampleWrappedRootTranslation(animator, clipHandle, duration, entry.looping, t - dt, cycleDisp, pBack);
					SampleWrappedRootTranslation(animator, clipHandle, duration, entry.looping, t + dt, cycleDisp, pAhead);
					const DirectX::SimpleMath::Vector3 rootVel = ((pAhead - pBack) * actorScale) / (2.0f * dt);
					feat[20] = rootVel.Dot(frameRight);
					feat[21] = rootVel.y;
					feat[22] = rootVel.Dot(frameFwd);
				}
				else
				{
					const DirectX::SimpleMath::Vector3& fbVel = entry.fallbackLocalVelocity;
					for (size_t k = 0; k < 2; ++k)
					{
						feat[k * 2 + 0] = fbVel.x * kPastTimes[k];
						feat[k * 2 + 1] = fbVel.z * kPastTimes[k];
						const DirectX::SimpleMath::Vector3 pastFacing = SampleTrajectoryFacingLocal(
							animator, clipHandle, duration, entry.looping, hasTurningRoot,
							t + kPastTimes[k], frameRight, frameFwd
						);
						feat[35 + k * 2 + 0] = pastFacing.x;
						feat[35 + k * 2 + 1] = pastFacing.z;
					}
					for (size_t k = 0; k < 4; ++k)
					{
						feat[4 + k * 2 + 0] = fbVel.x * kTrajTimes[k];
						feat[4 + k * 2 + 1] = fbVel.z * kTrajTimes[k];
						const DirectX::SimpleMath::Vector3 futFwd = SampleTrajectoryFacingLocal(
							animator, clipHandle, duration, entry.looping, hasTurningRoot,
							t + kTrajTimes[k], frameRight, frameFwd
						);
						feat[12 + k * 2 + 0] = futFwd.x;
						feat[12 + k * 2 + 1] = futFwd.z;
					}
					feat[20] = fbVel.x;
					feat[21] = fbVel.y;
					feat[22] = fbVel.z;
				}

				// Feature bone positions (23..28) and velocities (29..34) relative to root bone.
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

				feat[23] = posACurr.x;
				feat[24] = posACurr.y;
				feat[25] = posACurr.z;
				feat[26] = posBCurr.x;
				feat[27] = posBCurr.y;
				feat[28] = posBCurr.z;
				feat[29] = velA.x;
				feat[30] = velA.y;
				feat[31] = velA.z;
				feat[32] = velB.x;
				feat[33] = velB.y;
				feat[34] = velB.z;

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

			if (m_frames.size() > clipRangeStart && clipHandle.IsValid())
			{
				if (clipHandle.index >= m_clipRanges.size())
				{
					m_clipRanges.resize(static_cast<size_t>(clipHandle.index) + 1u);
				}
				if (m_clipRanges[clipHandle.index].frameCount == 0)
				{
					m_clipRanges[clipHandle.index] = ClipFrameRange{
						clipRangeStart,
						static_cast<uint32_t>(m_frames.size() - clipRangeStart),
						duration
					};
				}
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
		const float stdPastPos = ComputeGroupStdDev(rawFeatures, frameCount, 0, 4, m_featureMean);
		const float stdTrajPos = ComputeGroupStdDev(rawFeatures, frameCount, 4, 8, m_featureMean);
		const float stdTrajFacing = ComputeGroupStdDev(rawFeatures, frameCount, 12, 8, m_featureMean);
		const float stdRootVel = ComputeGroupStdDev(rawFeatures, frameCount, 20, 3, m_featureMean);
		const float stdBonePos = ComputeGroupStdDev(rawFeatures, frameCount, 23, 6, m_featureMean);
		const float stdBoneVel = ComputeGroupStdDev(rawFeatures, frameCount, 29, 6, m_featureMean);
		const float stdPastFacing = ComputeGroupStdDev(rawFeatures, frameCount, 35, 4, m_featureMean);

		const float sPastPos = config.pastTrajectoryPositionWeight / stdPastPos;
		const float sTrajPos = config.trajectoryPositionWeight / stdTrajPos;
		const float sTrajFacing = config.trajectoryFacingWeight / stdTrajFacing;
		const float sRootVel = config.rootVelocityWeight / stdRootVel;
		const float sBonePos = config.bonePositionWeight / stdBonePos;
		const float sBoneVel = config.boneVelocityWeight / stdBoneVel;
		const float sPastFacing = config.pastTrajectoryFacingWeight / stdPastFacing;

		for (size_t d = 0; d < 4; ++d) m_featureScale[d] = sPastPos;
		for (size_t d = 4; d < 12; ++d) m_featureScale[d] = sTrajPos;
		for (size_t d = 12; d < 20; ++d) m_featureScale[d] = sTrajFacing;
		for (size_t d = 20; d < 23; ++d) m_featureScale[d] = sRootVel;
		for (size_t d = 23; d < 29; ++d) m_featureScale[d] = sBonePos;
		for (size_t d = 29; d < 35; ++d) m_featureScale[d] = sBoneVel;
		for (size_t d = 35; d < 39; ++d) m_featureScale[d] = sPastFacing;

		// Pack normalized features into 16-bit signed ints to halve RAM while preserving chunk pruning bounds.
		m_quantizedFeatures.resize(frameCount * MOTION_FEATURE_DIM);
		for (size_t f = 0; f < frameCount; ++f)
		{
			const float* src = &rawFeatures[f * MOTION_FEATURE_DIM];
			int16_t* dst = &m_quantizedFeatures[f * MOTION_FEATURE_DIM];
			for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
			{
				const float v = std::clamp(
					(src[d] - m_featureMean[d]) * m_featureScale[d],
					-MOTION_FEATURE_QUANT_RANGE,
					MOTION_FEATURE_QUANT_RANGE
				);
				dst[d] = static_cast<int16_t>(std::lround(v * MOTION_FEATURE_QUANT_SCALE));
			}
		}

		// Build 16-frame AABB bounds so QueryBestMatch prunes uncompetitive pose chunks exactly.
		m_chunks.clear();
		const size_t chunkCount = (frameCount + MOTION_CHUNK_SIZE - 1) / MOTION_CHUNK_SIZE;
		m_chunks.reserve(chunkCount);
		for (size_t start = 0; start < frameCount; start += MOTION_CHUNK_SIZE)
		{
			const size_t end = std::min(frameCount, start + MOTION_CHUNK_SIZE);
			MotionChunkBounds chunk;
			chunk.startFrame = static_cast<uint32_t>(start);
			chunk.frameCount = static_cast<uint32_t>(end - start);
			chunk.minCostBias = FLT_MAX;
			chunk.minClipIndex = 0xFFFFFFFFu;
			chunk.maxClipIndex = 0u;
			for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
			{
				chunk.minBound[d] = FLT_MAX;
				chunk.maxBound[d] = -FLT_MAX;
			}
			for (size_t f = start; f < end; ++f)
			{
				const MotionPoseMetadata& meta = m_frames[f];
				chunk.tagUnion = chunk.tagUnion | meta.tags;
				chunk.minCostBias = std::min(chunk.minCostBias, meta.costBias);
				if (meta.clip.IsValid())
				{
					chunk.minClipIndex = std::min<uint32_t>(chunk.minClipIndex, meta.clip.index);
					chunk.maxClipIndex = std::max<uint32_t>(chunk.maxClipIndex, meta.clip.index);
				}
				const int16_t* feat = &m_quantizedFeatures[f * MOTION_FEATURE_DIM];
				for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
				{
					const float fVal = static_cast<float>(feat[d]) * MOTION_FEATURE_DEQUANT_SCALE;
					chunk.minBound[d] = std::min(chunk.minBound[d], fVal);
					chunk.maxBound[d] = std::max(chunk.maxBound[d], fVal);
				}
			}
			m_chunks.push_back(chunk);
		}

		m_frames.shrink_to_fit();
		m_quantizedFeatures.shrink_to_fit();
		m_chunks.shrink_to_fit();
		m_clipRanges.shrink_to_fit();
	}

	void MotionDatabase::QueryBestMatch(
		const float rawQuery[MOTION_FEATURE_DIM],
		const TagBitset& requiredTags,
		const TagBitset& forbiddenTags,
		ClipHandle currentClip,
		float currentTime,
		float continuingCostBias,
		float minSameClipJumpDelta,
		MotionQueryResult& outResult,
		float excludeCurrentClipAfterTime,
		float nonLoopingCostPenalty,
		bool ignoreBoneFeatures
	) const noexcept
	{
		outResult = MotionQueryResult{};
		const size_t frameCount = m_frames.size();
		if (frameCount == 0 || m_quantizedFeatures.size() < frameCount * MOTION_FEATURE_DIM)
		{
			return;
		}
		const float safeNonLoopPenalty = std::max(0.0f, nonLoopingCostPenalty);

		float queryNorm[MOTION_FEATURE_DIM];
		for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
		{
			queryNorm[d] = (rawQuery[d] - m_featureMean[d]) * m_featureScale[d];
		}

		// Ignore requested tags absent from every indexed clip so e.g. unused "Strafe" never drops "Sprint".
		const TagBitset effectiveRequired = requiredTags & m_databaseTagUnion;

		auto searchChunks = [&](bool useTagFilter, float& bestCost, uint32_t& bestIndex) -> bool
		{
			bool foundAny = false;
			auto evalFrame = [&](size_t f)
			{
				const MotionPoseMetadata& meta = m_frames[f];
				if (useTagFilter && !meta.tags.Matches(effectiveRequired, forbiddenTags)) return;
				// Reject dying tail frames of non-looping clips so finished stops/idle-breaks always transition out
				if (excludeCurrentClipAfterTime >= 0.0f &&
					meta.clip == currentClip &&
					meta.time >= excludeCurrentClipAfterTime)
				{
					return;
				}
				// Never enter another non-looping clip inside its dying tail so finished stops/turns transition to live clips.
				if (!meta.looping && meta.clip != currentClip && meta.clipDuration > 0.15f)
				{
					const float otherTailMargin = std::min(0.45f, meta.clipDuration * 0.35f);
					if (meta.time >= meta.clipDuration - otherTailMargin)
					{
						return;
					}
				}

				float cost = meta.costBias + (!meta.looping ? safeNonLoopPenalty : 0.0f);
				if (meta.clip == currentClip &&
					ComputeClipTimeDelta(meta.time, currentTime, meta.clipDuration, meta.looping) <= minSameClipJumpDelta)
				{
					cost += continuingCostBias;
				}
				if (cost >= bestCost) return;

				const int16_t* feat = &m_quantizedFeatures[f * MOTION_FEATURE_DIM];
				for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
				{
					// Skip uninitialized foot-bone dimensions during cold-start queries before the first pose evaluates.
					if (ignoreBoneFeatures && d >= 23 && d < 35) continue;
					const float diff = static_cast<float>(feat[d]) * MOTION_FEATURE_DEQUANT_SCALE - queryNorm[d];
					cost += diff * diff;
					if (cost >= bestCost) return;
				}

				bestCost = cost;
				bestIndex = static_cast<uint32_t>(f);
				foundAny = true;
			};

			// Warm-start bestCost near the currently playing clip phase so most chunks prune immediately.
			if (currentClip.IsValid() && currentClip.index < m_clipRanges.size())
			{
				const ClipFrameRange& range = m_clipRanges[currentClip.index];
				if (range.frameCount > 0 && range.duration > 0.0001f)
				{
					const float wrappedTime = std::clamp(std::fmod(std::max(0.0f, currentTime), range.duration), 0.0f, range.duration);
					const uint32_t relIdx = std::min(
						range.frameCount - 1u,
						static_cast<uint32_t>((wrappedTime / range.duration) * static_cast<float>(range.frameCount))
					);
					evalFrame(static_cast<size_t>(range.startFrame + relIdx));
				}
			}

			const float minContinuingBonus = std::min(0.0f, continuingCostBias);
			for (const MotionChunkBounds& chunk : m_chunks)
			{
				if (useTagFilter && (chunk.tagUnion & effectiveRequired) != effectiveRequired)
				{
					continue;
				}

				const bool mayHoldCurrent = currentClip.IsValid()
					&& currentClip.index >= chunk.minClipIndex
					&& currentClip.index <= chunk.maxClipIndex;
				float lb = chunk.minCostBias + (mayHoldCurrent ? minContinuingBonus : 0.0f);
				if (lb >= bestCost) continue;

				for (size_t d = 0; d < MOTION_FEATURE_DIM; ++d)
				{
					if (ignoreBoneFeatures && d >= 23 && d < 35) continue;
					const float lo = chunk.minBound[d] - queryNorm[d];
					const float hi = queryNorm[d] - chunk.maxBound[d];
					const float delta = (lo > 0.0f) ? lo : ((hi > 0.0f) ? hi : 0.0f);
					lb += delta * delta;
					if (lb >= bestCost) break;
				}
				if (lb >= bestCost) continue;

				const size_t end = static_cast<size_t>(chunk.startFrame) + chunk.frameCount;
				for (size_t f = chunk.startFrame; f < end; ++f)
				{
					evalFrame(f);
				}
			}
			return foundAny;
		};

		float bestCost = FLT_MAX;
		uint32_t bestIndex = 0;
		bool foundMatch = searchChunks(true, bestCost, bestIndex);

		// Fallback to untagged search if a requested tag combination has zero clips in the database.
		if (!foundMatch && (!effectiveRequired.IsEmpty() || !forbiddenTags.IsEmpty()))
		{
			bestCost = FLT_MAX;
			bestIndex = 0;
			foundMatch = searchChunks(false, bestCost, bestIndex);
		}

		if (foundMatch)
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
