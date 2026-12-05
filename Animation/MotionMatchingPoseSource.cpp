#include "pch.h"
#include "MotionMatchingPoseSource.h"
#include "../Components/AnimatorComponent.h"
#include "../Components/TransformComponent.h"
#include "../Entities/Actor.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

namespace HEIN
{
	static std::unordered_map<std::string, std::weak_ptr<MotionDatabase>> s_motionDbCache;

	static void HashBytesFnv1a(uint64_t& h, const void* data, size_t size) noexcept
	{
		const uint8_t* bytes = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			h ^= bytes[i];
			h *= 1099511628211ull;
		}
	}

	static void HashFloatFnv1a(uint64_t& h, float v) noexcept
	{
		const int32_t q = static_cast<int32_t>(std::lround(v * 1000.0f));
		HashBytesFnv1a(h, &q, sizeof(q));
	}

	static std::string BuildMotionDbCacheKey(
		const AnimatorComponent& animator,
		const MotionMatchingConfig& config,
		const DirectX::SimpleMath::Vector3& actorScale
	)
	{
		uint64_t h = 14695981039346656037ull;
		const size_t boneCount = animator.GetBoneCount();
		const int rootIdx = animator.GetRootBoneIndex();
		const SkeletonProfile& profile = animator.GetSkeletonProfile();
		const std::wstring& boneNameA = config.featureBoneAName.empty() ? profile.leftFoot : config.featureBoneAName;
		const std::wstring& boneNameB = config.featureBoneBName.empty() ? profile.rightFoot : config.featureBoneBName;
		const int boneIdxA = animator.GetBoneIndexConst(boneNameA);
		const int boneIdxB = animator.GetBoneIndexConst(boneNameB);

		HashBytesFnv1a(h, &boneCount, sizeof(boneCount));
		HashBytesFnv1a(h, &rootIdx, sizeof(rootIdx));
		HashBytesFnv1a(h, &boneIdxA, sizeof(boneIdxA));
		HashBytesFnv1a(h, &boneIdxB, sizeof(boneIdxB));
		HashFloatFnv1a(h, actorScale.x);
		HashFloatFnv1a(h, actorScale.y);
		HashFloatFnv1a(h, actorScale.z);
		HashFloatFnv1a(h, config.sampleRateHz);
		HashFloatFnv1a(h, config.pastTrajectoryPositionWeight);
		HashFloatFnv1a(h, config.pastTrajectoryFacingWeight);
		HashFloatFnv1a(h, config.trajectoryPositionWeight);
		HashFloatFnv1a(h, config.trajectoryFacingWeight);
		HashFloatFnv1a(h, config.rootVelocityWeight);
		HashFloatFnv1a(h, config.bonePositionWeight);
		HashFloatFnv1a(h, config.boneVelocityWeight);

		const std::string& basePath = animator.GetBaseAnimSetPath();
		HashBytesFnv1a(h, basePath.data(), basePath.size());

		if (!config.clipEntries.empty())
		{
			for (const MotionClipEntry& entry : config.clipEntries)
			{
				HashBytesFnv1a(h, entry.clipName.data(), entry.clipName.size());
				const ClipHandle handle = animator.GetClipHandle(entry.clipName);
				const float dur = handle.IsValid() ? animator.GetClipDuration(handle) : 0.0f;
				HashBytesFnv1a(h, &handle.index, sizeof(handle.index));
				HashFloatFnv1a(h, dur);
				const uint8_t lp = entry.looping ? 1u : 0u;
				HashBytesFnv1a(h, &lp, sizeof(lp));
				HashFloatFnv1a(h, entry.costBias);
				for (const std::string& t : entry.tags)
				{
					HashBytesFnv1a(h, t.data(), t.size());
				}
			}
		}
		else
		{
			// Include current slot mapping hash so overridden or custom per-actor clips never collide.
			const std::vector<std::string> slotNames = animator.GetClipNames();
			for (size_t i = 0; i < slotNames.size(); ++i)
			{
				HashBytesFnv1a(h, &i, sizeof(i));
				HashBytesFnv1a(h, slotNames[i].data(), slotNames[i].size());
				const ClipHandle slotHandle = animator.GetClipHandle(slotNames[i]);
				const float dur = slotHandle.IsValid() ? animator.GetClipDuration(slotHandle) : 0.0f;
				HashFloatFnv1a(h, dur);
			}
		}

		// Hash sampled pose of Idle (or first valid clip) so different retarget scales or skeletons stay isolated.
		const ClipHandle sampleClip = animator.GetClipHandle("Idle");
		if (sampleClip.IsValid() && boneCount > 0)
		{
			AnimationPose probePose;
			probePose.Resize(boneCount);
			if (animator.SampleClipLocalTRS(sampleClip, 0.0, true, probePose) && probePose.BoneCount() >= boneCount)
			{
				const std::vector<int>& parents = animator.GetParentBoneIndices();
				const int* parentPtr = (parents.size() == boneCount) ? parents.data() : nullptr;
				if (boneIdxA >= 0)
				{
					const DirectX::SimpleMath::Vector3 pA = MotionDatabase::ComputeRootRelativeBonePosition(
						probePose, parentPtr, boneCount, boneIdxA, rootIdx, actorScale
					);
					HashFloatFnv1a(h, pA.x); HashFloatFnv1a(h, pA.y); HashFloatFnv1a(h, pA.z);
				}
				if (boneIdxB >= 0)
				{
					const DirectX::SimpleMath::Vector3 pB = MotionDatabase::ComputeRootRelativeBonePosition(
						probePose, parentPtr, boneCount, boneIdxB, rootIdx, actorScale
					);
					HashFloatFnv1a(h, pB.x); HashFloatFnv1a(h, pB.y); HashFloatFnv1a(h, pB.z);
				}
			}
		}

		char buf[32] = {};
		std::snprintf(buf, sizeof(buf), "|%016llx", static_cast<unsigned long long>(h));
		return config.motionSetPath + "|" + basePath + buf;
	}

	const MotionDatabase& MotionMatchingPoseSource::EmptyDatabase() noexcept
	{
		static const MotionDatabase s_emptyDb;
		return s_emptyDb;
	}

	void MotionMatchingPoseSource::SetConfig(const MotionMatchingConfig& config)
	{
		m_config = config;
		m_configDirty = true;
	}

	void MotionMatchingPoseSource::OnAnimSetChanged(const AnimatorComponent& animator)
	{
		m_builtActorScale = DirectX::SimpleMath::Vector3::One;
		if (Actor* owner = animator.GetOwner())
		{
			if (auto* tr = owner->GetComponent<TransformComponent>())
			{
				m_builtActorScale = tr->GetScale();
			}
		}

		const std::string cacheKey = BuildMotionDbCacheKey(animator, m_config, m_builtActorScale);
		std::shared_ptr<MotionDatabase> resolvedDb;
		auto cacheIt = s_motionDbCache.find(cacheKey);
		if (cacheIt != s_motionDbCache.end())
		{
			resolvedDb = cacheIt->second.lock();
		}
		if (!resolvedDb)
		{
			for (auto it = s_motionDbCache.begin(); it != s_motionDbCache.end(); )
			{
				if (it->second.expired()) it = s_motionDbCache.erase(it);
				else ++it;
			}
			resolvedDb = std::make_shared<MotionDatabase>();
			resolvedDb->Build(animator, m_config, m_builtActorScale);
			s_motionDbCache[cacheKey] = resolvedDb;
		}
		m_database = resolvedDb;

		m_searchTimer = m_config.searchInterval;
		m_prevBonePosA = DirectX::SimpleMath::Vector3::Zero;
		m_prevBonePosB = DirectX::SimpleMath::Vector3::Zero;
		m_currBoneVelA = DirectX::SimpleMath::Vector3::Zero;
		m_currBoneVelB = DirectX::SimpleMath::Vector3::Zero;
		m_hasPrevBoneSample = false;
		m_nearClipEndSearched = false;
		m_lastClipForTailCheck = ClipHandle{};
		m_lastQueryDesiredVel = DirectX::SimpleMath::Vector3::Zero;
		m_lastQueryRequiredTags.Clear();
		m_lastQueryForbiddenTags.Clear();
		m_lastResult = MotionQueryResult{};
		m_configDirty = false;
	}

	void MotionMatchingPoseSource::Evaluate(
		float deltaTime,
		const LocomotionIntent& intent,
		const DirectX::SimpleMath::Vector3& actorForward,
		const DirectX::SimpleMath::Vector3& actorRight,
		const PoseQueryContext& context,
		PoseSourceCommand& outCommand
	)
	{
		outCommand = PoseSourceCommand{};
		if (!m_database || m_database->IsEmpty()) return;

		DirectX::SimpleMath::Vector3 bonePosA = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 bonePosB = DirectX::SimpleMath::Vector3::Zero;
		const int boneIdxA = m_database->GetFeatureBoneAIndex();
		const int boneIdxB = m_database->GetFeatureBoneBIndex();
		const int rootIdx = m_database->GetRootBoneIndex();

		if (context.currentPose && !context.currentPose->IsEmpty() && context.boneCount > 0)
		{
			if (boneIdxA >= 0)
			{
				bonePosA = MotionDatabase::ComputeRootRelativeBonePosition(
					*context.currentPose,
					context.parentBoneIndices,
					context.boneCount,
					boneIdxA,
					rootIdx,
					context.actorScale
				);
			}
			if (boneIdxB >= 0)
			{
				bonePosB = MotionDatabase::ComputeRootRelativeBonePosition(
					*context.currentPose,
					context.parentBoneIndices,
					context.boneCount,
					boneIdxB,
					rootIdx,
					context.actorScale
				);
			}

			// Freeze bone velocity estimation during hitstop or zero-dt frames to prevent division by zero.
			if (deltaTime > 1e-5f)
			{
				if (m_hasPrevBoneSample)
				{
					const float invDt = 1.0f / std::max(deltaTime, 1.0f / 240.0f);
					const DirectX::SimpleMath::Vector3 instVelA = (bonePosA - m_prevBonePosA) * invDt;
					const DirectX::SimpleMath::Vector3 instVelB = (bonePosB - m_prevBonePosB) * invDt;
					// Low-pass filter live foot velocities so inertializer snaps never spike pose-search costs.
					const float smoothAlpha = 1.0f - std::exp(-18.0f * deltaTime);
					m_currBoneVelA = DirectX::SimpleMath::Vector3::Lerp(m_currBoneVelA, instVelA, smoothAlpha);
					m_currBoneVelB = DirectX::SimpleMath::Vector3::Lerp(m_currBoneVelB, instVelB, smoothAlpha);
				}
				m_prevBonePosA = bonePosA;
				m_prevBonePosB = bonePosB;
				m_hasPrevBoneSample = true;
			}
		}

		m_searchTimer += std::max(0.0f, deltaTime);
		const float desiredVelDeltaSq = (intent.desiredVelocity - m_lastQueryDesiredVel).LengthSquared();
		const float triggerSq = m_config.velocityChangeTrigger * m_config.velocityChangeTrigger;
		// Only force an early transition near the tail of non-looping clips; looping clips wrap cleanly on their own.
		const float clipTailMargin = (context.currentClipDuration > 0.15f)
			? std::min(0.45f, context.currentClipDuration * 0.35f)
			: 0.0f;
		const bool nearClipEnd = (!context.currentClipLooping &&
			context.currentClipDuration > 0.15f &&
			context.currentAnimTime >= context.currentClipDuration - clipTailMargin);
		// Detect when a non-looping clip has reached its final clamped keyframe so searches can never stall
		const bool atClipEnd = (!context.currentClipLooping &&
			context.currentClipDuration > 0.15f &&
			context.currentAnimTime >= context.currentClipDuration - 0.04f);
		if (context.currentClip != m_lastClipForTailCheck || !nearClipEnd)
		{
			m_nearClipEndSearched = false;
			m_lastClipForTailCheck = context.currentClip;
		}
		const bool triggerTailSearch = nearClipEnd && !m_nearClipEndSearched;
		const bool isStandstillLooping =
			context.currentClipLooping &&
			!nearClipEnd &&
			intent.desiredVelocity.LengthSquared() < 0.01f &&
			intent.currentVelocity.LengthSquared() < 0.01f;
		const float effectiveSearchInterval = isStandstillLooping
			? std::max(m_config.searchInterval, 0.25f)
			: m_config.searchInterval;

		const bool needsSearch =
			!m_lastResult.found ||
			!context.currentClip.IsValid() ||
			triggerTailSearch ||
			atClipEnd ||
			m_searchTimer >= effectiveSearchInterval ||
			intent.requiredTags != m_lastQueryRequiredTags ||
			intent.forbiddenTags != m_lastQueryForbiddenTags ||
			desiredVelDeltaSq >= triggerSq;

		if (!needsSearch) return;

		m_searchTimer = 0.0f;
		if (nearClipEnd)
		{
			m_nearClipEndSearched = true;
		}
		// Capture tag changes before updating cached query tags so standstill early-out still honors tag switches.
		const bool tagsChanged =
			(intent.requiredTags != m_lastQueryRequiredTags) ||
			(intent.forbiddenTags != m_lastQueryForbiddenTags);
		m_lastQueryDesiredVel = intent.desiredVelocity;
		m_lastQueryRequiredTags = intent.requiredTags;
		m_lastQueryForbiddenTags = intent.forbiddenTags;

		float rawQuery[MOTION_FEATURE_DIM] = {};

		// Copy past trajectory samples (-0.30s, -0.15s) into slots (0..3 pos, 35..38 facing).
		for (uint8_t k = 0; k < LocomotionIntent::MAX_PAST_TRAJECTORY_SAMPLES; ++k)
		{
			if (k < intent.pastTrajectoryCount)
			{
				const TrajectorySample& sample = intent.pastTrajectory[k];
				rawQuery[k * 2 + 0] = sample.position.x;
				rawQuery[k * 2 + 1] = sample.position.z;
				rawQuery[35 + k * 2 + 0] = sample.facing.x;
				rawQuery[35 + k * 2 + 1] = sample.facing.z;
			}
			else
			{
				rawQuery[35 + k * 2 + 0] = 0.0f;
				rawQuery[35 + k * 2 + 1] = 1.0f;
			}
		}

		// Copy predicted actor-local future trajectory samples (4..11 pos, 12..19 facing).
		for (uint8_t k = 0; k < LocomotionIntent::MAX_TRAJECTORY_SAMPLES; ++k)
		{
			if (k < intent.trajectoryCount)
			{
				const TrajectorySample& sample = intent.futureTrajectory[k];
				rawQuery[4 + k * 2 + 0] = sample.position.x;
				rawQuery[4 + k * 2 + 1] = sample.position.z;
				rawQuery[12 + k * 2 + 0] = sample.facing.x;
				rawQuery[12 + k * 2 + 1] = sample.facing.z;
			}
			else
			{
				rawQuery[12 + k * 2 + 0] = 0.0f;
				rawQuery[12 + k * 2 + 1] = 1.0f;
			}
		}

		// Project current world velocity into actor-local coordinates (20..22).
		DirectX::SimpleMath::Vector3 fwd(actorForward.x, 0.0f, actorForward.z);
		if (fwd.LengthSquared() > 0.0001f) fwd.Normalize();
		else fwd = DirectX::SimpleMath::Vector3::Forward;

		DirectX::SimpleMath::Vector3 right(actorRight.x, 0.0f, actorRight.z);
		if (right.LengthSquared() > 0.0001f) right.Normalize();
		else right = DirectX::SimpleMath::Vector3::Right;

		// Always query actual live velocity (0 at standstill) so Start clips beat mid-stride loops and stops.
		const DirectX::SimpleMath::Vector3 velSrc = intent.currentVelocity;
		rawQuery[20] = velSrc.Dot(right);
		rawQuery[21] = velSrc.y;
		rawQuery[22] = velSrc.Dot(fwd);

		// Write live root-relative bone positions and velocities (23..34).
		rawQuery[23] = bonePosA.x;
		rawQuery[24] = bonePosA.y;
		rawQuery[25] = bonePosA.z;
		rawQuery[26] = bonePosB.x;
		rawQuery[27] = bonePosB.y;
		rawQuery[28] = bonePosB.z;
		rawQuery[29] = m_currBoneVelA.x;
		rawQuery[30] = m_currBoneVelA.y;
		rawQuery[31] = m_currBoneVelA.z;
		rawQuery[32] = m_currBoneVelB.x;
		rawQuery[33] = m_currBoneVelB.y;
		rawQuery[34] = m_currBoneVelB.z;

		// Exclude dying non-looping clip tails so motion matching always exits cleanly into a live looping clip.
		const float excludeTailTime = nearClipEnd ? std::max(0.0f, context.currentClipDuration - clipTailMargin) : -1.0f;
		// Prefer looping idle clips at true standstill with aligned facing so stop/turn/idle-break clips never twitch or ping-pong.
		const bool atRestVelocity =
			intent.desiredVelocity.LengthSquared() < 0.01f &&
			intent.currentVelocity.LengthSquared() < 0.01f;
		bool facingAligned = true;
		for (uint8_t k = 0; k < intent.trajectoryCount; ++k)
		{
			if (intent.futureTrajectory[k].facing.z < 0.96f)
			{
				facingAligned = false;
				break;
			}
		}
		// Hold a valid looping standstill clip steady once settled with unchanged tags so idle never micro-twitches.
		if (atRestVelocity && facingAligned && context.currentClipLooping &&
			context.currentClip.IsValid() && m_lastResult.found && !nearClipEnd && !tagsChanged)
		{
			return;
		}
		const float nonLoopingPenalty = (atRestVelocity && facingAligned) ? 4.0f : 0.0f;
		const bool ignoreBoneFeatures = (!context.currentPose || context.currentPose->IsEmpty() || context.boneCount == 0);
		// Drop continuing-clip bias when starting from rest, stopping, or changing strafe/move direction so Idle or Walk_Fwd never traps strafe transitions.
		const DirectX::SimpleMath::Vector3 desiredHoriz(intent.desiredVelocity.x, 0.0f, intent.desiredVelocity.z);
		const DirectX::SimpleMath::Vector3 currHoriz(intent.currentVelocity.x, 0.0f, intent.currentVelocity.z);
		const float desiredSpeedSq = desiredHoriz.LengthSquared();
		const float currSpeedSq = currHoriz.LengthSquared();
		bool directionOrStateShift = nearClipEnd || (desiredVelDeltaSq >= triggerSq);
		if (!directionOrStateShift)
		{
			const bool startingFromRest = (desiredSpeedSq > 1.0f && currSpeedSq < 1.0f);
			const bool stoppingToRest = (desiredSpeedSq < 0.25f && currSpeedSq > 1.0f);
			bool dirChanged = false;
			if (desiredSpeedSq > 1.0f && currSpeedSq > 1.0f)
			{
				const float invProd = 1.0f / std::sqrt(desiredSpeedSq * currSpeedSq);
				const float dirDot = (desiredHoriz.x * currHoriz.x + desiredHoriz.z * currHoriz.z) * invProd;
				dirChanged = (dirDot < 0.70f);
			}
			directionOrStateShift = startingFromRest || stoppingToRest || dirChanged;
		}
		const float effectiveContinuingBias = directionOrStateShift ? 0.0f : m_config.continuingPoseCostBias;
		m_database->QueryBestMatch(
			rawQuery,
			intent.requiredTags,
			intent.forbiddenTags,
			context.currentClip,
			context.currentAnimTime,
			effectiveContinuingBias,
			nearClipEnd ? 0.0f : m_config.minSameClipJumpDelta,
			m_lastResult,
			excludeTailTime,
			nonLoopingPenalty,
			ignoreBoneFeatures
		);

		if (!m_lastResult.found) return;

		// Never re-seek inside an already-playing looping clip (prevents stuck mid-stride loops); non-looping clips still guard small jumps.
		if (!nearClipEnd && m_lastResult.clip == context.currentClip)
		{
			if (context.currentClipLooping)
			{
				return;
			}
			const float timeDelta = std::abs(m_lastResult.time - context.currentAnimTime);
			if (timeDelta <= m_config.minSameClipJumpDelta)
			{
				return;
			}
		}

		outCommand.clip = m_lastResult.clip;
		outCommand.blendDuration = m_config.blendDuration;
		outCommand.seekTime = m_lastResult.time;
		outCommand.forceRestart = false;
		outCommand.looping = m_database->GetFrameLooping(m_lastResult.frameIndex);
		outCommand.hasCommand = true;
	}
}
