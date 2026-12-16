#include "pch.h"
#include "AnimatorComponent.h"
#include "SkinnedModelComponent.h"
#include "SocketAttachmentComponent.h"
#include "SocketComponent.h"
#include "StaticModelComponent.h"
#include "TransformComponent.h"
#include "../Animation/DirectionalLocomotionPoseSource.h"
#include "../Animation/MotionMatchingPoseSource.h"
#include "../Common/StringUtils.h"
#include "../Assets/AssetRegistry.h"
#include "../DebugingTools/DebugRenderer.h"
#include "../DebugingTools/EditorUtils.h"
#include "../Entities/Actor.h"
#include "../Entities/ActorManager.h"
#include "../Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "../ImGui/imgui.h"
#include "../ImGui/imgui_stdlib.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>

namespace HEIN
{
	AnimatorComponent::AnimatorComponent(Actor* owner)
		: IComponent(owner)
		, m_poseSource(std::make_unique<DirectionalLocomotionPoseSource>())
	{
		m_sprintTagBit = TagRegistry::Instance().GetOrRegisterBit("Sprint");
		std::random_device rd;
		m_idleVariant.rng.seed(rd());
	}

	SkinnedModelComponent* AnimatorComponent::ResolveTargetModel() const
	{
		if (!m_owner) return nullptr;
		const std::vector<SkinnedModelComponent*> models = m_owner->GetComponents<SkinnedModelComponent>();
		SkinnedModelComponent* fallback = nullptr;
		for (SkinnedModelComponent* candidate : models)
		{
			if (!candidate) continue;
			if (!fallback) fallback = candidate;
			if (candidate->IsVisible()) return candidate;
		}
		return fallback;
	}

	void AnimatorComponent::EnsureModelBound()
	{
		SkinnedModelComponent* targetModel = ResolveTargetModel();
		if (!targetModel || !targetModel->GetModel())
		{
			return;
		}

		const uint32_t currentVersion = targetModel->GetModelVersion();
		if (targetModel != m_boundModel || currentVersion != m_boundModelVersion)
		{
			m_boundModel = targetModel;
			m_boundModelVersion = currentVersion;
			m_boneMasks.clear();
			m_maskNameToSlot.clear();
			++m_maskVersion;
			m_overlayMaskDirty = true;
			m_hasEvaluatedPose = false;
			m_boundPoseSourceAnimVersion = 0;
			m_cachedStanceMaskBoneCount = 0;
			m_cachedStanceRuleBoneCount = 0;
			m_cachedStanceFeatherSpine = false;
			m_cachedStanceRuleFeatherSpine = false;
			m_hasSmoothedStanceMask = false;
#if HEIN_WITH_EDITOR
			m_studio.cachedMaskBoneCount = 0;
			m_studio.cachedFeatherSpine = false;
#endif

			const size_t boneCount = targetModel->GetBoneCount();
			if (boneCount > 0)
			{
				ResizePoseBuffers(boneCount);
			}
			ReloadAllAnimations();
		}
	}

	void AnimatorComponent::NotifyModelChanged()
	{
		m_boundModelVersion = 0;
		EnsureModelBound();
	}

	void AnimatorComponent::ImportLegacyAnimationData(const LegacySkinnedAnimationImport& data)
	{
		if (!data.hasLegacyData) return;

		if (!m_enableRootMotion && data.enableRootMotion)
		{
			m_enableRootMotion = data.enableRootMotion;
		}
		if (!m_rootMotionExtractY && data.rootMotionExtractY)
		{
			m_rootMotionExtractY = data.rootMotionExtractY;
		}
		if (std::abs(m_rootMotionMinSpeed - 0.5f) <= 0.001f)
		{
			m_rootMotionMinSpeed = std::max(0.0f, data.rootMotionMinSpeed);
		}
		if (m_rootBoneName.empty() && !data.rootBoneName.empty())
		{
			m_rootBoneName = data.rootBoneName;
		}
		m_useInertialization = data.useInertialization;
		if (m_baseAnimSetPath.empty() && !data.baseAnimSetPath.empty())
		{
			m_baseAnimSetPath = data.baseAnimSetPath;
		}
		if (m_animPrefix.empty() && !data.animPrefix.empty())
		{
			m_animPrefix = data.animPrefix;
		}
		if (m_translationRetargetMode == DX::TranslationRetargetMode::Animation &&
			data.translationRetargetMode != DX::TranslationRetargetMode::Animation)
		{
			m_translationRetargetMode = data.translationRetargetMode;
		}
		for (const auto& kv : data.animationPaths)
		{
			if (m_animationPaths.find(kv.first) == m_animationPaths.end())
			{
				m_animationPaths[kv.first] = kv.second;
			}
		}
		NotifyModelChanged();
	}

	void AnimatorComponent::SetPoseSourceType(PoseSourceType type)
	{
		if (m_poseSourceType == type && m_poseSource != nullptr) return;
		m_poseSourceType = type;
		if (type == PoseSourceType::MotionMatching)
		{
			SetPoseSource(std::make_unique<MotionMatchingPoseSource>());
		}
		else
		{
			SetPoseSource(std::make_unique<DirectionalLocomotionPoseSource>());
		}
	}

	void AnimatorComponent::SetPoseSource(std::unique_ptr<IPoseSource> source)
	{
		m_poseSource = std::move(source);
		m_boundPoseSourceAnimVersion = 0;
	}

	DirectionalLocomotionPoseSource* AnimatorComponent::GetDirectionalPoseSource() const noexcept
	{
		return dynamic_cast<DirectionalLocomotionPoseSource*>(m_poseSource.get());
	}

	MotionMatchingPoseSource* AnimatorComponent::GetMotionMatchingPoseSource() const noexcept
	{
		return dynamic_cast<MotionMatchingPoseSource*>(m_poseSource.get());
	}

	bool AnimatorComponent::HasRootMotionLocomotion() const noexcept
	{
		const auto* motionMatching = GetMotionMatchingPoseSource();
		return motionMatching != nullptr && motionMatching->HasRootMotionClips();
	}

	size_t AnimatorComponent::GetBoneCount() const
	{
		const SkinnedModelComponent* model = ResolveTargetModel();
		return model ? model->GetBoneCount() : 0;
	}

	int AnimatorComponent::GetRootBoneIndex() const
	{
		const SkinnedModelComponent* model = ResolveTargetModel();
		const DirectX::Model* rawModel = model ? model->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty()) return -1;

		if (!m_rootBoneName.empty())
		{
			for (size_t i = 0; i < rawModel->bones.size(); ++i)
			{
				if (_wcsicmp(rawModel->bones[i].name.c_str(), m_rootBoneName.c_str()) == 0)
				{
					return static_cast<int>(i);
				}
			}
			for (size_t i = 0; i < rawModel->bones.size(); ++i)
			{
				if (rawModel->bones[i].name.find(m_rootBoneName) != std::wstring::npos)
				{
					return static_cast<int>(i);
				}
			}
		}

		const wchar_t* commonNames[] =
		{
			L"root",
			L"mixamorig:Hips",
			L"Hips",
			L"pelvis",
			L"Bip01"
		};
		// Match exact bone names first so helper bones like ik_foot_root never shadow Unreal's root bone.
		for (const wchar_t* name : commonNames)
		{
			for (size_t i = 0; i < rawModel->bones.size(); ++i)
			{
				if (_wcsicmp(rawModel->bones[i].name.c_str(), name) == 0)
				{
					return static_cast<int>(i);
				}
			}
		}
		for (const wchar_t* name : commonNames)
		{
			for (size_t i = 0; i < rawModel->bones.size(); ++i)
			{
				if (rawModel->bones[i].name.find(name) != std::wstring::npos)
				{
					return static_cast<int>(i);
				}
			}
		}

		for (size_t i = 0; i < rawModel->bones.size(); ++i)
		{
			if (rawModel->bones[i].parentIndex == DirectX::ModelBone::c_Invalid)
			{
				return static_cast<int>(i);
			}
		}
		return 0;
	}

	int AnimatorComponent::GetBoneIndexConst(const std::wstring& boneName) const
	{
		const SkinnedModelComponent* model = ResolveTargetModel();
		return model ? model->GetBoneIndexConst(boneName) : -1;
	}

	const std::vector<int>& AnimatorComponent::GetParentBoneIndices() const
	{
		static const std::vector<int> kEmptyParents;
		const SkinnedModelComponent* model = ResolveTargetModel();
		return model ? model->GetParentBoneIndices() : kEmptyParents;
	}

	const SkeletonProfile& AnimatorComponent::GetSkeletonProfile() const
	{
		static const SkeletonProfile kDefaultProfile;
		const SkinnedModelComponent* model = ResolveTargetModel();
		return model ? model->GetSkeletonProfile() : kDefaultProfile;
	}

	std::string AnimatorComponent::GetBoneName(int index) const
	{
		const SkinnedModelComponent* model = ResolveTargetModel();
		return model ? model->GetBoneName(index) : "Unknown";
	}

	void AnimatorComponent::PredictFutureTrajectory(
		const DirectX::SimpleMath::Vector3& actorForward,
		const DirectX::SimpleMath::Vector3& actorRight
	)
	{
		static constexpr float kSampleTimes[LocomotionIntent::MAX_TRAJECTORY_SAMPLES] = { 0.15f, 0.30f, 0.45f, 0.60f };

		const DirectX::SimpleMath::Vector3 v0(m_intent.currentVelocity.x, 0.0f, m_intent.currentVelocity.z);
		const DirectX::SimpleMath::Vector3 vd(m_intent.desiredVelocity.x, 0.0f, m_intent.desiredVelocity.z);
		const DirectX::SimpleMath::Vector3 dv = v0 - vd;
		const float w = std::max(0.5f, m_trajectoryResponsiveness);

		DirectX::SimpleMath::Vector3 facingWorld(m_intent.desiredFacing.x, 0.0f, m_intent.desiredFacing.z);
		if (facingWorld.LengthSquared() > 0.0001f)
		{
			facingWorld.Normalize();
		}
		else
		{
			facingWorld = actorForward;
		}
		const DirectX::SimpleMath::Vector3 localFacing(
			facingWorld.Dot(actorRight),
			0.0f,
			facingWorld.Dot(actorForward)
		);
		const float targetYaw = std::atan2(localFacing.x, localFacing.z);

		m_intent.trajectoryCount = LocomotionIntent::MAX_TRAJECTORY_SAMPLES;
		for (uint8_t i = 0; i < LocomotionIntent::MAX_TRAJECTORY_SAMPLES; ++i)
		{
			const float t = kSampleTimes[i];
			const float wt = w * t;
			const float ewt = std::exp(-wt);
			// Analytical integral of critically-damped velocity ramp so starting from rest matches real mocap acceleration.
			const float smoothLag = (2.0f - (2.0f + wt) * ewt) / w;
			const DirectX::SimpleMath::Vector3 worldDisp = vd * t + dv * smoothLag;
			m_intent.futureTrajectory[i].timeOffset = t;
			m_intent.futureTrajectory[i].position = DirectX::SimpleMath::Vector3(
				worldDisp.Dot(actorRight),
				0.0f,
				worldDisp.Dot(actorForward)
			);
			const float yawAtT = targetYaw * (1.0f - ewt);
			m_intent.futureTrajectory[i].facing = DirectX::SimpleMath::Vector3(std::sin(yawAtT), 0.0f, std::cos(yawAtT));
		}
	}

	void AnimatorComponent::RecordAndBuildPastTrajectory(
		float deltaTime,
		const DirectX::SimpleMath::Vector3& actorPos,
		const DirectX::SimpleMath::Vector3& actorForward,
		const DirectX::SimpleMath::Vector3& actorRight
	)
	{
		m_trajectoryHistoryClock += std::max(0.0f, deltaTime);
		bool shouldRecord = (m_trajectoryHistoryCount == 0);
		if (!shouldRecord)
		{
			const size_t newestIdx = (m_trajectoryHistoryHead + TRAJECTORY_HISTORY_CAPACITY - 1) % TRAJECTORY_HISTORY_CAPACITY;
			if ((m_trajectoryHistoryClock - m_trajectoryHistory[newestIdx].time) >= 0.03f)
			{
				shouldRecord = true;
			}
		}
		if (shouldRecord)
		{
			m_trajectoryHistory[m_trajectoryHistoryHead].time = m_trajectoryHistoryClock;
			m_trajectoryHistory[m_trajectoryHistoryHead].position = actorPos;
			m_trajectoryHistory[m_trajectoryHistoryHead].forward = actorForward;
			m_trajectoryHistoryHead = (m_trajectoryHistoryHead + 1) % TRAJECTORY_HISTORY_CAPACITY;
			if (m_trajectoryHistoryCount < TRAJECTORY_HISTORY_CAPACITY)
			{
				++m_trajectoryHistoryCount;
			}
		}

		if (!m_autoPredictTrajectory || m_intent.pastTrajectoryCount != 0 || m_trajectoryHistoryCount == 0)
		{
			return;
		}

		static constexpr float kPastOffsets[LocomotionIntent::MAX_PAST_TRAJECTORY_SAMPLES] = { -0.30f, -0.15f };
		auto GetSampleFromNewest = [&](size_t stepsBack) -> const TrajectoryHistorySample&
		{
			const size_t idx = (m_trajectoryHistoryHead + TRAJECTORY_HISTORY_CAPACITY - 1 - stepsBack) % TRAJECTORY_HISTORY_CAPACITY;
			return m_trajectoryHistory[idx];
		};

		const TrajectoryHistorySample& oldest = GetSampleFromNewest(m_trajectoryHistoryCount - 1);
		const TrajectoryHistorySample& newest = GetSampleFromNewest(0);
		m_intent.pastTrajectoryCount = LocomotionIntent::MAX_PAST_TRAJECTORY_SAMPLES;

		for (uint8_t k = 0; k < LocomotionIntent::MAX_PAST_TRAJECTORY_SAMPLES; ++k)
		{
			const float targetTime = m_trajectoryHistoryClock + kPastOffsets[k];
			DirectX::SimpleMath::Vector3 worldPos = newest.position;
			DirectX::SimpleMath::Vector3 worldFwd = newest.forward;

			if (targetTime <= oldest.time)
			{
				worldPos = oldest.position;
				worldFwd = oldest.forward;
			}
			else if (targetTime < newest.time)
			{
				for (size_t sb = 0; sb + 1 < m_trajectoryHistoryCount; ++sb)
				{
					const TrajectoryHistorySample& sNew = GetSampleFromNewest(sb);
					const TrajectoryHistorySample& sOld = GetSampleFromNewest(sb + 1);
					if (targetTime >= sOld.time && targetTime <= sNew.time)
					{
						const float span = std::max(1e-5f, sNew.time - sOld.time);
						const float alpha = std::clamp((targetTime - sOld.time) / span, 0.0f, 1.0f);
						worldPos = DirectX::SimpleMath::Vector3::Lerp(sOld.position, sNew.position, alpha);
						worldFwd = DirectX::SimpleMath::Vector3::Lerp(sOld.forward, sNew.forward, alpha);
						worldFwd.y = 0.0f;
						if (worldFwd.LengthSquared() > 0.0001f) worldFwd.Normalize();
						else worldFwd = actorForward;
						break;
					}
				}
			}

			const DirectX::SimpleMath::Vector3 relPos = worldPos - actorPos;
			m_intent.pastTrajectory[k].timeOffset = kPastOffsets[k];
			m_intent.pastTrajectory[k].position = DirectX::SimpleMath::Vector3(
				relPos.Dot(actorRight),
				0.0f,
				relPos.Dot(actorForward)
			);
			m_intent.pastTrajectory[k].facing = DirectX::SimpleMath::Vector3(
				worldFwd.Dot(actorRight),
				0.0f,
				worldFwd.Dot(actorForward)
			);
		}
	}

	void AnimatorComponent::DrivePoseSource(float deltaTime)
	{
		const SkinnedModelComponent* model = ResolveTargetModel();
		if (!model || !model->IsVisible() || !m_locomotionDriven || !m_poseSource)
		{
			return;
		}

		// Yield pose-source control to standstill idle variants only while truly stationary and free of upper-body overlays.
		// Any movement input or overlay automatically resumes locomotion on the exact same frame with zero latency.
		if (m_poseSourcePaused)
		{
			const bool hasMovement =
				(m_intent.desiredVelocity.LengthSquared() >= 0.04f) ||
				(m_intent.currentVelocity.LengthSquared() >= 0.04f);
			if (!hasMovement && !m_overlayActive)
			{
				return;
			}
			m_poseSourcePaused = false;
		}

		auto* directional = GetDirectionalPoseSource();
		auto* motionMatching = GetMotionMatchingPoseSource();
		const bool sourceDirty =
			(directional && directional->IsConfigDirty()) ||
			(motionMatching && motionMatching->IsConfigDirty());
		if (m_animSetVersion != m_boundPoseSourceAnimVersion || sourceDirty)
		{
			m_poseSource->OnAnimSetChanged(*this);
			m_boundPoseSourceAnimVersion = m_animSetVersion;
		}

		DirectX::SimpleMath::Vector3 actorPos = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 actorForward = DirectX::SimpleMath::Vector3::Forward;
		DirectX::SimpleMath::Vector3 actorRight = DirectX::SimpleMath::Vector3::Right;
		DirectX::SimpleMath::Vector3 actorScale = DirectX::SimpleMath::Vector3::One;
		if (m_owner)
		{
			if (auto* tr = m_owner->GetComponent<TransformComponent>())
			{
				actorPos = tr->GetPosition();
				actorScale = tr->GetScale();

				actorForward = tr->GetForward();
				actorForward.y = 0.0f;
				if (actorForward.LengthSquared() > 0.0001f) actorForward.Normalize();
				else actorForward = DirectX::SimpleMath::Vector3::Forward;

				actorRight = tr->GetRight();
				actorRight.y = 0.0f;
				if (actorRight.LengthSquared() > 0.0001f) actorRight.Normalize();
				else actorRight = DirectX::SimpleMath::Vector3::Right;
			}
		}

		RecordAndBuildPastTrajectory(deltaTime, actorPos, actorForward, actorRight);
		if (m_autoPredictTrajectory && m_intent.trajectoryCount == 0)
		{
			PredictFutureTrajectory(actorForward, actorRight);
		}

		PoseQueryContext context;
		context.boneCount = model->GetBoneCount();
		if (m_hasEvaluatedPose)
		{
			context.currentPose = &m_finalPose;
		}
		const std::vector<int>& parentVec = model->GetParentBoneIndices();
		context.parentBoneIndices = (parentVec.size() == context.boneCount) ? parentVec.data() : nullptr;
		context.currentClip = GetCurrentClipHandle();
		context.currentAnimTime = GetCurrentAnimationTime();
		context.currentClipDuration = GetCurrentAnimationDuration();
		context.currentClipLooping = IsCurrentAnimationLooping();
		// Wrap looping playback time into [0, duration) so pose-search checks match loop seam phase.
		if (context.currentClipLooping && context.currentClipDuration > 0.0001f)
		{
			context.currentAnimTime = std::fmod(context.currentAnimTime, context.currentClipDuration);
			if (context.currentAnimTime < 0.0f)
			{
				context.currentAnimTime += context.currentClipDuration;
			}
		}
		context.actorScale = actorScale;

		PoseSourceCommand cmd;
		m_poseSource->Evaluate(deltaTime, m_intent, actorForward, actorRight, context, cmd);
		if (cmd.hasCommand)
		{
			if (cmd.blendDuration <= 0.0f)
			{
				cmd.blendDuration = m_defaultBlendDuration;
			}
			ApplyPoseSourceCommand(cmd);
		}
	}

	void AnimatorComponent::DriveLocomotionImmediate(float deltaTime)
	{
		EnsureModelBound();
		DrivePoseSource(deltaTime);
	}

	const StanceClipRule* AnimatorComponent::FindMatchingStanceRule(
		const StancePoseProfile& profile,
		const std::string& activeClipName
	) const
	{
		if (profile.clipRules.empty()) return nullptr;
		const std::string clipLow = ToLowerStanceAscii(activeClipName);
		const MotionMatchingPoseSource* mm = GetMotionMatchingPoseSource();
		const MotionClipEntry* matchingEntry = nullptr;
		if (mm && !clipLow.empty())
		{
			for (const MotionClipEntry& entry : mm->GetConfig().clipEntries)
			{
				if (ToLowerStanceAscii(entry.clipName) == clipLow)
				{
					matchingEntry = &entry;
					break;
				}
			}
		}

		for (const StanceClipRule& rule : profile.clipRules)
		{
			if (rule.matchTagOrToken.empty()) continue;
			const std::string tokenLow = ToLowerStanceAscii(rule.matchTagOrToken);

			const uint8_t tagBit = TagRegistry::Instance().TryGetBit(rule.matchTagOrToken);
			if (tagBit != TagBitset::INVALID_BIT && m_intent.requiredTags.HasBit(tagBit))
			{
				return &rule;
			}
			if (matchingEntry)
			{
				for (const std::string& entryTag : matchingEntry->tags)
				{
					if (ToLowerStanceAscii(entryTag) == tokenLow)
					{
						return &rule;
					}
				}
			}
			if (!clipLow.empty() && clipLow.find(tokenLow) != std::string::npos)
			{
				return &rule;
			}
		}
		return nullptr;
	}

	void AnimatorComponent::UpdateStanceLayer(float deltaTime, bool snapImmediate)
	{
		const StancePoseProfile* prof = m_activeStanceProfileId.empty()
			? nullptr
			: FindStanceProfile(m_activeStanceProfileId);
		// Yield stance layer during non-locomotion actions unless the profile opts in (e.g. armed carry while jumping).
		const bool keepStanceForAction = m_keepStanceInAction && prof && prof->applyDuringJump;
		const bool combatOverlayOrAction = (m_stancePreviewMode == StancePreviewMode::Auto) &&
			((!m_locomotionDriven && !keepStanceForAction) || m_overlayActive || m_overlayWeight > 0.001f);
		if (!prof || m_stanceSuppressed || combatOverlayOrAction)
		{
			ClearPoseLayer("WeaponStance", snapImmediate ? 0.0f : ((m_stanceSuppressed || combatOverlayOrAction) ? 0.10f : 0.16f));
			return;
		}

		// Compute Idle -> Walk -> Run blend factors from editor preview override or live LocomotionIntent.
		float targetWalk = 0.0f;
		float targetRun = 0.0f;
		if (m_stancePreviewMode == StancePreviewMode::Walk)
		{
			targetWalk = 1.0f;
		}
		else if (m_stancePreviewMode == StancePreviewMode::Run)
		{
			targetWalk = 1.0f;
			targetRun = 1.0f;
		}
		else if (m_stancePreviewMode == StancePreviewMode::Auto && keepStanceForAction)
		{
			// Hold the feathered Run carry pose (or Idle fallback) while airborne so weapons stay clear of jump arms.
			const bool hasRunCarry = !prof->run.clipName.empty() && prof->run.weight > 0.001f;
			targetWalk = hasRunCarry ? 1.0f : 0.0f;
			targetRun = hasRunCarry ? 1.0f : 0.0f;
		}
		else if (m_stancePreviewMode == StancePreviewMode::Auto && m_intent.isGrounded)
		{
			const float desiredHorizSq =
				m_intent.desiredVelocity.x * m_intent.desiredVelocity.x +
				m_intent.desiredVelocity.z * m_intent.desiredVelocity.z;
			const bool hasMoveIntent = desiredHorizSq > 0.01f;
			const float horizSpeed = std::sqrt(
				m_intent.currentVelocity.x * m_intent.currentVelocity.x +
				m_intent.currentVelocity.z * m_intent.currentVelocity.z
			);
			const float walkRef = std::max(0.5f, prof->walkRefSpeed);
			const float runThresh = std::max(walkRef + 1.0f, prof->runSpeedThreshold);
			const bool activeSprint = (m_sprintTagBit != TagBitset::INVALID_BIT) &&
				m_intent.requiredTags.HasBit(m_sprintTagBit) &&
				hasMoveIntent;

			targetWalk = (hasMoveIntent || horizSpeed > 1.0f) ? std::clamp(horizSpeed / walkRef, 0.0f, 1.0f) : 0.0f;
			// Leave a walk deadzone above walkRef so steady walking never creeps into the run band.
			const float runStart = walkRef + (runThresh - walkRef) * 0.45f;
			targetRun = activeSprint
				? 1.0f
				: (hasMoveIntent ? std::clamp((horizSpeed - runStart) / std::max(0.5f, runThresh - runStart), 0.0f, 1.0f) : 0.0f);
		}

		if (snapImmediate || deltaTime <= 0.0f || m_stancePreviewMode != StancePreviewMode::Auto)
		{
			m_smoothedWalkAlpha = targetWalk;
			m_smoothedRunAlpha = targetRun;
			m_stanceBand = (m_smoothedRunAlpha >= 0.5f) ? 2 : ((m_smoothedWalkAlpha >= 0.5f) ? 1 : 0);
		}
		else
		{
			const float smoothAlpha = 1.0f - std::exp(-10.0f * deltaTime);
			m_smoothedWalkAlpha += (targetWalk - m_smoothedWalkAlpha) * smoothAlpha;
			m_smoothedRunAlpha += (targetRun - m_smoothedRunAlpha) * smoothAlpha;
			// Schmitt-trigger hysteresis prevents rapid Idle <-> Walk <-> Run chatter near speed boundaries.
			if (m_stanceBand == 2)
			{
				if (m_smoothedRunAlpha < 0.40f)
				{
					m_stanceBand = (m_smoothedWalkAlpha >= 0.40f) ? 1 : 0;
				}
			}
			else if (m_stanceBand == 1)
			{
				if (m_smoothedRunAlpha >= 0.60f)
				{
					m_stanceBand = 2;
				}
				else if (m_smoothedWalkAlpha < 0.35f)
				{
					m_stanceBand = 0;
				}
			}
			else
			{
				if (m_smoothedRunAlpha >= 0.60f)
				{
					m_stanceBand = 2;
				}
				else if (m_smoothedWalkAlpha >= 0.55f)
				{
					m_stanceBand = 1;
				}
			}
		}

		// Select active clip, weight, and interpolated bone angle tweaks for current speed band.
		const std::string& idleClip = prof->idle.clipName;
		const std::string& walkClip = (!prof->walk.clipName.empty() && HasAnimation(prof->walk.clipName))
			? prof->walk.clipName
			: ((prof->walk.weight > 0.001f) ? idleClip : prof->walk.clipName);
		const std::string& runFallback = !walkClip.empty() ? walkClip : idleClip;
		const std::string& runClip = (!prof->run.clipName.empty() && HasAnimation(prof->run.clipName))
			? prof->run.clipName
			: ((prof->run.weight > 0.001f) ? runFallback : prof->run.clipName);
		const std::string& selectedClip = (m_stanceBand == 2)
			? runClip
			: ((m_stanceBand == 1) ? walkClip : idleClip);

		const StanceClipRule* matchedRule = FindMatchingStanceRule(*prof, GetCurrentAnimationName());

		const float idleToWalkW = prof->idle.weight + (prof->walk.weight - prof->idle.weight) * m_smoothedWalkAlpha;
		float desiredWeight = idleToWalkW + (prof->run.weight - idleToWalkW) * m_smoothedRunAlpha;
		if (matchedRule && matchedRule->overrideWeight)
		{
			desiredWeight = std::clamp(matchedRule->weight, 0.0f, 1.0f);
		}

		if (selectedClip.empty() || !HasAnimation(selectedClip) || desiredWeight <= 0.001f)
		{
			ClearPoseLayer("WeaponStance", snapImmediate ? 0.0f : 0.18f);
			return;
		}

		const HumanoidBone idleBone = ResolveEffectiveSplitBone(*prof, 0);
		const HumanoidBone walkBone = ResolveEffectiveSplitBone(*prof, 1);
		const HumanoidBone runBone = ResolveEffectiveSplitBone(*prof, 2);

		// Smoothly crossfade mesh-space lock across Idle -> Walk -> Run speeds and clip exception rules.
		const float idleMs = prof->idle.meshSpaceBlend ? 1.0f : 0.0f;
		const float walkMs = prof->walk.meshSpaceBlend ? 1.0f : 0.0f;
		const float runMs = prof->run.meshSpaceBlend ? 1.0f : 0.0f;
		const float idleToWalkMs = idleMs + (walkMs - idleMs) * m_smoothedWalkAlpha;
		float targetMeshSpaceWeight = idleToWalkMs + (runMs - idleToWalkMs) * m_smoothedRunAlpha;
		if (matchedRule && matchedRule->overrideMeshSpace)
		{
			targetMeshSpaceWeight = matchedRule->meshSpaceBlend ? 1.0f : 0.0f;
		}

		if (snapImmediate || deltaTime <= 0.0f)
		{
			m_smoothedMeshSpaceWeight = targetMeshSpaceWeight;
		}
		else
		{
			const float msAlpha = 1.0f - std::exp(-12.0f * deltaTime);
			m_smoothedMeshSpaceWeight += (targetMeshSpaceWeight - m_smoothedMeshSpaceWeight) * msAlpha;
		}

		const StancePoseState& activeState = (m_stanceBand == 2)
			? prof->run
			: ((m_stanceBand == 1) ? prof->walk : prof->idle);
		const bool activeFreeze = (matchedRule && matchedRule->overrideFreeze)
			? matchedRule->freezeClip
			: activeState.freezeClip;

		const auto& idleOffsets = prof->idle.boneOffsets;
		const auto& walkOffsets = prof->walk.boneOffsets.empty() ? idleOffsets : prof->walk.boneOffsets;
		const auto& runOffsets = prof->run.boneOffsets.empty() ? walkOffsets : prof->run.boneOffsets;
		const std::vector<BoneRotationOffset> idleWalkOffsets = BlendBoneOffsetLists(idleOffsets, walkOffsets, m_smoothedWalkAlpha);
		const std::vector<BoneRotationOffset> finalOffsets = BlendBoneOffsetLists(idleWalkOffsets, runOffsets, m_smoothedRunAlpha);

		SetPoseLayer(
			"WeaponStance",
			selectedClip,
			desiredWeight,
			snapImmediate ? 0.0f : 0.18f,
			true,
			idleBone,
			10,
			prof->isAdditive,
			false
		);
		SetPoseLayerBlendOptions(
			"WeaponStance",
			m_smoothedMeshSpaceWeight,
			activeFreeze,
			static_cast<double>(activeState.referenceTime),
			prof->meshSpaceMaxTwistDeg,
			prof->featherSpine && prof->stabilizeHeadInMeshSpace
		);
		SetPoseLayerBoneOffsets("WeaponStance", finalOffsets);

		const bool ruleHasSplit = (matchedRule && matchedRule->overrideSplitBone);
		const bool singleStaticSplit = (idleBone == walkBone && walkBone == runBone && !ruleHasSplit);
		const bool canUseUnfeatheredSubtree = singleStaticSplit && !prof->featherSpine;
		if (canUseUnfeatheredSubtree && (snapImmediate || !m_hasSmoothedStanceMask))
		{
			ClearPoseLayerCustomMask("WeaponStance");
			m_hasSmoothedStanceMask = false;
		}
		else
		{
			const size_t boneCount = GetBoneCount();
			if (boneCount > 0)
			{
				if (m_cachedStanceMaskBoneCount != boneCount ||
					m_cachedStanceIdleBone != idleBone ||
					m_cachedStanceWalkBone != walkBone ||
					m_cachedStanceRunBone != runBone ||
					m_cachedStanceFeatherSpine != prof->featherSpine)
				{
					BuildStanceMaskAsset(idleBone, prof->featherSpine, "WeaponStance_IdleMask", m_stanceIdleMask);
					BuildStanceMaskAsset(walkBone, prof->featherSpine, "WeaponStance_WalkMask", m_stanceWalkMask);
					BuildStanceMaskAsset(runBone, prof->featherSpine, "WeaponStance_RunMask", m_stanceRunMask);
					m_cachedStanceIdleBone = idleBone;
					m_cachedStanceWalkBone = walkBone;
					m_cachedStanceRunBone = runBone;
					m_cachedStanceMaskBoneCount = boneCount;
					m_cachedStanceFeatherSpine = prof->featherSpine;
				}
				if (ruleHasSplit &&
					(m_cachedStanceRuleBoneCount != boneCount ||
					m_cachedStanceRuleBone != matchedRule->splitBone ||
					m_cachedStanceRuleFeatherSpine != prof->featherSpine))
				{
					BuildStanceMaskAsset(matchedRule->splitBone, prof->featherSpine, "WeaponStance_RuleMask", m_stanceRuleMask);
					m_cachedStanceRuleBone = matchedRule->splitBone;
					m_cachedStanceRuleBoneCount = boneCount;
					m_cachedStanceRuleFeatherSpine = prof->featherSpine;
				}

				if (m_stanceIdleMask.boneWeights.size() == boneCount &&
					m_stanceWalkMask.boneWeights.size() == boneCount &&
					m_stanceRunMask.boneWeights.size() == boneCount &&
					(!ruleHasSplit || m_stanceRuleMask.boneWeights.size() == boneCount))
				{
					m_stanceBlendedMask.name = "WeaponStance_BlendedMask";
					if (m_stanceBlendedMask.boneWeights.size() != boneCount)
					{
						m_stanceBlendedMask.boneWeights.assign(boneCount, 0.0f);
						m_hasSmoothedStanceMask = false;
					}

					const bool snapMask = snapImmediate || !m_hasSmoothedStanceMask || deltaTime <= 0.0f;
					const float maskAlpha = snapMask ? 1.0f : (1.0f - std::exp(-12.0f * deltaTime));
					float maxMaskDiff = 0.0f;

					for (size_t bi = 0; bi < boneCount; ++bi)
					{
						float targetW = m_stanceIdleMask.boneWeights[bi];
						if (ruleHasSplit)
						{
							targetW = m_stanceRuleMask.boneWeights[bi];
						}
						else if (!singleStaticSplit)
						{
							const float iw = m_stanceIdleMask.boneWeights[bi];
							const float ww = m_stanceWalkMask.boneWeights[bi];
							const float rw = m_stanceRunMask.boneWeights[bi];
							const float iToW = iw + (ww - iw) * m_smoothedWalkAlpha;
							targetW = iToW + (rw - iToW) * m_smoothedRunAlpha;
						}

						if (snapMask)
						{
							m_stanceBlendedMask.boneWeights[bi] = targetW;
						}
						else
						{
							m_stanceBlendedMask.boneWeights[bi] += (targetW - m_stanceBlendedMask.boneWeights[bi]) * maskAlpha;
							maxMaskDiff = std::max(maxMaskDiff, std::abs(targetW - m_stanceBlendedMask.boneWeights[bi]));
						}
					}

					if (canUseUnfeatheredSubtree && maxMaskDiff <= 0.005f)
					{
						ClearPoseLayerCustomMask("WeaponStance");
						m_hasSmoothedStanceMask = false;
					}
					else
					{
						m_hasSmoothedStanceMask = true;
						SetPoseLayerCustomMask("WeaponStance", m_stanceBlendedMask);
					}
				}
			}
		}
	}

	void AnimatorComponent::EvaluateAnimation(float deltaTime)
	{
		if (deltaTime > 0.0f)
		{
			UpdateIdleVariant(deltaTime);
		}
		EvaluateAnimationInternal(deltaTime, false);
	}

	void AnimatorComponent::EvaluateImmediate()
	{
		EvaluateAnimationInternal(0.0f, true);
	}

	void AnimatorComponent::EvaluateAnimationInternal(float deltaTime, bool snapStance)
	{
		EnsureModelBound();
		SkinnedModelComponent* targetModel = ResolveTargetModel();
		DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!targetModel || !rawModel)
		{
			m_hasActiveRootMotion = false;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
			return;
		}

		const size_t boneCount = rawModel->bones.size();
		if (boneCount == 0) return;

		// Update stance profile layer weights/offsets before sampling pose layers so same-frame changes apply immediately.
		UpdateStanceLayer(deltaTime, snapStance);

		// Evaluate active locomotion IPoseSource before clip sampling so zero 1-frame lag occurs.
		if (targetModel->IsVisible())
		{
			DrivePoseSource(deltaTime);
		}

		const int rootIdx = m_enableRootMotion ? GetRootBoneIndex() : -1;
		m_isLockingRootXZ = false;
		if (!m_enableRootMotion || rootIdx < 0 || m_currentAnimation == nullptr)
		{
			m_hasActiveRootMotion = false;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
		}

		const bool hasOverlay = (m_overlayActive || m_overlayWeight > 0.001f) && m_overlayAnimation != nullptr;
		const bool hasAdditive = m_additiveAnimation != nullptr && m_additiveWeight > 0.0001f;
		const bool hasPoseLayers = !m_poseLayers.empty();
		if (m_currentAnimation == nullptr && !m_isBlending && !hasOverlay && !hasAdditive && !hasPoseLayers)
		{
			return;
		}

		if (m_basePose.BoneCount() != boneCount)
		{
			ResizePoseBuffers(boneCount);
		}

		if (m_isBlending)
		{
			if (m_useInertialization || (!m_blendFromSnapshot && m_currentAnimation == m_targetAnimation) || m_targetAnimation == nullptr)
			{
				m_isBlending = false;
				m_blendFromSnapshot = false;
				m_targetAnimation = nullptr;
			}
		}

		if (!m_useInertialization && m_isBlending && m_currentAnimation != nullptr && m_targetAnimation != nullptr)
		{
			m_blendTimer += deltaTime;
			const float rawFactor = (m_blendDuration > 0.0001f) ? std::clamp(m_blendTimer / m_blendDuration, 0.0f, 1.0f) : 1.0f;
			const float blendFactor = rawFactor * rawFactor * (3.0f - 2.0f * rawFactor);

			if (rawFactor >= 1.0f)
			{
				m_currentAnimation = m_targetAnimation;
				m_targetAnimation = nullptr;
				m_isBlending = false;
				m_blendFromSnapshot = false;

				m_prevAnimTime = m_targetPrevAnimTime;
				m_initialRootTranslation = m_targetInitialRootTranslation;
				m_hasPrevRootTranslation = m_targetHasPrevRootTranslation;
				m_targetHasPrevRootTranslation = false;

				m_currentAnimation->Update(deltaTime);
				m_currentAnimation->SampleLocalTRS(*rawModel, boneCount, m_basePose.localBones.data());

				const bool extractCurrent = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_currentAnimation);
				if (extractCurrent)
				{
					const DirectX::SimpleMath::Vector3 localDelta = ExtractClipRootMotionDelta(
						m_currentAnimation,
						rootIdx,
						m_prevAnimTime,
						m_hasPrevRootTranslation
					);
					LockRootBoneTRS(m_basePose, rootIdx, m_currentAnimation);
					ApplyRootMotionDeltaToWorld(localDelta, deltaTime);
					m_isLockingRootXZ = true;
				}
				else if (m_enableRootMotion && rootIdx >= 0)
				{
					m_hasPrevRootTranslation = false;
					m_rootBoneLocalDeltaY = 0.0f;
					if (m_currentAnimation && m_currentAnimation->HasSeparateGroundRoot())
					{
						LockRootBoneTRS(m_basePose, rootIdx, m_currentAnimation);
					}
					ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
				}
				m_finalPose.localBones = m_basePose.localBones;
			}
			else
			{
				if (m_blendFromSnapshot)
				{
					m_targetAnimation->Update(deltaTime);
					m_targetAnimation->SampleLocalTRS(*rawModel, boneCount, m_targetPose.localBones.data());

					const bool extractTarget = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_targetAnimation);
					if (extractTarget)
					{
						const DirectX::SimpleMath::Vector3 deltaB = ExtractClipRootMotionDelta(
							m_targetAnimation,
							rootIdx,
							m_targetPrevAnimTime,
							m_targetHasPrevRootTranslation
						);
						LockRootBoneTRS(m_targetPose, rootIdx, m_targetAnimation);
						ApplyRootMotionDeltaToWorld(deltaB, deltaTime);
						m_isLockingRootXZ = true;
					}
					else if (m_enableRootMotion && rootIdx >= 0)
					{
						m_targetHasPrevRootTranslation = false;
						m_rootBoneLocalDeltaY = 0.0f;
						if (m_targetAnimation && m_targetAnimation->HasSeparateGroundRoot())
						{
							LockRootBoneTRS(m_targetPose, rootIdx, m_targetAnimation);
						}
						ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
					}
					PoseBlender::BlendPose(m_snapshotPose, m_targetPose, blendFactor, m_finalPose);
				}
				else
				{
					m_currentAnimation->Update(deltaTime);
					m_targetAnimation->Update(deltaTime);
					m_currentAnimation->SampleLocalTRS(*rawModel, boneCount, m_basePose.localBones.data());
					m_targetAnimation->SampleLocalTRS(*rawModel, boneCount, m_targetPose.localBones.data());

					const bool extractA = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_currentAnimation);
					const bool extractB = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_targetAnimation);
					if (extractA || extractB)
					{
						DirectX::SimpleMath::Vector3 deltaA = DirectX::SimpleMath::Vector3::Zero;
						if (extractA)
						{
							deltaA = ExtractClipRootMotionDelta(
								m_currentAnimation,
								rootIdx,
								m_prevAnimTime,
								m_hasPrevRootTranslation
							);
							LockRootBoneTRS(m_basePose, rootIdx, m_currentAnimation);
						}
						else if (m_enableRootMotion && rootIdx >= 0)
						{
							m_hasPrevRootTranslation = false;
							if (m_currentAnimation && m_currentAnimation->HasSeparateGroundRoot())
							{
								LockRootBoneTRS(m_basePose, rootIdx, m_currentAnimation);
							}
						}

						DirectX::SimpleMath::Vector3 deltaB = DirectX::SimpleMath::Vector3::Zero;
						if (extractB)
						{
							deltaB = ExtractClipRootMotionDelta(
								m_targetAnimation,
								rootIdx,
								m_targetPrevAnimTime,
								m_targetHasPrevRootTranslation
							);
							LockRootBoneTRS(m_targetPose, rootIdx, m_targetAnimation);
						}
						else if (m_enableRootMotion && rootIdx >= 0)
						{
							m_targetHasPrevRootTranslation = false;
							if (m_targetAnimation && m_targetAnimation->HasSeparateGroundRoot())
							{
								LockRootBoneTRS(m_targetPose, rootIdx, m_targetAnimation);
							}
						}

						const DirectX::SimpleMath::Vector3 blendedDelta = DirectX::SimpleMath::Vector3::Lerp(deltaA, deltaB, blendFactor);
						ApplyRootMotionDeltaToWorld(blendedDelta, deltaTime);
						m_isLockingRootXZ = true;
					}
					else if (m_enableRootMotion && rootIdx >= 0)
					{
						m_hasPrevRootTranslation = false;
						m_targetHasPrevRootTranslation = false;
						m_rootBoneLocalDeltaY = 0.0f;
						if (m_currentAnimation && m_currentAnimation->HasSeparateGroundRoot())
						{
							LockRootBoneTRS(m_basePose, rootIdx, m_currentAnimation);
						}
						if (m_targetAnimation && m_targetAnimation->HasSeparateGroundRoot())
						{
							LockRootBoneTRS(m_targetPose, rootIdx, m_targetAnimation);
						}
						ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
					}
					PoseBlender::BlendPose(m_basePose, m_targetPose, blendFactor, m_finalPose);
				}
			}
		}
		else if (m_currentAnimation != nullptr)
		{
			m_currentAnimation->Update(deltaTime);
			m_currentAnimation->SampleLocalTRS(*rawModel, boneCount, m_basePose.localBones.data());

			// Lock root XZ only on clips with real horizontal travel so stationary clips keep hip sway.
			const bool extractCurrent = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_currentAnimation);
			if (extractCurrent)
			{
				if (!m_hasPrevRootTranslation)
				{
					m_initialRootTranslation = m_currentAnimation->GetBindTranslation(rootIdx);
				}
				const DirectX::SimpleMath::Vector3 localDelta = ExtractClipRootMotionDelta(
					m_currentAnimation,
					rootIdx,
					m_prevAnimTime,
					m_hasPrevRootTranslation
				);
				LockRootBoneTRS(m_basePose, rootIdx, m_currentAnimation);
				ApplyRootMotionDeltaToWorld(localDelta, deltaTime);
				m_isLockingRootXZ = true;
			}
			else if (m_enableRootMotion && rootIdx >= 0)
			{
				m_hasPrevRootTranslation = false;
				m_rootBoneLocalDeltaY = 0.0f;
				m_allowRootXZInertialize = true;
				if (m_currentAnimation->HasSeparateGroundRoot())
				{
					LockRootBoneTRS(m_basePose, rootIdx, m_currentAnimation);
				}
				ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
			}

			if (m_useInertialization)
			{
				const bool hasSeparateGroundRoot = (m_currentAnimation != nullptr && m_currentAnimation->HasSeparateGroundRoot());
				const int inertialLockRootIdx = ((extractCurrent && !m_allowRootXZInertialize) || (m_enableRootMotion && hasSeparateGroundRoot))
					? rootIdx
					: -1;
				m_inertializer.Update(
					deltaTime,
					m_basePose,
					m_finalPose,
					inertialLockRootIdx,
					!m_rootMotionExtractY
				);
				if (extractCurrent && !m_inertializer.IsActive())
				{
					m_allowRootXZInertialize = false;
				}
			}
			else
			{
				m_finalPose.localBones = m_basePose.localBones;
			}
		}
		else
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_basePose.localBones[i] = BoneTRS::FromMatrix(rawModel->boneMatrices[i]);
			}
			m_finalPose.localBones = m_basePose.localBones;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
		}

		// Evaluate persistent masked pose layers (stances, draw/sheathe swaps) in ascending priority.
		if (hasPoseLayers)
		{
			const SkeletonProfile& skelProfile = targetModel->GetSkeletonProfile();
			const std::vector<int>& parents = targetModel->GetParentBoneIndices();
			const int* parentPtr = (parents.size() == boneCount) ? parents.data() : nullptr;
			for (size_t li = 0; li < m_poseLayers.size(); ++li)
			{
				PoseLayer& layer = m_poseLayers[li];
				if (layer.clip == nullptr)
				{
					layer.prevClip = nullptr;
					layer.clipBlendTimer = 0.0f;
					layer.clipBlendDuration = 0.0f;
					layer.currentWeight = 0.0f;
					layer.targetWeight = 0.0f;
					continue;
				}

				const double endTime = layer.clip->GetEndTime();
				if (!layer.freezePlayback && deltaTime > 0.0f && endTime > 0.0001)
				{
					layer.playbackTime += static_cast<double>(deltaTime);
					if (layer.looping)
					{
						layer.playbackTime = std::fmod(layer.playbackTime, endTime);
						if (layer.playbackTime < 0.0)
						{
							layer.playbackTime += endTime;
						}
					}
					else if (layer.playbackTime > endTime)
					{
						layer.playbackTime = endTime;
					}
				}

				const float maxStep = std::max(0.001f, layer.blendSpeed) * std::max(0.0f, deltaTime);
				if (layer.currentWeight < layer.targetWeight)
				{
					layer.currentWeight = std::min(layer.targetWeight, layer.currentWeight + maxStep);
				}
				else if (layer.currentWeight > layer.targetWeight)
				{
					layer.currentWeight = std::max(layer.targetWeight, layer.currentWeight - maxStep);
				}

				if (layer.currentWeight <= 0.0001f)
				{
					continue;
				}

				const BoneMaskAsset* activeMask = nullptr;
				if (layer.useCustomMask && layer.maskAsset.boneWeights.size() == boneCount)
				{
					activeMask = &layer.maskAsset;
				}
				else if (!layer.maskName.empty())
				{
					activeMask = ResolveBoneMask(GetMaskHandle(layer.maskName));
				}
				if (activeMask == nullptr)
				{
					if (layer.maskDirty || layer.maskAsset.boneWeights.size() != boneCount)
					{
						BuildSubtreeMaskAsset(layer.splitBone, layer.layerName + "_Mask", layer.maskAsset);
						layer.maskDirty = false;
					}
					activeMask = &layer.maskAsset;
				}

				// Sample at either frozen reference time or this layer's independent clock.
				const double sampleTime = layer.freezePlayback
					? std::clamp(layer.frozenTime, 0.0, std::max(0.0, endTime))
					: layer.playbackTime;
				const bool sampleLoop = layer.freezePlayback ? false : layer.looping;
				layer.clip->SampleLocalTRSAtTime(*rawModel, sampleTime, sampleLoop, boneCount, m_poseLayerSamplePose.localBones.data());
				// Crossfade smoothly from outgoing clip inside the layer so stance switches never snap.
				if (layer.prevClip != nullptr && layer.clipBlendDuration > 0.0001f)
				{
					layer.clipBlendTimer += std::max(0.0f, deltaTime);
					const float rawT = std::clamp(layer.clipBlendTimer / layer.clipBlendDuration, 0.0f, 1.0f);
					if (rawT >= 1.0f)
					{
						layer.prevClip = nullptr;
						layer.clipBlendTimer = 0.0f;
						layer.clipBlendDuration = 0.0f;
					}
					else
					{
						const double prevEnd = layer.prevClip->GetEndTime();
						if (!layer.prevFreezePlayback && deltaTime > 0.0f && prevEnd > 0.0001)
						{
							layer.prevPlaybackTime += static_cast<double>(deltaTime);
							if (layer.prevLooping)
							{
								layer.prevPlaybackTime = std::fmod(layer.prevPlaybackTime, prevEnd);
								if (layer.prevPlaybackTime < 0.0)
								{
									layer.prevPlaybackTime += prevEnd;
								}
							}
							else if (layer.prevPlaybackTime > prevEnd)
							{
								layer.prevPlaybackTime = prevEnd;
							}
						}
						const double prevSampleTime = layer.prevFreezePlayback
							? std::clamp(layer.prevFrozenTime, 0.0, std::max(0.0, prevEnd))
							: layer.prevPlaybackTime;
						const bool prevSampleLoop = layer.prevFreezePlayback ? false : layer.prevLooping;
						if (m_poseLayerPrevPose.BoneCount() != boneCount)
						{
							m_poseLayerPrevPose.Resize(boneCount);
						}
						layer.prevClip->SampleLocalTRSAtTime(*rawModel, prevSampleTime, prevSampleLoop, boneCount, m_poseLayerPrevPose.localBones.data());
						const float smoothT = rawT * rawT * (3.0f - 2.0f * rawT);
						PoseBlender::BlendPose(m_poseLayerPrevPose, m_poseLayerSamplePose, smoothT, m_poseLayerSamplePose);
					}
				}
				if (layer.isAdditive)
				{
					layer.clip->SampleLocalTRSAtTime(*rawModel, 0.0, false, boneCount, m_poseLayerRefPose.localBones.data());
					PoseBlender::ComputeAdditiveDelta(
						m_poseLayerSamplePose,
						m_poseLayerRefPose,
						GetRootBoneIndex(),
						layer.rotationOnlyChildren,
						m_poseLayerDeltaPose
					);
					PoseBlender::ApplyAdditive(m_finalPose, m_poseLayerDeltaPose, activeMask, layer.currentWeight);
				}
				else if (layer.meshSpaceWeight > 0.001f)
				{
					const float autoReleaseEnd = std::max(0.0f, layer.meshSpaceMaxTwistDeg);
					PoseBlender::BlendMaskedMeshSpaceOverride(
						m_finalPose,
						m_poseLayerSamplePose,
						*activeMask,
						parentPtr,
						layer.currentWeight,
						layer.meshSpaceWeight,
						autoReleaseEnd * 0.5f,
						autoReleaseEnd
					);
				}
				else
				{
					int neckIdx = -1;
					int headIdx = -1;
					if (layer.stabilizeHeadInMeshSpace && parentPtr != nullptr)
					{
						neckIdx = targetModel->GetBoneIndexConst(skelProfile.GetBone(HumanoidBone::Neck));
						headIdx = targetModel->GetBoneIndexConst(skelProfile.GetBone(HumanoidBone::Head));
					}
					PoseBlender::BlendMaskedOverride(
						m_finalPose,
						m_poseLayerSamplePose,
						*activeMask,
						layer.currentWeight,
						layer.stabilizeHeadInMeshSpace ? parentPtr : nullptr,
						neckIdx,
						headIdx
					);
				}

				// Apply live per-bone local Euler offsets scaled by the layer's blend weight.
				for (const BoneRotationOffset& offset : layer.boneOffsets)
				{
					if (offset.rotationDeg.LengthSquared() <= 1e-6f) continue;
					const int boneIdx = targetModel->GetBoneIndexConst(skelProfile.GetBone(offset.bone));
					if (boneIdx < 0 || static_cast<size_t>(boneIdx) >= boneCount) continue;

					const DirectX::XMVECTOR deltaQ = DirectX::XMQuaternionRotationRollPitchYaw(
						DirectX::XMConvertToRadians(offset.rotationDeg.x),
						DirectX::XMConvertToRadians(offset.rotationDeg.y),
						DirectX::XMConvertToRadians(offset.rotationDeg.z)
					);
					// Slerp from identity so bone tweaks fade smoothly to zero when the layer fades out.
					const DirectX::XMVECTOR scaledDelta = DirectX::XMQuaternionSlerp(
						DirectX::XMQuaternionIdentity(),
						deltaQ,
						layer.currentWeight
					);
					const DirectX::XMVECTOR baseQ = DirectX::XMQuaternionNormalize(
						DirectX::XMLoadFloat4(&m_finalPose.localBones[boneIdx].rotation)
					);
					const DirectX::XMVECTOR finalQ = DirectX::XMQuaternionNormalize(
						DirectX::XMQuaternionMultiply(scaledDelta, baseQ)
					);
					DirectX::XMStoreFloat4(&m_finalPose.localBones[boneIdx].rotation, finalQ);
				}
			}

			for (size_t li = 0; li < m_poseLayers.size();)
			{
				if (m_poseLayers[li].targetWeight <= 0.0001f && m_poseLayers[li].currentWeight <= 0.0001f)
				{
					m_poseLayers.erase(m_poseLayers.begin() + static_cast<ptrdiff_t>(li));
				}
				else
				{
					++li;
				}
			}
		}

		// Transient upper-body action overlay layer.
		if (hasOverlay)
		{
			if (m_overlayMaskDirty || m_overlayMaskAsset.boneWeights.size() != boneCount)
			{
				RebuildOverlayMask(m_overlaySplitBone);
			}

			if (m_overlayActive)
			{
				if (m_overlayAnimation != m_currentAnimation && m_overlayAnimation != m_targetAnimation)
				{
					m_overlayAnimation->Update(deltaTime);
				}
				m_overlayAnimation->SampleLocalTRS(*rawModel, boneCount, m_overlayPose.localBones.data());

				float blendAlpha = 1.0f;
				if (m_overlayHasBlend)
				{
					m_overlayBlendTimer += deltaTime;
					const float rawOverlayT = (m_overlayBlendDuration > 0.0001f)
						? std::clamp(m_overlayBlendTimer / m_overlayBlendDuration, 0.0f, 1.0f)
						: 1.0f;
					blendAlpha = rawOverlayT * rawOverlayT * (3.0f - 2.0f * rawOverlayT);
					if (rawOverlayT >= 1.0f)
					{
						m_overlayHasBlend = false;
					}
				}

				const AnimationPose& srcOverlay = (m_overlayHasBlend && m_overlaySnapshotPose.BoneCount() == boneCount)
					? (PoseBlender::BlendPose(m_overlaySnapshotPose, m_overlayPose, blendAlpha, m_overlayBlendPose), m_overlayBlendPose)
					: m_overlayPose;

				PoseBlender::BlendMaskedOverride(m_finalPose, srcOverlay, m_overlayMaskAsset, 1.0f);
			}
			else
			{
				m_overlayBlendTimer += deltaTime;
				const float rawFadeT = (m_overlayBlendDuration > 0.0001f)
					? std::clamp(m_overlayBlendTimer / m_overlayBlendDuration, 0.0f, 1.0f)
					: 1.0f;
				const float fadeT = rawFadeT * rawFadeT * (3.0f - 2.0f * rawFadeT);
				m_overlayWeight = 1.0f - fadeT;

				if (rawFadeT >= 1.0f || m_overlaySnapshotPose.BoneCount() != boneCount)
				{
					m_overlayWeight = 0.0f;
					m_overlayHasBlend = false;
					m_overlayAnimation = nullptr;
					m_overlayAnimationName.clear();
				}
				else
				{
					PoseBlender::BlendMaskedOverride(m_finalPose, m_overlaySnapshotPose, m_overlayMaskAsset, m_overlayWeight);
				}
			}
		}

		// Optional additive layer computed against frame 0 and stacked on top of base/overlay poses.
		if (hasAdditive)
		{
			if (m_additiveAnimation != m_currentAnimation &&
				m_additiveAnimation != m_targetAnimation &&
				m_additiveAnimation != m_overlayAnimation)
			{
				m_additiveAnimation->Update(deltaTime);
			}
			m_additiveAnimation->SampleLocalTRS(*rawModel, boneCount, m_additivePose.localBones.data());
			m_additiveAnimation->SampleLocalTRSAtTime(*rawModel, 0.0, false, boneCount, m_additiveRefPose.localBones.data());
			PoseBlender::ComputeAdditiveDelta(
				m_additivePose,
				m_additiveRefPose,
				GetRootBoneIndex(),
				m_additiveRotationOnlyChildren,
				m_additiveDeltaPose
			);
			PoseBlender::ApplyAdditive(
				m_finalPose,
				m_additiveDeltaPose,
				ResolveBoneMask(m_additiveMaskHandle),
				m_additiveWeight
			);
		}

		m_hasEvaluatedPose = true;
		targetModel->ApplyLocalPose(m_finalPose);
	}

	bool AnimatorComponent::ShouldLockAndExtractRootMotion(const DX::AnimationSDKMESH* anim) const
	{
		if (!m_enableRootMotion || !anim)
		{
			return false;
		}
		const double duration = anim->GetEndTime();
		if (duration <= 0.0001)
		{
			return false;
		}

		float scaleXZ = 1.0f;
		if (m_owner != nullptr)
		{
			if (auto* transform = m_owner->GetComponent<TransformComponent>())
			{
				const DirectX::SimpleMath::Vector3 scale = transform->GetScale();
				const float maxAxis = std::max(std::abs(scale.x), std::abs(scale.z));
				if (maxAxis > 0.0001f)
				{
					scaleXZ = maxAxis;
				}
			}
		}

		// Looping clips measure net travel per cycle so idle hip sway never locks hips.
		const float modelDisp = anim->IsLooping()
			? anim->GetScaledRootNetHorizDisplacement()
			: anim->GetScaledRootHorizSpan();
		const float worldSpeed = (modelDisp * scaleXZ) / static_cast<float>(duration);
		return worldSpeed >= m_rootMotionMinSpeed;
	}

	DirectX::SimpleMath::Vector3 AnimatorComponent::ExtractClipRootMotionDelta(
		DX::AnimationSDKMESH* anim,
		int rootIdx,
		double& inOutPrevTime,
		bool& inOutHasPrev
	)
	{
		if (!anim || rootIdx < 0) return DirectX::SimpleMath::Vector3::Zero;

		const double currentAnimTime = anim->GetAnimTime();
		const double clipDuration = anim->GetEndTime();
		if (clipDuration <= 0.0001) return DirectX::SimpleMath::Vector3::Zero;

		const uint32_t numKeys = anim->GetNumAnimationKeys();
		if (numKeys == 0) return DirectX::SimpleMath::Vector3::Zero;

		if (!inOutHasPrev)
		{
			inOutHasPrev = true;
			inOutPrevTime = currentAnimTime;
			return DirectX::SimpleMath::Vector3::Zero;
		}

		const double prevAnimTime = inOutPrevTime;
		inOutPrevTime = currentAnimTime;

		const DirectX::SimpleMath::Vector3 startPos = anim->GetRootTranslationAtKey(rootIdx, 0);
		const DirectX::SimpleMath::Vector3 endPos = anim->IsLooping()
			? anim->GetRootTranslationAtTime(rootIdx, clipDuration)
			: anim->GetRootTranslationAtKey(rootIdx, numKeys - 1);
		const DirectX::SimpleMath::Vector3 cycleDisplacement = endPos - startPos;

		DirectX::SimpleMath::Vector3 rawDelta = DirectX::SimpleMath::Vector3::Zero;
		double yawSampleTime = 0.0;

		if (!anim->IsLooping())
		{
			const double tPrev = std::clamp(prevAnimTime, 0.0, clipDuration);
			const double tCurr = std::clamp(currentAnimTime, 0.0, clipDuration);
			if (tCurr >= tPrev)
			{
				const DirectX::SimpleMath::Vector3 pPrev = anim->GetRootTranslationAtTime(rootIdx, tPrev);
				const DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
				rawDelta = pCurr - pPrev;
				yawSampleTime = tPrev;
			}
			else
			{
				const DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
				rawDelta = pCurr - startPos;
				yawSampleTime = 0.0;
			}
		}
		else
		{
			const int prevCycle = static_cast<int>(std::floor(prevAnimTime / clipDuration));
			const int currentCycle = static_cast<int>(std::floor(currentAnimTime / clipDuration));

			if (currentCycle == prevCycle)
			{
				const double tPrev = prevAnimTime - prevCycle * clipDuration;
				const double tCurr = currentAnimTime - currentCycle * clipDuration;
				const DirectX::SimpleMath::Vector3 pPrev = anim->GetRootTranslationAtTime(rootIdx, tPrev);
				const DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
				rawDelta = pCurr - pPrev;
				yawSampleTime = tPrev;
			}
			else if (currentCycle > prevCycle)
			{
				const double tPrev = prevAnimTime - prevCycle * clipDuration;
				const double tCurr = currentAnimTime - currentCycle * clipDuration;
				const DirectX::SimpleMath::Vector3 pPrev = anim->GetRootTranslationAtTime(rootIdx, tPrev);
				const DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);

				const DirectX::SimpleMath::Vector3 deltaFromPrevToEnd = endPos - pPrev;
				const int fullCycles = (currentCycle - prevCycle) - 1;
				const DirectX::SimpleMath::Vector3 fullCyclesDelta = cycleDisplacement * static_cast<float>(fullCycles > 0 ? fullCycles : 0);
				const DirectX::SimpleMath::Vector3 deltaFromStartToCurr = pCurr - startPos;

				rawDelta = deltaFromPrevToEnd + fullCyclesDelta + deltaFromStartToCurr;
				yawSampleTime = tPrev;
			}
			else
			{
				const double tCurr = currentAnimTime - currentCycle * clipDuration;
				const DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
				rawDelta = pCurr - startPos;
				yawSampleTime = 0.0;
			}
		}

		// Project clip-space root delta into the character's facing frame at tPrev so curved arcs push forward cleanly.
		if (anim->HasSeparateGroundRoot())
		{
			const DirectX::SimpleMath::Quaternion rootRotPrev = anim->GetRootRotationAtTime(rootIdx, yawSampleTime);
			DirectX::SimpleMath::Vector3 fwdClip = DirectX::SimpleMath::Vector3::Transform(
				DirectX::SimpleMath::Vector3::Forward,
				rootRotPrev
			);
			fwdClip.y = 0.0f;
			if (fwdClip.LengthSquared() > 0.0001f)
			{
				fwdClip.Normalize();
			}
			else
			{
				fwdClip = DirectX::SimpleMath::Vector3::Forward;
			}
			DirectX::SimpleMath::Vector3 rightClip(-fwdClip.z, 0.0f, fwdClip.x);
			if (rightClip.LengthSquared() > 0.0001f)
			{
				rightClip.Normalize();
			}
			else
			{
				rightClip = DirectX::SimpleMath::Vector3::Right;
			}
			const float localRight = rawDelta.Dot(rightClip);
			const float localFwd = rawDelta.Dot(fwdClip);
			rawDelta.x = localRight;
			rawDelta.z = -localFwd;
		}

		if (!m_rootMotionExtractY)
		{
			rawDelta.y = 0.0f;
		}
		return rawDelta;
	}

	void AnimatorComponent::LockRootBoneTRS(
		AnimationPose& pose,
		int rootIdx,
		const DX::AnimationSDKMESH* anim
	)
	{
		if (!anim || rootIdx < 0 || static_cast<size_t>(rootIdx) >= pose.BoneCount()) return;

		const DirectX::SimpleMath::Vector3 bindPos = anim->GetBindTranslation(rootIdx);
		BoneTRS& rootBone = pose.localBones[static_cast<size_t>(rootIdx)];

		// Retargeted separate-ground-root clips already stripped ground-root XZ/yaw while keeping pelvis lean and twist.
		if (anim->IsRetargetedFromSeparateGroundRoot())
		{
			m_rootBoneLocalDeltaY = m_rootMotionExtractY ? 0.0f : (rootBone.translation.y - bindPos.y);
			if (m_rootMotionExtractY)
			{
				rootBone.translation.y = bindPos.y;
			}
			return;
		}
		if (m_rootMotionExtractY)
		{
			rootBone.translation = bindPos;
			m_rootBoneLocalDeltaY = 0.0f;
		}
		else
		{
			// Pin horizontal XZ to the skeleton's bind origin so mocap stage offsets never detach the mesh from its capsule.
			m_rootBoneLocalDeltaY = rootBone.translation.y - bindPos.y;
			rootBone.translation.x = bindPos.x;
			rootBone.translation.z = bindPos.z;
		}

		// On dedicated ground-root rigs (root -> pelvis), strip ground-root yaw while keeping all pelvis lean and twist.
		if (anim->HasSeparateGroundRoot())
		{
			rootBone.rotation = anim->GetBindRotation(rootIdx);
		}
	}

	void AnimatorComponent::ApplyRootMotionDeltaToWorld(const DirectX::SimpleMath::Vector3& localDelta, float deltaTime)
	{
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const bool isModelVisible = (targetModel != nullptr && targetModel->IsVisible());

		if (m_owner != nullptr && m_owner->GetEffectiveTimeScale() <= 0.0001f)
		{
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
			if (isModelVisible && m_enableRootMotion && m_currentAnimation != nullptr)
			{
				m_hasActiveRootMotion = true;
			}
			return;
		}

		DirectX::SimpleMath::Vector3 worldDelta = DirectX::SimpleMath::Vector3::Zero;
		if (m_owner != nullptr)
		{
			if (auto* transform = m_owner->GetComponent<TransformComponent>())
			{
				const DirectX::SimpleMath::Vector3 scaledDelta = localDelta * transform->GetScale();
				worldDelta = DirectX::SimpleMath::Vector3::Transform(scaledDelta, transform->GetRotation());
			}
		}

		m_rootMotionDelta = worldDelta;

		// Divide by unscaled frame delta so hitstop/slow-mo reduces world velocity instead of canceling out.
		const float rawDt = (m_owner != nullptr && m_owner->GetUnscaledDeltaTime() > 0.0001f)
			? m_owner->GetUnscaledDeltaTime()
			: ((deltaTime > 0.0001f) ? deltaTime : 0.016f);

		const float deadzone = 0.0001f * (m_owner != nullptr ? std::max(0.01f, m_owner->GetEffectiveTimeScale()) : 1.0f);
		if (isModelVisible && worldDelta.LengthSquared() > deadzone)
		{
			m_hasActiveRootMotion = true;
			DirectX::SimpleMath::Vector3 computedVel = worldDelta / rawDt;

			const float speedSq = computedVel.LengthSquared();
			constexpr float MAX_ROOT_SPEED = 60.0f;
			if (speedSq > MAX_ROOT_SPEED * MAX_ROOT_SPEED)
			{
				computedVel = (computedVel / std::sqrt(speedSq)) * MAX_ROOT_SPEED;
			}

			m_rootMotionVelocity = computedVel;
		}
		else
		{
			m_hasActiveRootMotion = false;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
		}
	}

	void AnimatorComponent::ResizePoseBuffers(size_t boneCount)
	{
		m_basePose.Resize(boneCount);
		m_targetPose.Resize(boneCount);
		m_snapshotPose.Resize(boneCount);
		m_overlayPose.Resize(boneCount);
		m_overlaySnapshotPose.Resize(boneCount);
		m_overlayBlendPose.Resize(boneCount);
		m_additivePose.Resize(boneCount);
		m_additiveRefPose.Resize(boneCount);
		m_additiveDeltaPose.Resize(boneCount);
		m_poseLayerSamplePose.Resize(boneCount);
		m_poseLayerPrevPose.Resize(boneCount);
		m_poseLayerRefPose.Resize(boneCount);
		m_poseLayerDeltaPose.Resize(boneCount);
		m_finalPose.Resize(boneCount);
		m_inertializer.Resize(boneCount);
	}

	void AnimatorComponent::CaptureFinalPoseSnapshot(AnimationPose& outPose) const
	{
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty()) return;

		const size_t boneCount = rawModel->bones.size();
		if (m_hasEvaluatedPose && m_finalPose.BoneCount() == boneCount)
		{
			outPose.localBones = m_finalPose.localBones;
			return;
		}
		if (outPose.BoneCount() != boneCount)
		{
			outPose.Resize(boneCount);
		}
		if (m_currentAnimation != nullptr)
		{
			m_currentAnimation->SampleLocalTRS(*rawModel, boneCount, outPose.localBones.data());
		}
		else
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				outPose.localBones[i] = BoneTRS::FromMatrix(rawModel->boneMatrices[i]);
			}
		}
	}

	void AnimatorComponent::LoadAnimationInternal(
		const std::string& name,
		const wchar_t* animPath,
		bool isBaseSetClip,
		bool deferSlotRebuild,
		const std::shared_ptr<const SkeletonRetargeter>& sharedRetargeter,
		bool allowAutoRetarget
	)
	{
		if (!animPath || animPath[0] == L'\0') return;

		SkinnedModelComponent* targetModel = ResolveTargetModel();
		DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel)
		{
			return;
		}

		try
		{
			// Animation loader expects backslashes in Windows paths.
			std::wstring safePath = animPath;
			for (wchar_t& c : safePath)
			{
				if (c == L'/') c = L'\\';
			}

			// When loading a standalone clip, check for a sibling .sdkmesh bind pose so cross-rig clips (e.g. Mixamo on UEFN)
			// auto-retarget even if a single root bone shares the same name.
			std::shared_ptr<const SkeletonBindPose> sourceSkeleton = isBaseSetClip ? m_baseAnimSetSourceSkeleton : nullptr;
			if (!sourceSkeleton && !isBaseSetClip && allowAutoRetarget)
			{
				const std::wstring animExt = L".sdkmesh_anim";
				if (safePath.size() > animExt.size() &&
					_wcsicmp(safePath.c_str() + (safePath.size() - animExt.size()), animExt.c_str()) == 0)
				{
					const std::wstring siblingSdkmesh = safePath.substr(0, safePath.size() - animExt.size()) + L".sdkmesh";
					if (GetFileAttributesW(siblingSdkmesh.c_str()) != INVALID_FILE_ATTRIBUTES)
					{
						sourceSkeleton = SkeletonRetargeter::LoadBindPoseFromSDKMESH(siblingSdkmesh);
					}
				}
			}

			std::unique_ptr<DX::AnimationSDKMESH> newAnim = std::make_unique<DX::AnimationSDKMESH>();
			DX::ThrowIfFailed(newAnim->Load(safePath.c_str()));
			newAnim->Bind(
				*rawModel,
				m_translationRetargetMode,
				GetRootBoneIndex(),
				sourceSkeleton,
				isBaseSetClip ? sharedRetargeter : nullptr,
				allowAutoRetarget
			);

			const bool wasCurrent = (m_currentAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_currentAnimation == m_animations[name].get());
			const bool wasTarget = (m_targetAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_targetAnimation == m_animations[name].get());
			const bool wasOverlay = (m_overlayAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_overlayAnimation == m_animations[name].get());
			const bool wasAdditive = (m_additiveAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_additiveAnimation == m_animations[name].get());

			m_animations[name] = std::move(newAnim);
			if (isBaseSetClip)
			{
				m_baseAnimationPaths[name] = animPath;
			}

			if (m_currentAnimation == nullptr || wasCurrent)
			{
				m_currentAnimation = m_animations[name].get();
			}
			if (wasTarget)
			{
				m_targetAnimation = m_animations[name].get();
			}
			if (wasOverlay)
			{
				m_overlayAnimation = m_animations[name].get();
			}
			if (wasAdditive)
			{
				m_additiveAnimation = m_animations[name].get();
			}
			if (!deferSlotRebuild)
			{
				RebuildClipSlots();
			}
		}
		catch (const std::exception& e)
		{
			char buffer[512];
			sprintf_s(buffer, "Failed to load animation '%s' (%ls): %s\n", name.c_str(), animPath, e.what());
			m_lastError = buffer;
			OutputDebugStringA(buffer);
		}
	}

	void AnimatorComponent::LoadAnimation(const std::string& name, const wchar_t* animPath)
	{
		if (!animPath || animPath[0] == L'\0') return;
		m_animationPaths[name] = animPath;
		LoadAnimationInternal(name, animPath, false);
	}

	void AnimatorComponent::LoadBaseAnimSet(const std::string& animSetPath)
	{
		m_baseAnimationPaths.clear();
		m_baseAnimSetSourceSkeleton.reset();
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		if (animSetPath.empty() || !targetModel || !targetModel->GetModel()) return;

		const std::string resolvedPath = AssetRegistry::ResolvePath(animSetPath);
		std::ifstream file(resolvedPath);
		if (!file.is_open() && resolvedPath != animSetPath)
		{
			file.open(animSetPath);
		}
		if (!file.is_open())
		{
			OutputDebugStringA(("Failed to open BaseAnimSet file: " + animSetPath + "\n").c_str());
			return;
		}

		try
		{
			nlohmann::json setData;
			file >> setData;
			const std::string srcSkeletonPath = setData.value(
				"sourceSkeletonModel",
				setData.value("SourceSkeletonModel", std::string())
			);
			if (!srcSkeletonPath.empty())
			{
				m_baseAnimSetSourceSkeleton = SkeletonRetargeter::LoadBindPoseFromSDKMESH(
					StringUtils::ToWString(srcSkeletonPath)
				);
			}
			// Build shared cross-skeleton retargeter once per AnimSet rather than rebuilding 250+ times per actor
			std::shared_ptr<const SkeletonRetargeter> sharedRetargeter;
			bool allowAutoRetarget = true;
			if (m_baseAnimSetSourceSkeleton != nullptr)
			{
				sharedRetargeter = DX::AnimationSDKMESH::CreateSharedRetargeter(*targetModel->GetModel(), m_baseAnimSetSourceSkeleton);
				allowAutoRetarget = false;
			}
			const char* arrayKey = setData.contains("animations") ? "animations" : (setData.contains("Animations") ? "Animations" : nullptr);
			if (arrayKey && setData[arrayKey].is_array())
			{
				for (const auto& entry : setData[arrayKey])
				{
					if (!entry.is_object()) continue;
					const std::string animName = entry.value("Name", entry.value("name", std::string()));
					const std::string animRelPath = entry.value("Path", entry.value("path", std::string()));
					if (!animName.empty() && !animRelPath.empty())
					{
						LoadAnimationInternal(animName, StringUtils::ToWString(animRelPath).c_str(), true, true, sharedRetargeter, allowAutoRetarget);
					}
				}
			}
			RebuildClipSlots();
		}
		catch (const std::exception& e)
		{
			OutputDebugStringA(("Failed to parse BaseAnimSet JSON '" + animSetPath + "': " + e.what() + "\n").c_str());
		}
	}

	void AnimatorComponent::ReloadAllAnimations()
	{
		for (const auto& kv : m_baseAnimationPaths)
		{
			if (m_animationPaths.find(kv.first) != m_animationPaths.end()) continue;
			auto animIt = m_animations.find(kv.first);
			if (animIt != m_animations.end())
			{
				if (m_currentAnimation == animIt->second.get()) m_currentAnimation = nullptr;
				if (m_targetAnimation == animIt->second.get())
				{
					m_targetAnimation = nullptr;
					m_isBlending = false;
					m_blendFromSnapshot = false;
				}
				if (m_overlayAnimation == animIt->second.get())
				{
					m_overlayAnimation = nullptr;
					m_overlayAnimationName.clear();
					m_overlayActive = false;
					m_overlayHasBlend = false;
					m_overlayWeight = 0.0f;
				}
				if (m_additiveAnimation == animIt->second.get())
				{
					m_additiveAnimation = nullptr;
					m_additiveAnimationName.clear();
					m_additiveWeight = 0.0f;
				}
				for (auto& layer : m_poseLayers)
				{
					if (layer.clip == animIt->second.get())
					{
						layer.clip = nullptr;
					}
					if (layer.prevClip == animIt->second.get())
					{
						layer.prevClip = nullptr;
						layer.clipBlendTimer = 0.0f;
						layer.clipBlendDuration = 0.0f;
					}
				}
				m_animations.erase(animIt);
			}
		}
		m_baseAnimationPaths.clear();

		SkinnedModelComponent* targetModel = ResolveTargetModel();
		if (!targetModel || !targetModel->GetModel())
		{
			RebuildClipSlots();
			return;
		}

		// Load shared base set first so per-actor overrides applied afterward always take precedence.
		if (!m_baseAnimSetPath.empty())
		{
			LoadBaseAnimSet(m_baseAnimSetPath);
		}
		for (const auto& pair : m_animationPaths)
		{
			LoadAnimationInternal(pair.first, pair.second.c_str(), false, true);
		}

		if (m_currentAnimation == nullptr)
		{
			auto idleIt = m_animations.find("Idle");
			if (idleIt != m_animations.end())
			{
				m_currentAnimation = idleIt->second.get();
			}
			else if (!m_animations.empty())
			{
				m_currentAnimation = m_animations.begin()->second.get();
			}
		}
		RebuildClipSlots();
		for (auto& layer : m_poseLayers)
		{
			layer.clip = FindAnimationWithPrefix(layer.clipName);
			layer.prevClip = nullptr;
			layer.clipBlendTimer = 0.0f;
			layer.clipBlendDuration = 0.0f;
			layer.maskDirty = true;
		}
		m_inertializer.Reset();
		m_hasEvaluatedPose = false;
		ResetRootMotionTracking();
		if (m_currentAnimation != nullptr && targetModel->GetModel() && !targetModel->GetModel()->bones.empty())
		{
			DirectX::Model* rawModel = targetModel->GetModel();
			const size_t boneCount = rawModel->bones.size();
			if (m_finalPose.BoneCount() != boneCount)
			{
				ResizePoseBuffers(boneCount);
			}
			m_currentAnimation->SampleLocalTRS(*rawModel, boneCount, m_finalPose.localBones.data());
			m_hasEvaluatedPose = true;
			targetModel->ApplyLocalPose(m_finalPose);
		}
		targetModel->MarkSkinningDirty();
	}

	void AnimatorComponent::SetBaseAnimSetPath(const std::string& path)
	{
		m_baseAnimSetPath = path;
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		if (targetModel && targetModel->GetModel())
		{
			ReloadAllAnimations();
		}
	}

	void AnimatorComponent::RemoveAnimation(const std::string& name)
	{
		m_animationPaths.erase(name);

		auto baseIt = m_baseAnimationPaths.find(name);
		SkinnedModelComponent* targetModel = ResolveTargetModel();
		if (baseIt != m_baseAnimationPaths.end() && targetModel && targetModel->GetModel())
		{
			const std::wstring basePath = baseIt->second;
			LoadAnimationInternal(name, basePath.c_str(), true);
			return;
		}

		auto it = m_animations.find(name);
		if (it != m_animations.end())
		{
			if (m_currentAnimation == it->second.get()) m_currentAnimation = nullptr;
			if (m_targetAnimation == it->second.get())
			{
				m_targetAnimation = nullptr;
				m_isBlending = false;
				m_blendFromSnapshot = false;
			}
			if (m_overlayAnimation == it->second.get())
			{
				m_overlayAnimation = nullptr;
				m_overlayAnimationName.clear();
				m_overlayActive = false;
				m_overlayHasBlend = false;
				m_overlayWeight = 0.0f;
			}
			if (m_additiveAnimation == it->second.get())
			{
				m_additiveAnimation = nullptr;
				m_additiveAnimationName.clear();
				m_additiveWeight = 0.0f;
			}
			for (auto& layer : m_poseLayers)
			{
				if (layer.clip == it->second.get())
				{
					layer.clip = nullptr;
					layer.targetWeight = 0.0f;
				}
				if (layer.prevClip == it->second.get())
				{
					layer.prevClip = nullptr;
					layer.clipBlendTimer = 0.0f;
					layer.clipBlendDuration = 0.0f;
				}
			}
			m_animations.erase(it);
		}

		if (m_currentAnimation == nullptr && !m_animations.empty())
		{
			m_currentAnimation = m_animations.begin()->second.get();
		}
		RebuildClipSlots();
	}

	void AnimatorComponent::SetTranslationRetargetMode(DX::TranslationRetargetMode mode)
	{
		if (m_translationRetargetMode == mode) return;
		m_translationRetargetMode = mode;
		for (auto& pair : m_animations)
		{
			if (pair.second)
			{
				pair.second->SetTranslationRetargetMode(mode);
			}
		}
		ResetRootMotionTracking();
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}
	}

	void AnimatorComponent::RebuildClipSlots()
	{
		m_clipSlots.clear();
		m_clipSlotNames.clear();
		m_clipNameToSlot.clear();
		m_clipSlots.reserve(m_animations.size());
		m_clipSlotNames.reserve(m_animations.size());
		for (const auto& pair : m_animations)
		{
			if (!pair.second) continue;
			if (m_clipSlots.size() >= ClipHandle::INVALID) break;
			const uint16_t slot = static_cast<uint16_t>(m_clipSlots.size());
			m_clipSlots.push_back(pair.second.get());
			m_clipSlotNames.push_back(pair.first);
			m_clipNameToSlot[pair.first] = slot;
		}
		++m_animSetVersion;
	}

	void AnimatorComponent::ResetRootMotionTracking()
	{
		m_hasPrevRootTranslation = false;
		m_targetHasPrevRootTranslation = false;
		m_hasActiveRootMotion = false;
		m_isLockingRootXZ = false;
		m_allowRootXZInertialize = true;
		m_rootBoneLocalDeltaY = 0.0f;
		m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
		m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
		m_prevAnimTime = m_currentAnimation ? m_currentAnimation->GetAnimTime() : 0.0;
		m_targetPrevAnimTime = 0.0;
	}

	void AnimatorComponent::ChangeAnimation(const std::string& name)
	{
		EnsureModelBound();
		DX::AnimationSDKMESH* anim = FindAnimationWithPrefix(name);
		if (anim != nullptr)
		{
			m_currentAnimation = anim;
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			m_inertializer.Reset();
			ResetRootMotionTracking();
			if (m_enableRootMotion && m_currentAnimation)
			{
				const int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetBindTranslation(rootIdx);
				}
			}
			if (SkinnedModelComponent* model = ResolveTargetModel())
			{
				model->MarkSkinningDirty();
			}
		}
	}

	void AnimatorComponent::CrossfadeAnimationInternal(
		DX::AnimationSDKMESH* requestedAnim,
		float duration,
		bool forceRestart
	)
	{
		if (!requestedAnim) return;

		if (m_currentAnimation == nullptr || duration <= 0.0001f)
		{
			m_currentAnimation = requestedAnim;
			m_currentAnimation->SetLooping(!forceRestart);
			if (forceRestart)
			{
				m_currentAnimation->SetAnimTime(0.0f);
			}
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			m_inertializer.Reset();
			ResetRootMotionTracking();
			if (m_enableRootMotion && m_currentAnimation)
			{
				const int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetBindTranslation(rootIdx);
				}
			}
			if (SkinnedModelComponent* model = ResolveTargetModel())
			{
				model->MarkSkinningDirty();
			}
			return;
		}

		if (m_currentAnimation == requestedAnim)
		{
			if (!m_isBlending && !forceRestart) return;
			if (m_isBlending && m_targetAnimation == requestedAnim && !forceRestart) return;
		}
		else if (m_isBlending && m_targetAnimation == requestedAnim && !forceRestart)
		{
			return;
		}

		if (m_useInertialization)
		{
			m_currentAnimation = requestedAnim;
			m_currentAnimation->SetLooping(!forceRestart);
			if (forceRestart)
			{
				m_currentAnimation->SetAnimTime(0.0);
			}
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			m_prevAnimTime = std::max(0.0, m_currentAnimation->GetAnimTime());
			m_hasPrevRootTranslation = true;
			m_targetHasPrevRootTranslation = false;
			m_targetPrevAnimTime = 0.0;
			if (m_enableRootMotion && m_currentAnimation)
			{
				const int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetBindTranslation(rootIdx);
				}
			}
			m_inertializer.RequestTransition(duration);
			if (SkinnedModelComponent* model = ResolveTargetModel())
			{
				model->MarkSkinningDirty();
			}
			return;
		}

		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const bool useSnapshot = m_isBlending || (m_currentAnimation == requestedAnim);
		if (targetModel && targetModel->GetModel() && useSnapshot)
		{
			CaptureFinalPoseSnapshot(m_snapshotPose);
		}

		m_isBlending = true;
		m_blendFromSnapshot = useSnapshot;
		m_blendTimer = 0.0f;
		m_blendDuration = duration;
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}

		m_targetAnimation = requestedAnim;
		m_targetAnimation->SetLooping(!forceRestart);
		if (forceRestart)
		{
			m_targetAnimation->SetAnimTime(0.0f);
		}

		m_targetHasPrevRootTranslation = false;
		m_targetPrevAnimTime = m_targetAnimation->GetAnimTime();
		if (m_enableRootMotion && m_targetAnimation)
		{
			const int rootIdx = GetRootBoneIndex();
			if (rootIdx >= 0)
			{
				m_targetInitialRootTranslation = m_targetAnimation->GetBindTranslation(rootIdx);
			}
		}
	}

	void AnimatorComponent::CrossfadeAnimation(const std::string& name, float duration, bool forceRestart)
	{
		EnsureModelBound();
		DX::AnimationSDKMESH* anim = FindAnimationWithPrefix(name);
		if (anim == nullptr) return;
		CrossfadeAnimationInternal(anim, duration, forceRestart);
	}

	void AnimatorComponent::CrossfadeAnimation(ClipHandle handle, float duration, bool forceRestart)
	{
		if (!handle.IsValid() || handle.version != m_animSetVersion) return;
		if (handle.index >= m_clipSlots.size()) return;
		CrossfadeAnimationInternal(m_clipSlots[handle.index], duration, forceRestart);
	}

	void AnimatorComponent::ApplyPoseSourceCommand(const PoseSourceCommand& command)
	{
		if (!command.hasCommand || !command.clip.IsValid()) return;
		if (command.clip.version != m_animSetVersion) return;
		if (command.clip.index >= m_clipSlots.size()) return;

		DX::AnimationSDKMESH* requestedAnim = m_clipSlots[command.clip.index];
		if (!requestedAnim) return;

		if (command.seekTime >= 0.0f)
		{
			const bool clipChanged = (m_currentAnimation != requestedAnim);
			m_currentAnimation = requestedAnim;
			m_currentAnimation->SetLooping(command.looping);
			m_currentAnimation->SetAnimTime(static_cast<double>(command.seekTime));
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			m_prevAnimTime = std::max(0.0, m_currentAnimation->GetAnimTime());
			m_hasPrevRootTranslation = true;
			m_targetHasPrevRootTranslation = false;
			m_targetPrevAnimTime = 0.0;
			if (m_enableRootMotion && m_currentAnimation)
			{
				const int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetBindTranslation(rootIdx);
				}
			}
			if (m_useInertialization && (clipChanged || command.blendDuration > 0.0001f))
			{
				m_inertializer.RequestTransition(command.blendDuration > 0.0f ? command.blendDuration : 0.14f);
			}
			if (SkinnedModelComponent* model = ResolveTargetModel())
			{
				model->MarkSkinningDirty();
			}
			return;
		}

		CrossfadeAnimationInternal(requestedAnim, command.blendDuration, command.forceRestart);
	}

	bool AnimatorComponent::HasAnimation(const std::string& name) const
	{
		return FindAnimationWithPrefix(name) != nullptr;
	}

	float AnimatorComponent::GetAnimationDuration(const std::string& name) const
	{
		if (const DX::AnimationSDKMESH* anim = FindAnimationWithPrefix(name))
		{
			return static_cast<float>(anim->GetEndTime());
		}
		return 0.0f;
	}

	float AnimatorComponent::GetCurrentAnimationDuration() const
	{
		return m_currentAnimation ? static_cast<float>(m_currentAnimation->GetEndTime()) : 0.0f;
	}

	float AnimatorComponent::GetCurrentAnimationTime() const
	{
		return m_currentAnimation ? static_cast<float>(m_currentAnimation->GetAnimTime()) : 0.0f;
	}

	bool AnimatorComponent::IsCurrentAnimationLooping() const
	{
		return m_currentAnimation ? m_currentAnimation->IsLooping() : true;
	}

	ClipHandle AnimatorComponent::GetClipHandle(const std::string& name) const
	{
		std::string resolvedName;
		if (FindAnimationWithPrefix(name, &resolvedName) == nullptr) return ClipHandle{};
		const auto it = m_clipNameToSlot.find(resolvedName);
		if (it == m_clipNameToSlot.end()) return ClipHandle{};
		return ClipHandle{ it->second, m_animSetVersion };
	}

	std::string AnimatorComponent::GetClipName(ClipHandle handle) const
	{
		if (!handle.IsValid() || handle.version != m_animSetVersion) return {};
		if (handle.index >= m_clipSlotNames.size()) return {};
		return m_clipSlotNames[handle.index];
	}

	ClipHandle AnimatorComponent::GetCurrentClipHandle() const
	{
		if (!m_currentAnimation) return ClipHandle{};
		for (size_t i = 0; i < m_clipSlots.size(); ++i)
		{
			if (m_clipSlots[i] == m_currentAnimation)
			{
				return ClipHandle{ static_cast<uint16_t>(i), m_animSetVersion };
			}
		}
		return ClipHandle{};
	}

	float AnimatorComponent::GetClipDuration(ClipHandle handle) const
	{
		if (!handle.IsValid() || handle.version != m_animSetVersion) return 0.0f;
		if (handle.index >= m_clipSlots.size()) return 0.0f;
		const DX::AnimationSDKMESH* anim = m_clipSlots[handle.index];
		return anim ? static_cast<float>(anim->GetEndTime()) : 0.0f;
	}

	bool AnimatorComponent::SampleClipLocalTRS(
		ClipHandle handle,
		double time,
		bool looping,
		AnimationPose& outPose
	) const
	{
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty()) return false;
		if (!handle.IsValid() || handle.version != m_animSetVersion) return false;
		if (handle.index >= m_clipSlots.size()) return false;
		const DX::AnimationSDKMESH* anim = m_clipSlots[handle.index];
		if (!anim) return false;

		const size_t boneCount = rawModel->bones.size();
		if (outPose.BoneCount() != boneCount)
		{
			outPose.Resize(boneCount);
		}
		anim->SampleLocalTRSAtTime(*rawModel, time, looping, boneCount, outPose.localBones.data());
		return true;
	}

	bool AnimatorComponent::GetClipRootTranslationAtTime(
		ClipHandle handle,
		double time,
		DirectX::SimpleMath::Vector3& outPos
	) const
	{
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty()) return false;
		if (!handle.IsValid() || handle.version != m_animSetVersion) return false;
		if (handle.index >= m_clipSlots.size()) return false;
		const DX::AnimationSDKMESH* anim = m_clipSlots[handle.index];
		if (!anim) return false;

		const int rootIdx = GetRootBoneIndex();
		if (rootIdx < 0) return false;

		outPos = anim->GetRootTranslationAtTime(rootIdx, time);
		return true;
	}

	bool AnimatorComponent::GetClipRootRotationAtTime(
		ClipHandle handle,
		double time,
		DirectX::SimpleMath::Quaternion& outRot
	) const
	{
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty()) return false;
		if (!handle.IsValid() || handle.version != m_animSetVersion) return false;
		if (handle.index >= m_clipSlots.size()) return false;
		const DX::AnimationSDKMESH* anim = m_clipSlots[handle.index];
		if (!anim) return false;

		const int rootIdx = GetRootBoneIndex();
		if (rootIdx < 0) return false;

		outRot = anim->GetRootRotationAtTime(rootIdx, time);
		return true;
	}

	MaskHandle AnimatorComponent::RegisterBoneMask(const std::string& name, const BoneMaskAsset& mask)
	{
		if (name.empty()) return MaskHandle{};
		const auto it = m_maskNameToSlot.find(name);
		if (it != m_maskNameToSlot.end())
		{
			m_boneMasks[it->second] = mask;
			m_boneMasks[it->second].name = name;
			return MaskHandle{ it->second, m_maskVersion };
		}
		if (m_boneMasks.size() >= MaskHandle::INVALID) return MaskHandle{};
		const uint16_t slot = static_cast<uint16_t>(m_boneMasks.size());
		m_boneMasks.push_back(mask);
		m_boneMasks.back().name = name;
		m_maskNameToSlot[name] = slot;
		return MaskHandle{ slot, m_maskVersion };
	}

	MaskHandle AnimatorComponent::RegisterSubtreeBoneMask(
		const std::string& name,
		int rootBoneIndex,
		float weight
	)
	{
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty()) return MaskHandle{};

		const std::vector<int>& parents = targetModel->GetParentBoneIndices();
		if (parents.size() != rawModel->bones.size()) return MaskHandle{};

		const BoneMaskAsset mask = BoneMaskAsset::BuildFromSubtreeIndices(
			name,
			rawModel->bones.size(),
			parents.data(),
			rootBoneIndex,
			weight
		);
		return RegisterBoneMask(name, mask);
	}

	MaskHandle AnimatorComponent::GetMaskHandle(const std::string& name) const
	{
		const auto it = m_maskNameToSlot.find(name);
		if (it == m_maskNameToSlot.end()) return MaskHandle{};
		return MaskHandle{ it->second, m_maskVersion };
	}

	const BoneMaskAsset* AnimatorComponent::ResolveBoneMask(MaskHandle handle) const
	{
		if (!handle.IsValid() || handle.version != m_maskVersion) return nullptr;
		if (handle.index >= m_boneMasks.size()) return nullptr;
		return &m_boneMasks[handle.index];
	}

	void AnimatorComponent::SetUseInertialization(bool enable)
	{
		if (m_useInertialization == enable) return;
		m_useInertialization = enable;
		m_inertializer.Reset();
		if (enable && m_isBlending && m_targetAnimation != nullptr)
		{
			m_currentAnimation = m_targetAnimation;
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
		}
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}
	}

	void AnimatorComponent::BuildSubtreeMaskAsset(
		HumanoidBone splitBone,
		const std::string& maskAssetName,
		BoneMaskAsset& outMask
	) const
	{
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty())
		{
			outMask.name = maskAssetName;
			outMask.boneWeights.clear();
			return;
		}

		const std::wstring& rootName = targetModel->GetSkeletonProfile().GetBone(splitBone);
		int splitIdx = -1;
		for (size_t i = 0; i < rawModel->bones.size(); ++i)
		{
			if (_wcsicmp(rawModel->bones[i].name.c_str(), rootName.c_str()) == 0)
			{
				splitIdx = static_cast<int>(i);
				break;
			}
		}

		const std::vector<int>& parents = targetModel->GetParentBoneIndices();
		std::vector<int> fallbackParents;
		const int* parentPtr = nullptr;
		if (parents.size() == rawModel->bones.size())
		{
			parentPtr = parents.data();
		}
		else
		{
			fallbackParents.resize(rawModel->bones.size(), -1);
			for (size_t i = 0; i < rawModel->bones.size(); ++i)
			{
				fallbackParents[i] = rawModel->bones[i].parentIndex;
			}
			parentPtr = fallbackParents.data();
		}

		outMask = BoneMaskAsset::BuildFromSubtreeIndices(
			maskAssetName,
			rawModel->bones.size(),
			parentPtr,
			splitIdx,
			1.0f
		);
	}

	void AnimatorComponent::BuildStanceMaskAsset(
		HumanoidBone splitBone,
		bool featherSpine,
		const std::string& maskAssetName,
		BoneMaskAsset& outMask
	) const
	{
		BuildSubtreeMaskAsset(splitBone, maskAssetName, outMask);
		if (!featherSpine || splitBone != HumanoidBone::Spine || outMask.boneWeights.empty())
		{
			return;
		}
		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!rawModel || rawModel->bones.empty())
		{
			return;
		}
		const size_t boneCount = std::min(rawModel->bones.size(), outMask.boneWeights.size());
		const SkeletonProfile& skel = targetModel->GetSkeletonProfile();
		auto setBoneWeight = [&](HumanoidBone bone, float weight)
		{
			const int idx = targetModel->GetBoneIndexConst(skel.GetBone(bone));
			if (idx >= 0 && static_cast<size_t>(idx) < boneCount)
			{
				outMask.boneWeights[static_cast<size_t>(idx)] = weight;
			}
		};
		// Taper influence up the spine so base locomotion keeps natural torso lean while shoulders and arms lock 100%.
		setBoneWeight(HumanoidBone::Spine, 0.15f);
		setBoneWeight(HumanoidBone::Spine1, 0.35f);
		setBoneWeight(HumanoidBone::Spine2, 0.60f);

		// Keep neck, head, and head descendants mostly following base locomotion turn and bounce.
		int headRootIdx = targetModel->GetBoneIndexConst(skel.GetBone(HumanoidBone::Neck));
		if (headRootIdx < 0)
		{
			headRootIdx = targetModel->GetBoneIndexConst(skel.GetBone(HumanoidBone::Head));
		}
		if (headRootIdx >= 0 && static_cast<size_t>(headRootIdx) < boneCount)
		{
			const std::vector<int>& parents = targetModel->GetParentBoneIndices();
			const bool useCachedParents = (parents.size() == rawModel->bones.size());
			for (size_t i = 0; i < boneCount; ++i)
			{
				int curr = static_cast<int>(i);
				while (curr >= 0 && static_cast<size_t>(curr) < rawModel->bones.size())
				{
					if (curr == headRootIdx)
					{
						outMask.boneWeights[i] = 0.15f;
						break;
					}
					curr = useCachedParents ? parents[static_cast<size_t>(curr)] : rawModel->bones[static_cast<size_t>(curr)].parentIndex;
				}
			}
		}
	}

	void AnimatorComponent::RebuildOverlayMask(HumanoidBone splitBone)
	{
		m_overlaySplitBone = splitBone;
		m_overlayMaskDirty = false;
		BuildSubtreeMaskAsset(splitBone, "OverlayMask", m_overlayMaskAsset);
	}

	void AnimatorComponent::SetOverlayAnimation(
		const std::string& name,
		float blendDuration,
		bool looping,
		HumanoidBone splitBone,
		bool forceRestart
	)
	{
		EnsureModelBound();
		DX::AnimationSDKMESH* requested = FindAnimationWithPrefix(name);
		if (requested == nullptr)
		{
			ClearOverlayAnimation(blendDuration);
			return;
		}
		if (m_overlayActive && m_overlayAnimation == requested && m_overlaySplitBone == splitBone && !forceRestart)
		{
			requested->SetLooping(looping);
			return;
		}

		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (splitBone != m_overlaySplitBone || m_overlayMaskDirty || (rawModel && m_overlayMaskAsset.boneWeights.size() != rawModel->bones.size()))
		{
			RebuildOverlayMask(splitBone);
		}

		if (rawModel && blendDuration > 0.0001f)
		{
			CaptureFinalPoseSnapshot(m_overlaySnapshotPose);
		}

		m_overlayAnimation = requested;
		m_overlayAnimationName = name;
		m_overlayActive = true;
		m_overlayWeight = 1.0f;
		requested->SetLooping(looping);
		if (forceRestart || !looping)
		{
			requested->SetAnimTime(0.0);
		}

		if (blendDuration > 0.0001f)
		{
			m_overlayHasBlend = true;
			m_overlayBlendTimer = 0.0f;
			m_overlayBlendDuration = blendDuration;
		}
		else
		{
			m_overlayHasBlend = false;
		}
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}
	}

	void AnimatorComponent::ClearOverlayAnimation(float blendDuration)
	{
		if (!m_overlayActive && m_overlayWeight <= 0.001f)
		{
			m_overlayAnimation = nullptr;
			m_overlayAnimationName.clear();
			m_overlayHasBlend = false;
			return;
		}

		const SkinnedModelComponent* targetModel = ResolveTargetModel();
		const DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (blendDuration <= 0.0001f || !rawModel)
		{
			m_overlayActive = false;
			m_overlayHasBlend = false;
			m_overlayWeight = 0.0f;
			m_overlayAnimation = nullptr;
			m_overlayAnimationName.clear();
			if (SkinnedModelComponent* model = ResolveTargetModel())
			{
				model->MarkSkinningDirty();
			}
			return;
		}

		if (m_overlayActive)
		{
			CaptureFinalPoseSnapshot(m_overlaySnapshotPose);
			m_overlayActive = false;
			m_overlayHasBlend = true;
			m_overlayBlendTimer = 0.0f;
			m_overlayBlendDuration = blendDuration;
			m_overlayWeight = 1.0f;
		}
		else
		{
			m_overlayBlendDuration = blendDuration;
		}
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}
	}

	void AnimatorComponent::SetAdditiveAnimation(
		const std::string& name,
		float weight,
		bool looping,
		const std::string& maskName,
		bool rotationOnlyChildren
	)
	{
		EnsureModelBound();
		if (weight <= 0.0001f)
		{
			ClearAdditiveAnimation();
			return;
		}

		DX::AnimationSDKMESH* requested = FindAnimationWithPrefix(name);
		if (requested == nullptr)
		{
			ClearAdditiveAnimation();
			return;
		}

		DX::AnimationSDKMESH* prev = m_additiveAnimation;
		m_additiveAnimation = requested;
		m_additiveAnimationName = name;
		m_additiveWeight = std::clamp(weight, 0.0f, 1.0f);
		m_additiveMaskHandle = maskName.empty() ? MaskHandle{} : GetMaskHandle(maskName);
		m_additiveRotationOnlyChildren = rotationOnlyChildren;
		m_additiveAnimation->SetLooping(looping);
		if (prev != m_additiveAnimation && !looping)
		{
			m_additiveAnimation->SetAnimTime(0.0);
		}
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}
	}

	void AnimatorComponent::ClearAdditiveAnimation()
	{
		if (m_additiveAnimation == nullptr && m_additiveWeight <= 0.0001f) return;
		m_additiveAnimation = nullptr;
		m_additiveAnimationName.clear();
		m_additiveMaskHandle = MaskHandle{};
		m_additiveWeight = 0.0f;
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}
	}

	DX::AnimationSDKMESH* AnimatorComponent::FindAnimationWithPrefix(
		const std::string& name,
		std::string* outResolvedName
	) const
	{
		if (name.empty()) return nullptr;
		// Check prefix variant first so weapon/mode prefixes override shared clip names cleanly.
		if (!m_animPrefix.empty())
		{
			const std::string prefixed = m_animPrefix + name;
			auto pIt = m_animations.find(prefixed);
			if (pIt != m_animations.end() && pIt->second)
			{
				if (outResolvedName) *outResolvedName = prefixed;
				return pIt->second.get();
			}
		}
		auto it = m_animations.find(name);
		if (it != m_animations.end() && it->second)
		{
			if (outResolvedName) *outResolvedName = name;
			return it->second.get();
		}
		return nullptr;
	}

	void AnimatorComponent::SetAnimPrefix(const std::string& prefix)
	{
		if (m_animPrefix == prefix) return;
		m_animPrefix = prefix;
		for (auto& layer : m_poseLayers)
		{
			layer.clip = FindAnimationWithPrefix(layer.clipName);
			layer.prevClip = nullptr;
			layer.clipBlendTimer = 0.0f;
			layer.clipBlendDuration = 0.0f;
		}
	}

	void AnimatorComponent::SetPoseLayer(
		const std::string& layerName,
		const std::string& clipName,
		float targetWeight,
		float blendDuration,
		bool looping,
		HumanoidBone splitBone,
		int priority,
		bool isAdditive,
		bool forceRestart,
		const std::string& maskName,
		bool rotationOnlyChildren
	)
	{
		EnsureModelBound();
		if (layerName.empty()) return;
		DX::AnimationSDKMESH* resolvedClip = FindAnimationWithPrefix(clipName);
		if (resolvedClip == nullptr || targetWeight <= 0.0001f)
		{
			ClearPoseLayer(layerName, blendDuration);
			return;
		}

		const float safeWeight = std::clamp(targetWeight, 0.0f, 1.0f);
		const float blendSpeed = (blendDuration > 0.0001f) ? (1.0f / blendDuration) : 1000.0f;

		for (auto& existing : m_poseLayers)
		{
			if (existing.layerName == layerName)
			{
				const bool clipChanged = (existing.clip != resolvedClip);
				const bool maskChanged = (existing.splitBone != splitBone) || (existing.maskName != maskName);
				if (clipChanged)
				{
					// Snapshot outgoing clip so the layer smoothly crossfades instead of snapping on switch.
					if (blendDuration > 0.0001f && existing.clip != nullptr && existing.currentWeight > 0.001f)
					{
						existing.prevClip = existing.clip;
						existing.prevPlaybackTime = existing.playbackTime;
						existing.prevLooping = existing.looping;
						existing.prevFreezePlayback = existing.freezePlayback;
						existing.prevFrozenTime = existing.frozenTime;
						existing.clipBlendTimer = 0.0f;
						existing.clipBlendDuration = blendDuration;
					}
					else
					{
						existing.prevClip = nullptr;
						existing.clipBlendTimer = 0.0f;
						existing.clipBlendDuration = 0.0f;
					}
				}
				existing.clipName = clipName;
				existing.clip = resolvedClip;
				existing.looping = looping;
				existing.isAdditive = isAdditive;
				existing.rotationOnlyChildren = rotationOnlyChildren;
				existing.targetWeight = safeWeight;
				existing.blendSpeed = blendSpeed;
				if (blendDuration <= 0.0001f)
				{
					existing.currentWeight = safeWeight;
				}
				if (maskChanged)
				{
					existing.splitBone = splitBone;
					existing.maskName = maskName;
					existing.maskDirty = true;
				}
				if (clipChanged || forceRestart)
				{
					existing.playbackTime = 0.0;
					if (forceRestart && !clipChanged)
					{
						existing.prevClip = nullptr;
						existing.clipBlendTimer = 0.0f;
						existing.clipBlendDuration = 0.0f;
					}
				}
				if (existing.priority != priority)
				{
					existing.priority = priority;
					std::sort(m_poseLayers.begin(), m_poseLayers.end(), [](const PoseLayer& a, const PoseLayer& b)
					{
						return a.priority < b.priority;
					});
				}
				if (SkinnedModelComponent* model = ResolveTargetModel())
				{
					model->MarkSkinningDirty();
				}
				return;
			}
		}

		PoseLayer added;
		added.layerName = layerName;
		added.clipName = clipName;
		added.clip = resolvedClip;
		added.splitBone = splitBone;
		added.maskName = maskName;
		added.maskDirty = true;
		added.looping = looping;
		added.isAdditive = isAdditive;
		added.rotationOnlyChildren = rotationOnlyChildren;
		added.priority = priority;
		added.targetWeight = safeWeight;
		added.blendSpeed = blendSpeed;
		added.currentWeight = (blendDuration <= 0.0001f) ? safeWeight : 0.0f;
		added.playbackTime = 0.0;
		m_poseLayers.push_back(std::move(added));
		std::sort(m_poseLayers.begin(), m_poseLayers.end(), [](const PoseLayer& a, const PoseLayer& b)
		{
			return a.priority < b.priority;
		});
		if (SkinnedModelComponent* model = ResolveTargetModel())
		{
			model->MarkSkinningDirty();
		}
	}

	void AnimatorComponent::ClearPoseLayer(const std::string& layerName, float blendDuration)
	{
		for (size_t i = 0; i < m_poseLayers.size(); ++i)
		{
			if (m_poseLayers[i].layerName == layerName)
			{
				if (blendDuration <= 0.0001f)
				{
					m_poseLayers.erase(m_poseLayers.begin() + static_cast<ptrdiff_t>(i));
				}
				else
				{
					m_poseLayers[i].targetWeight = 0.0f;
					m_poseLayers[i].blendSpeed = 1.0f / blendDuration;
				}
				if (SkinnedModelComponent* model = ResolveTargetModel())
				{
					model->MarkSkinningDirty();
				}
				return;
			}
		}
	}

	void AnimatorComponent::SetPoseLayerWeight(const std::string& layerName, float targetWeight, float blendDuration)
	{
		for (size_t i = 0; i < m_poseLayers.size(); ++i)
		{
			if (m_poseLayers[i].layerName == layerName)
			{
				const float clamped = std::clamp(targetWeight, 0.0f, 1.0f);
				m_poseLayers[i].targetWeight = clamped;
				m_poseLayers[i].blendSpeed = (blendDuration > 0.0001f) ? (1.0f / blendDuration) : 1000.0f;
				if (blendDuration <= 0.0001f)
				{
					m_poseLayers[i].currentWeight = clamped;
					if (clamped <= 0.0001f)
					{
						m_poseLayers.erase(m_poseLayers.begin() + static_cast<ptrdiff_t>(i));
					}
				}
				if (SkinnedModelComponent* model = ResolveTargetModel())
				{
					model->MarkSkinningDirty();
				}
				return;
			}
		}
	}

	void AnimatorComponent::SetPoseLayerBoneOffsets(const std::string& layerName, const std::vector<BoneRotationOffset>& offsets)
	{
		for (auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (layer.boneOffsets != offsets)
				{
					layer.boneOffsets = offsets;
					if (SkinnedModelComponent* model = ResolveTargetModel())
					{
						model->MarkSkinningDirty();
					}
				}
				return;
			}
		}
	}

	void AnimatorComponent::SetPoseLayerBlendOptions(
		const std::string& layerName,
		float meshSpaceWeight,
		bool freezePlayback,
		double frozenTime,
		float meshSpaceMaxTwistDeg,
		bool stabilizeHeadInMeshSpace
	)
	{
		for (auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				const float clampedMesh = std::clamp(meshSpaceWeight, 0.0f, 1.0f);
				const double clampedFrozen = std::max(0.0, frozenTime);
				const float clampedTwist = std::max(0.0f, meshSpaceMaxTwistDeg);
				if (std::abs(layer.meshSpaceWeight - clampedMesh) > 0.0001f ||
					layer.freezePlayback != freezePlayback ||
					std::abs(layer.frozenTime - clampedFrozen) > 0.0001 ||
					std::abs(layer.meshSpaceMaxTwistDeg - clampedTwist) > 0.01f ||
					layer.stabilizeHeadInMeshSpace != stabilizeHeadInMeshSpace)
				{
					layer.meshSpaceWeight = clampedMesh;
					layer.freezePlayback = freezePlayback;
					layer.frozenTime = clampedFrozen;
					layer.meshSpaceMaxTwistDeg = clampedTwist;
					layer.stabilizeHeadInMeshSpace = stabilizeHeadInMeshSpace;
					if (SkinnedModelComponent* model = ResolveTargetModel())
					{
						model->MarkSkinningDirty();
					}
				}
				return;
			}
		}
	}

	void AnimatorComponent::SetPoseLayerCustomMask(const std::string& layerName, const BoneMaskAsset& mask)
	{
		for (auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (!layer.useCustomMask || layer.maskAsset.boneWeights != mask.boneWeights)
				{
					layer.useCustomMask = true;
					layer.maskAsset = mask;
					layer.maskDirty = false;
					if (SkinnedModelComponent* model = ResolveTargetModel())
					{
						model->MarkSkinningDirty();
					}
				}
				return;
			}
		}
	}

	void AnimatorComponent::ClearPoseLayerCustomMask(const std::string& layerName)
	{
		for (auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (layer.useCustomMask)
				{
					layer.useCustomMask = false;
					layer.maskDirty = true;
					if (SkinnedModelComponent* model = ResolveTargetModel())
					{
						model->MarkSkinningDirty();
					}
				}
				return;
			}
		}
	}

	bool AnimatorComponent::HasActivePoseLayer(const std::string& layerName) const
	{
		for (const auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				return layer.targetWeight > 0.0001f || layer.currentWeight > 0.0001f;
			}
		}
		return false;
	}

	float AnimatorComponent::GetPoseLayerNormalizedTime(const std::string& layerName) const
	{
		for (const auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (!layer.clip) return 1.0f;
				const double endTime = layer.clip->GetEndTime();
				if (endTime <= 0.0001) return 1.0f;
				return std::clamp(static_cast<float>(layer.playbackTime / endTime), 0.0f, 1.0f);
			}
		}
		return 1.0f;
	}

	bool AnimatorComponent::IsPoseLayerFinished(const std::string& layerName) const
	{
		for (const auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (!layer.clip) return true;
				if (layer.looping) return false;
				return layer.playbackTime >= (layer.clip->GetEndTime() - 0.001);
			}
		}
		return true;
	}

	bool AnimatorComponent::IsCurrentClipRootMotionDriven() const
	{
		return m_enableRootMotion &&
			(m_isLockingRootXZ || (m_currentAnimation != nullptr && ShouldLockAndExtractRootMotion(m_currentAnimation)));
	}

	void AnimatorComponent::SetActiveStance(const std::string& profileId)
	{
		if (m_activeStanceProfileId == profileId) return;
		m_activeStanceProfileId = profileId;
		if (profileId.empty() || FindStanceProfile(profileId) == nullptr)
		{
			ClearPoseLayer("WeaponStance", 0.14f);
		}
	}

	void AnimatorComponent::AddOrUpdateStanceProfile(const StancePoseProfile& profile)
	{
		if (profile.id.empty()) return;
		for (auto& existing : m_stanceProfiles)
		{
			if (existing.id == profile.id)
			{
				existing = profile;
				return;
			}
		}
		m_stanceProfiles.push_back(profile);
	}

	const StancePoseProfile* AnimatorComponent::FindStanceProfile(const std::string& id) const
	{
		if (id.empty()) return nullptr;
		for (const auto& profile : m_stanceProfiles)
		{
			if (profile.id == id) return &profile;
		}
		return nullptr;
	}

	StancePoseProfile* AnimatorComponent::FindStanceProfileMutable(const std::string& id)
	{
		if (id.empty()) return nullptr;
		for (auto& profile : m_stanceProfiles)
		{
			if (profile.id == id) return &profile;
		}
		return nullptr;
	}

	bool AnimatorComponent::RemoveStanceProfile(const std::string& id)
	{
		for (size_t i = 0; i < m_stanceProfiles.size(); ++i)
		{
			if (m_stanceProfiles[i].id == id)
			{
				m_stanceProfiles.erase(m_stanceProfiles.begin() + static_cast<ptrdiff_t>(i));
				if (m_activeStanceProfileId == id)
				{
					m_activeStanceProfileId.clear();
					ClearPoseLayer("WeaponStance", 0.14f);
				}
				return true;
			}
		}
		return false;
	}

	size_t AnimatorComponent::SaveLinkedStanceProfiles() const
	{
		size_t savedCount = 0;
		for (const StancePoseProfile& prof : m_stanceProfiles)
		{
			if (prof.assetPath.empty()) continue;
			if (SaveStanceProfileToFile(prof, prof.assetPath))
			{
				++savedCount;
			}
		}
		return savedCount;
	}

	size_t AnimatorComponent::SaveAllLinkedStanceProfiles(ActorManager& actorManager)
	{
		size_t savedCount = 0;
		for (const auto& pair : actorManager.GetAllActors())
		{
			if (!pair.second) continue;
			if (auto* anim = pair.second->GetComponent<AnimatorComponent>())
			{
				savedCount += anim->SaveLinkedStanceProfiles();
			}
		}
		return savedCount;
	}

	nlohmann::json AnimatorComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();

		// Playback & AnimSet configuration.
		data["EnableRootMotion"] = m_enableRootMotion;
		data["RootMotionExtractY"] = m_rootMotionExtractY;
		data["RootMotionMinSpeed"] = m_rootMotionMinSpeed;
		data["RootBoneName"] = StringUtils::ToString(m_rootBoneName);
		data["UseInertialization"] = m_useInertialization;
		data["BaseAnimSetPath"] = m_baseAnimSetPath;
		data["AnimPrefix"] = m_animPrefix;
		data["TranslationRetargetMode"] = static_cast<int>(m_translationRetargetMode);

		nlohmann::json animsArray = nlohmann::json::array();
		for (const auto& pair : m_animationPaths)
		{
			// Save only actor overrides absent from or differing from the base AnimSet.
			auto baseIt = m_baseAnimationPaths.find(pair.first);
			if (baseIt != m_baseAnimationPaths.end() && baseIt->second == pair.second)
			{
				continue;
			}
			nlohmann::json animData;
			animData["Name"] = pair.first;
			animData["Path"] = StringUtils::ToString(pair.second);
			animsArray.push_back(animData);
		}
		data["Animations"] = animsArray;

		// Stance profiles & active selection.
		data["ActiveStanceProfileId"] = m_activeStanceProfileId;
		nlohmann::json stancesArray = nlohmann::json::array();
		for (const auto& prof : m_stanceProfiles)
		{
			stancesArray.push_back(StancePoseProfileToJson(prof));
		}
		data["StanceProfiles"] = stancesArray;

		// Locomotion & IPoseSource settings.
		data["PoseSourceType"] = (m_poseSourceType == PoseSourceType::MotionMatching) ? "MotionMatching" : "Directional";
		data["LocomotionDriven"] = m_locomotionDriven;
		data["AutoPredictTrajectory"] = m_autoPredictTrajectory;
		data["TrajectoryResponsiveness"] = m_trajectoryResponsiveness;
		data["DefaultBlendDuration"] = m_defaultBlendDuration;

		if (auto* directional = GetDirectionalPoseSource())
		{
			const DirectionalLocomotionConfig& cfg = directional->GetConfig();
			nlohmann::json dirJson;
			dirJson["IdleClip"] = cfg.idleClip;
			dirJson["WalkFallbackClip"] = cfg.walkFallbackClip;
			dirJson["WalkClips"] = { cfg.walkClips[0], cfg.walkClips[1], cfg.walkClips[2], cfg.walkClips[3] };
			dirJson["RunClips"] = { cfg.runClips[0], cfg.runClips[1], cfg.runClips[2], cfg.runClips[3] };
			dirJson["SprintTag"] = cfg.sprintTag;
			dirJson["StrafeTag"] = cfg.strafeTag;
			dirJson["MoveSpeedThreshold"] = cfg.moveSpeedThreshold;
			dirJson["BlendDuration"] = cfg.blendDuration;
			data["DirectionalConfig"] = dirJson;
		}
		else if (auto* motionMatching = GetMotionMatchingPoseSource())
		{
			const MotionMatchingConfig& cfg = motionMatching->GetConfig();
			nlohmann::json mmJson;
			mmJson["MotionSetPath"] = cfg.motionSetPath;
			mmJson["FeatureBoneA"] = StringUtils::ToString(cfg.featureBoneAName);
			mmJson["FeatureBoneB"] = StringUtils::ToString(cfg.featureBoneBName);
			mmJson["SampleRateHz"] = cfg.sampleRateHz;
			mmJson["SearchInterval"] = cfg.searchInterval;
			mmJson["BlendDuration"] = cfg.blendDuration;
			mmJson["ContinuingPoseCostBias"] = cfg.continuingPoseCostBias;
			mmJson["MinSameClipJumpDelta"] = cfg.minSameClipJumpDelta;
			mmJson["DefaultWalkSpeed"] = cfg.defaultWalkSpeed;
			mmJson["DefaultRunSpeed"] = cfg.defaultRunSpeed;
			mmJson["PastTrajectoryPositionWeight"] = cfg.pastTrajectoryPositionWeight;
			mmJson["PastTrajectoryFacingWeight"] = cfg.pastTrajectoryFacingWeight;
			mmJson["TrajectoryPositionWeight"] = cfg.trajectoryPositionWeight;
			mmJson["TrajectoryFacingWeight"] = cfg.trajectoryFacingWeight;
			mmJson["RootVelocityWeight"] = cfg.rootVelocityWeight;
			mmJson["BonePositionWeight"] = cfg.bonePositionWeight;
			mmJson["BoneVelocityWeight"] = cfg.boneVelocityWeight;
			mmJson["VelocityChangeTrigger"] = cfg.velocityChangeTrigger;

			if (!cfg.clipEntries.empty())
			{
				nlohmann::json clipsArr = nlohmann::json::array();
				for (const MotionClipEntry& entry : cfg.clipEntries)
				{
					nlohmann::json entryJson;
					entryJson["ClipName"] = entry.clipName;
					entryJson["Tags"] = entry.tags;
					entryJson["FallbackVelocity"] =
					{
						entry.fallbackLocalVelocity.x,
						entry.fallbackLocalVelocity.y,
						entry.fallbackLocalVelocity.z
					};
					entryJson["Looping"] = entry.looping;
					entryJson["CostBias"] = entry.costBias;
					clipsArr.push_back(entryJson);
				}
				mmJson["ClipEntries"] = clipsArr;
			}
			data["MotionMatchingConfig"] = mmJson;
		}
		SerializeProceduralModules(data);
		return data;
	}

	void AnimatorComponent::Deserialize(const nlohmann::json& data)
	{
		// Backwards-compatible auto-migration when legacy IdleVariantComponent or ProceduralAnimationComponent JSON merges onto AnimatorComponent.
		const bool isLegacyIdleOnly = !data.contains("Animations") && !data.contains("BaseAnimSetPath") &&
			(data.contains("BaseIdleClips") || data.contains("IdleBreakClips"));
		if (isLegacyIdleOnly)
		{
			DeserializeLegacyIdleVariant(data);
			return;
		}
		const bool isLegacyIKOnly = !data.contains("Animations") && !data.contains("BaseAnimSetPath") &&
			(data.contains("IKChains") || data.contains("GlobalIKWeight"));
		if (isLegacyIKOnly)
		{
			DeserializeLegacyProceduralIK(data);
			return;
		}

		IComponent::Deserialize(data);
		m_baseAnimSetPath.clear();
		m_baseAnimationPaths.clear();
		m_animationPaths.clear();
		m_stanceProfiles.clear();
		m_translationRetargetMode = DX::TranslationRetargetMode::Animation;

		if (data.contains("EnableRootMotion")) m_enableRootMotion = data["EnableRootMotion"];
		if (data.contains("RootMotionExtractY")) m_rootMotionExtractY = data["RootMotionExtractY"];
		m_rootMotionMinSpeed = std::max(0.0f, data.value("RootMotionMinSpeed", 0.5f));
		if (data.contains("RootBoneName"))
		{
			m_rootBoneName = StringUtils::ToWString(data["RootBoneName"].get<std::string>());
		}
		m_useInertialization = data.value("UseInertialization", true);
		if (data.contains("BaseAnimSetPath"))
		{
			m_baseAnimSetPath = data["BaseAnimSetPath"].get<std::string>();
		}
		m_animPrefix = data.value("AnimPrefix", std::string(""));
		if (data.contains("TranslationRetargetMode"))
		{
			const int modeInt = data["TranslationRetargetMode"].get<int>();
			m_translationRetargetMode = (modeInt == static_cast<int>(DX::TranslationRetargetMode::SkeletonScaledRoot))
				? DX::TranslationRetargetMode::SkeletonScaledRoot
				: DX::TranslationRetargetMode::Animation;
		}
		else if (!m_baseAnimSetPath.empty())
		{
			m_translationRetargetMode = DX::TranslationRetargetMode::SkeletonScaledRoot;
		}
		if (data.contains("Animations") && data["Animations"].is_array())
		{
			for (const auto& animData : data["Animations"])
			{
				if (!animData.is_object() || !animData.contains("Name") || !animData.contains("Path")) continue;
				const std::string name = animData["Name"];
				m_animationPaths[name] = StringUtils::ToWString(animData["Path"].get<std::string>());
			}
		}

		m_activeStanceProfileId = data.value("ActiveStanceProfileId", std::string(""));
		if (data.contains("StanceProfiles") && data["StanceProfiles"].is_array())
		{
			for (const auto& sj : data["StanceProfiles"])
			{
				if (!sj.is_object()) continue;
				StancePoseProfile prof = StancePoseProfileFromJson(sj);
				if (!prof.assetPath.empty())
				{
					// Refresh from linked standalone stance JSON so studio or external edits stay in sync on startup.
					StancePoseProfile diskProf;
					if (LoadStanceProfileFromFile(prof.assetPath, diskProf))
					{
						if (diskProf.id.empty()) diskProf.id = prof.id;
						diskProf.assetPath = NormalizeStanceAssetPath(prof.assetPath);
						prof = std::move(diskProf);
					}
				}
				if (!prof.id.empty())
				{
					AddOrUpdateStanceProfile(prof);
				}
			}
		}

		if (data.contains("PoseSourceType"))
		{
			const std::string typeStr = data["PoseSourceType"].get<std::string>();
			SetPoseSourceType(typeStr == "MotionMatching" ? PoseSourceType::MotionMatching : PoseSourceType::Directional);
		}
		if (data.contains("LocomotionDriven")) m_locomotionDriven = data["LocomotionDriven"];
		if (data.contains("AutoPredictTrajectory")) m_autoPredictTrajectory = data["AutoPredictTrajectory"];
		if (data.contains("TrajectoryResponsiveness")) m_trajectoryResponsiveness = data["TrajectoryResponsiveness"];
		if (data.contains("DefaultBlendDuration")) m_defaultBlendDuration = data["DefaultBlendDuration"];

		if (data.contains("DirectionalConfig") && data["DirectionalConfig"].is_object())
		{
			if (!GetDirectionalPoseSource())
			{
				SetPoseSourceType(PoseSourceType::Directional);
			}
			if (auto* directional = GetDirectionalPoseSource())
			{
				DirectionalLocomotionConfig cfg = directional->GetConfig();
				const nlohmann::json& dirJson = data["DirectionalConfig"];
				if (dirJson.contains("IdleClip")) cfg.idleClip = dirJson["IdleClip"].get<std::string>();
				if (dirJson.contains("WalkFallbackClip")) cfg.walkFallbackClip = dirJson["WalkFallbackClip"].get<std::string>();
				if (dirJson.contains("WalkClips") && dirJson["WalkClips"].is_array())
				{
					for (size_t i = 0; i < 4 && i < dirJson["WalkClips"].size(); ++i)
					{
						cfg.walkClips[i] = dirJson["WalkClips"][i].get<std::string>();
					}
				}
				if (dirJson.contains("RunClips") && dirJson["RunClips"].is_array())
				{
					for (size_t i = 0; i < 4 && i < dirJson["RunClips"].size(); ++i)
					{
						cfg.runClips[i] = dirJson["RunClips"][i].get<std::string>();
					}
				}
				if (dirJson.contains("SprintTag")) cfg.sprintTag = dirJson["SprintTag"].get<std::string>();
				if (dirJson.contains("StrafeTag")) cfg.strafeTag = dirJson["StrafeTag"].get<std::string>();
				if (dirJson.contains("MoveSpeedThreshold")) cfg.moveSpeedThreshold = dirJson["MoveSpeedThreshold"];
				if (dirJson.contains("BlendDuration")) cfg.blendDuration = dirJson["BlendDuration"];
				directional->SetConfig(cfg);
			}
		}
		else if (data.contains("MotionMatchingConfig") && data["MotionMatchingConfig"].is_object())
		{
			if (!GetMotionMatchingPoseSource())
			{
				SetPoseSourceType(PoseSourceType::MotionMatching);
			}
			if (auto* motionMatching = GetMotionMatchingPoseSource())
			{
				MotionMatchingConfig cfg = motionMatching->GetConfig();
				const nlohmann::json& mmJson = data["MotionMatchingConfig"];
				if (mmJson.contains("MotionSetPath") && mmJson["MotionSetPath"].is_string()) cfg.motionSetPath = mmJson["MotionSetPath"].get<std::string>();
				if (mmJson.contains("FeatureBoneA")) cfg.featureBoneAName = StringUtils::ToWString(mmJson["FeatureBoneA"].get<std::string>());
				if (mmJson.contains("FeatureBoneB")) cfg.featureBoneBName = StringUtils::ToWString(mmJson["FeatureBoneB"].get<std::string>());
				if (mmJson.contains("SampleRateHz")) cfg.sampleRateHz = mmJson["SampleRateHz"];
				if (mmJson.contains("SearchInterval")) cfg.searchInterval = mmJson["SearchInterval"];
				if (mmJson.contains("BlendDuration")) cfg.blendDuration = mmJson["BlendDuration"];
				if (mmJson.contains("ContinuingPoseCostBias")) cfg.continuingPoseCostBias = mmJson["ContinuingPoseCostBias"];
				if (mmJson.contains("MinSameClipJumpDelta")) cfg.minSameClipJumpDelta = mmJson["MinSameClipJumpDelta"];
				if (mmJson.contains("DefaultWalkSpeed")) cfg.defaultWalkSpeed = mmJson["DefaultWalkSpeed"];
				if (mmJson.contains("DefaultRunSpeed")) cfg.defaultRunSpeed = mmJson["DefaultRunSpeed"];
				if (mmJson.contains("PastTrajectoryPositionWeight")) cfg.pastTrajectoryPositionWeight = mmJson["PastTrajectoryPositionWeight"];
				if (mmJson.contains("PastTrajectoryFacingWeight")) cfg.pastTrajectoryFacingWeight = mmJson["PastTrajectoryFacingWeight"];
				if (mmJson.contains("TrajectoryPositionWeight")) cfg.trajectoryPositionWeight = mmJson["TrajectoryPositionWeight"];
				if (mmJson.contains("TrajectoryFacingWeight")) cfg.trajectoryFacingWeight = mmJson["TrajectoryFacingWeight"];
				if (mmJson.contains("RootVelocityWeight")) cfg.rootVelocityWeight = mmJson["RootVelocityWeight"];
				if (mmJson.contains("BonePositionWeight")) cfg.bonePositionWeight = mmJson["BonePositionWeight"];
				if (mmJson.contains("BoneVelocityWeight")) cfg.boneVelocityWeight = mmJson["BoneVelocityWeight"];
				if (mmJson.contains("VelocityChangeTrigger")) cfg.velocityChangeTrigger = mmJson["VelocityChangeTrigger"];

				if (mmJson.contains("ClipEntries") && mmJson["ClipEntries"].is_array())
				{
					cfg.clipEntries.clear();
					for (const auto& entryJson : mmJson["ClipEntries"])
					{
						if (!entryJson.is_object()) continue;
						MotionClipEntry entry;
						if (entryJson.contains("ClipName")) entry.clipName = entryJson["ClipName"].get<std::string>();
						if (entryJson.contains("Tags") && entryJson["Tags"].is_array())
						{
							for (const auto& tagVal : entryJson["Tags"])
							{
								entry.tags.push_back(tagVal.get<std::string>());
							}
						}
						if (entryJson.contains("FallbackVelocity") && entryJson["FallbackVelocity"].is_array() && entryJson["FallbackVelocity"].size() >= 3)
						{
							entry.fallbackLocalVelocity.x = entryJson["FallbackVelocity"][0];
							entry.fallbackLocalVelocity.y = entryJson["FallbackVelocity"][1];
							entry.fallbackLocalVelocity.z = entryJson["FallbackVelocity"][2];
						}
						if (entryJson.contains("Looping")) entry.looping = entryJson["Looping"];
						if (entryJson.contains("CostBias")) entry.costBias = entryJson["CostBias"];
						cfg.clipEntries.push_back(std::move(entry));
					}
				}
				motionMatching->SetConfig(cfg);
			}
		}
		DeserializeProceduralModules(data);
	}

	void AnimatorComponent::InitializeAfterDeserialize(GameContext& /*gameContext*/)
	{
		EnsureModelBound();
	}

#if HEIN_WITH_EDITOR
	// Build a normalized Stance JSON path from the profile's linked assetPath or sanitized id.
	static std::string ResolveProfileSavePath(const StancePoseProfile& prof)
	{
		if (!prof.assetPath.empty())
		{
			return NormalizeStanceAssetPath(prof.assetPath);
		}
		std::string safeName = prof.id.empty() ? "StanceProfile" : prof.id;
		for (char& ch : safeName)
		{
			if (ch == '/' || ch == '\\' || ch == ':' || ch == ' ') ch = '_';
		}
		return "Resources/Data/Stances/" + safeName + ".json";
	}

	static bool DrawStanceClipRulesUI(
		StancePoseProfile& prof,
		const StanceClipRule* activeMatchedRule
	)
	{
		bool modified = false;
		// Isolate all rule widget IDs from preceding BoneOffsets loops that also push integer row indices.
		ImGui::PushID("StanceClipRules");
		ImGui::Separator();
		ImGui::TextUnformatted("Clip Exception Rules (Tags / Name Tokens):");
		if (ImGui::SmallButton("+ Add Rule##StanceClipRules"))
		{
			prof.clipRules.push_back(StanceClipRule{});
			modified = true;
		}

		int removeRuleIdx = -1;
		for (size_t ri = 0; ri < prof.clipRules.size(); ++ri)
		{
			StanceClipRule& rule = prof.clipRules[ri];
			ImGui::PushID(static_cast<int>(ri));
			if (activeMatchedRule == &rule)
			{
				ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.45f, 1.0f), "[ACTIVE]");
				ImGui::SameLine();
			}
			ImGui::SetNextItemWidth(160.0f);
			if (ImGui::InputTextWithHint("##Token", "e.g. Pivot, Stop, Roll", &rule.matchTagOrToken))
			{
				modified = true;
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("X##RemoveStanceRule"))
			{
				removeRuleIdx = static_cast<int>(ri);
			}

			ImGui::Indent(12.0f);
			if (ImGui::Checkbox("Set Mesh-Space", &rule.overrideMeshSpace)) modified = true;
			if (rule.overrideMeshSpace)
			{
				ImGui::SameLine();
				if (ImGui::Checkbox("Anti-Swing##RuleMs", &rule.meshSpaceBlend)) modified = true;
			}
			if (ImGui::Checkbox("Set Weight", &rule.overrideWeight)) modified = true;
			if (rule.overrideWeight)
			{
				ImGui::SameLine();
				ImGui::SetNextItemWidth(110.0f);
				if (ImGui::SliderFloat("##RuleW", &rule.weight, 0.0f, 1.0f)) modified = true;
			}
			if (ImGui::Checkbox("Set Freeze", &rule.overrideFreeze)) modified = true;
			if (rule.overrideFreeze)
			{
				ImGui::SameLine();
				if (ImGui::Checkbox("Freeze##RuleFz", &rule.freezeClip)) modified = true;
			}
			if (ImGui::Checkbox("Set Split Bone", &rule.overrideSplitBone)) modified = true;
			if (rule.overrideSplitBone)
			{
				ImGui::SameLine();
				ImGui::SetNextItemWidth(120.0f);
				int rbIdx = static_cast<int>(rule.splitBone);
				if (ImGui::Combo("##RuleSplit", &rbIdx, kHumanoidBoneNames, kHumanoidBoneCount))
				{
					rule.splitBone = static_cast<HumanoidBone>(rbIdx);
					modified = true;
				}
			}
			ImGui::Unindent(12.0f);
			ImGui::PopID();
		}
		if (removeRuleIdx >= 0)
		{
			prof.clipRules.erase(prof.clipRules.begin() + removeRuleIdx);
			modified = true;
		}
		ImGui::PopID();
		return modified;
	}

	void AnimatorComponent::OnInspectorGUI(GameContext& gameContext)
	{
		if (!ImGui::CollapsingHeader("Animator Component", ImGuiTreeNodeFlags_DefaultOpen)) return;

		EnsureModelBound();
		const HWND windowHandle = gameContext.deviceResources.GetWindow();
		bool poseEdited = false;

		if (!m_lastError.empty())
		{
			ImGui::TextColored(ImVec4(1, 0, 0, 1), "%s", m_lastError.c_str());
		}

		bool useInertial = m_useInertialization;
		if (ImGui::Checkbox("Use Inertialization Blending", &useInertial))
		{
			SetUseInertialization(useInertial);
		}
		ImGui::Text("Active Clip: %s (%.2fs / %.2fs)",
			GetCurrentAnimationName().empty() ? "None" : GetCurrentAnimationName().c_str(),
			GetCurrentAnimationTime(),
			GetCurrentAnimationDuration()
		);

		if (ImGui::TreeNode("Root Motion"))
		{
			ImGui::Checkbox("Enable Root Motion", &m_enableRootMotion);
			ImGui::Checkbox("Extract Vertical (Y) Motion", &m_rootMotionExtractY);
			ImGui::DragFloat("Min Root Motion Speed", &m_rootMotionMinSpeed, 0.05f, 0.0f, 10.0f, "%.2f u/s");

			std::string narrowRootBone = StringUtils::ToString(m_rootBoneName);
			if (ImGui::InputText("Root Bone Name", &narrowRootBone))
			{
				m_rootBoneName = StringUtils::ToWString(narrowRootBone);
			}

			const int rootIndex = GetRootBoneIndex();
			const std::string detectedName = GetBoneName(rootIndex);
			ImGui::Text("Detected Root Bone: [%d] %s", rootIndex, detectedName.c_str());
			ImGui::Text("Root Motion Delta: (%.3f, %.3f, %.3f)", m_rootMotionDelta.x, m_rootMotionDelta.y, m_rootMotionDelta.z);
			ImGui::Text("Root XZ Lock: %s", m_isLockingRootXZ ? "Active (Translating)" : "Unlocked (Stationary)");

			if (m_owner != nullptr)
			{
				const std::vector<SkinnedModelComponent*> allModels = m_owner->GetComponents<SkinnedModelComponent>();
				if (allModels.size() <= 1 && ImGui::Button("Toggle Root Motion (Key: M)"))
				{
					m_owner->ToggleSkinnedModel();
				}
			}
			ImGui::TreePop();
		}

		if (ImGui::TreeNode("Clips & AnimSet"))
		{
			if (ImGui::InputText("Base AnimSet Path", &m_baseAnimSetPath))
			{
				ReloadAllAnimations();
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse##AnimSet"))
			{
				const std::wstring file = HEIN::EditorUtils::OpenFileDialog(L"AnimSet JSON\0*.json\0All Files\0*.*\0", windowHandle);
				if (!file.empty())
				{
					SetBaseAnimSetPath(StringUtils::ToString(HEIN::EditorUtils::MakeRelativePath(file)));
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Reload##AnimSet"))
			{
				ReloadAllAnimations();
			}

			int retargetModeInt = static_cast<int>(m_translationRetargetMode);
			const char* retargetModeLabels[] = { "Animation (Raw)", "SkeletonScaledRoot (Proportion-Safe)" };
			if (ImGui::Combo("Translation Retarget", &retargetModeInt, retargetModeLabels, 2))
			{
				SetTranslationRetargetMode(static_cast<DX::TranslationRetargetMode>(retargetModeInt));
			}

			ImGui::Text("Loaded Clips (%zu):", m_animations.size());
			std::string animToRemove;
			for (auto& pair : m_animations)
			{
				const bool isOverride = m_animationPaths.find(pair.first) != m_animationPaths.end();
				const bool isBase = m_baseAnimationPaths.find(pair.first) != m_baseAnimationPaths.end();
				const char* originTag = isOverride ? "[Override]" : (isBase ? "[Base]" : "[Direct]");

				ImGui::PushID(pair.first.c_str());
				if (ImGui::Button("Play"))
				{
					CrossfadeAnimation(pair.first, 0.2f, true);
					poseEdited = true;
				}
				ImGui::SameLine();
				ImGui::Text("%s %s", pair.first.c_str(), originTag);
				ImGui::SameLine();
				if (isOverride || !isBase)
				{
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.2f, 0.2f, 0.8f));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.9f, 0.3f, 0.3f, 1.0f));
					if (ImGui::Button(isOverride && isBase ? "Revert" : "Remove"))
					{
						animToRemove = pair.first;
					}
					ImGui::PopStyleColor(2);
				}
				else
				{
					ImGui::TextDisabled("(Base Set)");
					if (ImGui::IsItemHovered())
					{
						ImGui::SetTooltip("Defined in Base AnimSet JSON.");
					}
				}
				ImGui::PopID();
			}

			if (!animToRemove.empty())
			{
				RemoveAnimation(animToRemove);
			}

			ImGui::Separator();
			static std::string newAnimName;
			ImGui::InputText("New Anim Name", &newAnimName);
			if (ImGui::Button("Browse Animation..."))
			{
				const std::wstring file = HEIN::EditorUtils::OpenFileDialog(L"Animation Files\0*.sdkmesh_anim\0All Files\0*.*\0", windowHandle);
				if (!file.empty())
				{
					std::string name = newAnimName;
					if (name.empty()) name = "Anim" + std::to_string(m_animations.size());
					LoadAnimation(name, HEIN::EditorUtils::MakeRelativePath(file).c_str());
					if (HasAnimation(name))
					{
						newAnimName.clear();
					}
				}
			}
			ImGui::TreePop();
		}

		if (ImGui::TreeNode("Locomotion & Pose Source"))
		{
			int modeIndex = static_cast<int>(m_poseSourceType);
			const char* modeLabels[] = { "Directional (8-Way)", "Motion Matching (Pose Search)" };
			if (ImGui::Combo("Pose Source Mode", &modeIndex, modeLabels, 2))
			{
				SetPoseSourceType(static_cast<PoseSourceType>(modeIndex));
			}

			ImGui::Checkbox("Locomotion Driven", &m_locomotionDriven);
			ImGui::Checkbox("Auto Predict Trajectory", &m_autoPredictTrajectory);
			ImGui::DragFloat("Trajectory Responsiveness", &m_trajectoryResponsiveness, 0.25f, 0.5f, 40.0f);
			ImGui::DragFloat("Default Blend Duration", &m_defaultBlendDuration, 0.01f, 0.0f, 1.0f);

			const char* sourceName = m_poseSource ? m_poseSource->GetTypeName() : "None";
			ImGui::Text("Pose Source: %s", sourceName);
			ImGui::Text("Desired Vel: (%.2f, %.2f, %.2f)", m_intent.desiredVelocity.x, m_intent.desiredVelocity.y, m_intent.desiredVelocity.z);
			ImGui::Text("Current Vel: (%.2f, %.2f, %.2f)", m_intent.currentVelocity.x, m_intent.currentVelocity.y, m_intent.currentVelocity.z);
			ImGui::Text("Required Tags: %s", TagRegistry::Instance().FormatMask(m_intent.requiredTags).c_str());
			ImGui::Text("Trajectory Samples: %u", static_cast<unsigned int>(m_intent.trajectoryCount));

			if (auto* directional = GetDirectionalPoseSource())
			{
				DirectionalLocomotionConfig cfg = directional->GetConfig();
				bool edited = false;
				edited |= ImGui::InputText("Idle Clip", &cfg.idleClip);
				edited |= ImGui::InputText("Walk Fallback Clip", &cfg.walkFallbackClip);
				edited |= ImGui::InputText("Sprint Tag", &cfg.sprintTag);
				edited |= ImGui::InputText("Strafe Tag", &cfg.strafeTag);
				edited |= ImGui::DragFloat("Move Threshold", &cfg.moveSpeedThreshold, 0.01f, 0.0f, 5.0f);
				edited |= ImGui::DragFloat("Locomotion Blend", &cfg.blendDuration, 0.01f, 0.0f, 1.0f);
				if (edited)
				{
					directional->SetConfig(cfg);
				}
			}
			else if (auto* motionMatching = GetMotionMatchingPoseSource())
			{
				const MotionDatabase& db = motionMatching->GetDatabase();
				const MotionQueryResult& lastMatch = motionMatching->GetLastQueryResult();
				ImGui::Separator();
				ImGui::Text("Indexed Clips: %u | Pose Frames: %zu", db.GetIndexedClipCount(), db.GetFrameCount());
				if (lastMatch.found)
				{
					const std::string matchedClipName = GetClipName(lastMatch.clip);
					if (!matchedClipName.empty())
					{
						ImGui::Text("Last Match: %s @ %.2fs (Cost: %.3f)", matchedClipName.c_str(), lastMatch.time, lastMatch.bestCost);
					}
					else
					{
						ImGui::Text("Last Match: Slot %u @ %.2fs (Cost: %.3f)", static_cast<unsigned int>(lastMatch.clip.index), lastMatch.time, lastMatch.bestCost);
					}
				}
				else
				{
					ImGui::TextUnformatted("Last Match: None");
				}

				MotionMatchingConfig& cfg = motionMatching->EditConfig();
				bool rebuildNeeded = false;
				rebuildNeeded |= ImGui::InputText("Motion Set Path", &cfg.motionSetPath);
				ImGui::SameLine();
				if (ImGui::Button("Browse##MotionSet"))
				{
					const std::wstring file = HEIN::EditorUtils::OpenFileDialog(L"Motion DB JSON\0*.json\0All Files\0*.*\0", windowHandle);
					if (!file.empty())
					{
						cfg.motionSetPath = StringUtils::ToString(HEIN::EditorUtils::MakeRelativePath(file));
						rebuildNeeded = true;
					}
				}
				rebuildNeeded |= ImGui::DragFloat("Sample Rate (Hz)", &cfg.sampleRateHz, 1.0f, 10.0f, 120.0f);
				ImGui::DragFloat("Search Interval", &cfg.searchInterval, 0.01f, 0.01f, 0.5f);
				ImGui::DragFloat("MM Blend Duration", &cfg.blendDuration, 0.01f, 0.0f, 1.0f);
				ImGui::DragFloat("Continuing Bias", &cfg.continuingPoseCostBias, 0.01f, -2.0f, 0.0f);
				ImGui::DragFloat("Min Jump Delta", &cfg.minSameClipJumpDelta, 0.01f, 0.0f, 1.0f);
				rebuildNeeded |= ImGui::DragFloat("Default Walk Speed", &cfg.defaultWalkSpeed, 0.5f, 0.5f, 200.0f);
				rebuildNeeded |= ImGui::DragFloat("Default Run Speed", &cfg.defaultRunSpeed, 0.5f, 0.5f, 200.0f);
				rebuildNeeded |= ImGui::DragFloat("Past Traj Pos Weight", &cfg.pastTrajectoryPositionWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Past Traj Facing Weight", &cfg.pastTrajectoryFacingWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Trajectory Pos Weight", &cfg.trajectoryPositionWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Trajectory Facing Weight", &cfg.trajectoryFacingWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Root Vel Weight", &cfg.rootVelocityWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Bone Pos Weight", &cfg.bonePositionWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Bone Vel Weight", &cfg.boneVelocityWeight, 0.05f, 0.0f, 10.0f);
				ImGui::DragFloat("Vel Change Trigger", &cfg.velocityChangeTrigger, 0.05f, 0.1f, 20.0f);

				if (rebuildNeeded || ImGui::Button("Rebuild Pose Database"))
				{
					motionMatching->MarkConfigDirty();
				}
			}
			ImGui::TreePop();
		}

		if (ImGui::TreeNode("Stance Pose Profiles"))
		{
			int previewMode = static_cast<int>(m_stancePreviewMode);
			const char* previewModes[] = { "Auto (Gameplay)", "Idle", "Walk", "Run" };
			ImGui::SetNextItemWidth(160.0f);
			if (ImGui::Combo("Preview Stance Pose", &previewMode, previewModes, 4))
			{
				m_stancePreviewMode = static_cast<StancePreviewMode>(std::clamp(previewMode, 0, 3));
				poseEdited = true;
			}

			if (ImGui::InputText("Active Stance Id", &m_activeStanceProfileId))
			{
				poseEdited = true;
			}
			if (ImGui::SmallButton("+ Add Stance Profile"))
			{
				StancePoseProfile added;
				added.id = "Stance_" + std::to_string(m_stanceProfiles.size());
				m_stanceProfiles.push_back(std::move(added));
			}

			auto EditBoneOffsetsUI = [&](const char* label, std::vector<BoneRotationOffset>& offsets) -> bool
			{
				bool changed = false;
				ImGui::PushID(label);
				if (ImGui::TreeNode(label))
				{
					if (ImGui::SmallButton("+ Add Bone Offset"))
					{
						offsets.push_back(BoneRotationOffset{});
						changed = true;
					}
					int removeIdx = -1;
					for (size_t oi = 0; oi < offsets.size(); ++oi)
					{
						BoneRotationOffset& off = offsets[oi];
						ImGui::PushID(static_cast<int>(oi));
						int bIdx = static_cast<int>(off.bone);
						ImGui::SetNextItemWidth(120.0f);
						if (ImGui::Combo("##Bone", &bIdx, kHumanoidBoneNames, kHumanoidBoneCount))
						{
							off.bone = static_cast<HumanoidBone>(bIdx);
							changed = true;
						}
						ImGui::SameLine();
						ImGui::SetNextItemWidth(180.0f);
						if (ImGui::DragFloat3("##Deg", &off.rotationDeg.x, 0.5f, -180.0f, 180.0f, "%.1f deg"))
						{
							changed = true;
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("Zero##InspBoneOff"))
						{
							off.rotationDeg = DirectX::SimpleMath::Vector3::Zero;
							changed = true;
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("X##InspBoneOff"))
						{
							removeIdx = static_cast<int>(oi);
						}
						ImGui::PopID();
					}
					if (removeIdx >= 0)
					{
						offsets.erase(offsets.begin() + removeIdx);
						changed = true;
					}
					ImGui::TreePop();
				}
				ImGui::PopID();
				return changed;
			};

			int removeProfileIdx = -1;
			for (size_t pi = 0; pi < m_stanceProfiles.size(); ++pi)
			{
				StancePoseProfile& prof = m_stanceProfiles[pi];
				ImGui::PushID(static_cast<int>(pi));
				const bool isActive = (prof.id == m_activeStanceProfileId);
				if (ImGui::TreeNode(prof.id.c_str()))
				{
					if (ImGui::SmallButton(isActive ? "Active" : "Set Active"))
					{
						SetActiveStance(prof.id);
						poseEdited = true;
					}
					ImGui::SameLine();
					if (ImGui::SmallButton("Delete Profile"))
					{
						removeProfileIdx = static_cast<int>(pi);
					}
					ImGui::SameLine();
					if (ImGui::SmallButton("Save Stance JSON##Insp"))
					{
						const std::string targetPath = ResolveProfileSavePath(prof);
						prof.assetPath = targetPath;
						SaveStanceProfileToFile(prof, targetPath);
					}
					ImGui::InputText("Profile Id", &prof.id);
					if (ImGui::InputText("Asset Path", &prof.assetPath))
					{
						prof.assetPath = NormalizeStanceAssetPath(prof.assetPath);
					}
					int splitIdx = static_cast<int>(prof.splitBone);
					if (ImGui::Combo("Split Bone", &splitIdx, kHumanoidBoneNames, kHumanoidBoneCount))
					{
						prof.splitBone = static_cast<HumanoidBone>(splitIdx);
						poseEdited = true;
					}
					if (ImGui::Checkbox("Is Additive", &prof.isAdditive)) poseEdited = true;
					if (ImGui::Checkbox("Feather Spine", &prof.featherSpine)) poseEdited = true;
					if (prof.featherSpine)
					{
						if (ImGui::Checkbox("Stabilize Head Gaze (Mesh-Space)", &prof.stabilizeHeadInMeshSpace)) poseEdited = true;
					}
					if (ImGui::Checkbox("Apply During Jump", &prof.applyDuringJump)) poseEdited = true;
					if (ImGui::DragFloat("Walk Ref Speed", &prof.walkRefSpeed, 0.25f, 0.5f, 60.0f)) poseEdited = true;
					if (ImGui::DragFloat("Run Speed Threshold", &prof.runSpeedThreshold, 0.5f, 0.5f, 100.0f)) poseEdited = true;
					if (ImGui::SliderFloat("Auto-Release Angle", &prof.meshSpaceMaxTwistDeg, 0.0f, 180.0f, "%.0f deg")) poseEdited = true;

					auto EditStateUI = [&](const char* stateLabel, StancePoseState& state, int stateIndex)
					{
						ImGui::PushID(stateLabel);
						ImGui::Separator();
						ImGui::TextUnformatted(stateLabel);
						if (ImGui::InputText("Clip", &state.clipName)) poseEdited = true;
						if (ImGui::SliderFloat("Weight", &state.weight, 0.0f, 1.0f)) poseEdited = true;
						if (stateIndex > 0)
						{
							if (ImGui::Checkbox("Override Split Bone", &state.overrideSplitBone)) poseEdited = true;
							if (state.overrideSplitBone)
							{
								int stateSplitIdx = static_cast<int>(state.splitBone);
								if (ImGui::Combo("State Split Bone", &stateSplitIdx, kHumanoidBoneNames, kHumanoidBoneCount))
								{
									state.splitBone = static_cast<HumanoidBone>(stateSplitIdx);
									poseEdited = true;
								}
							}
						}
						if (ImGui::Checkbox("Mesh-Space Blend (Anti-Swing)", &state.meshSpaceBlend)) poseEdited = true;
						if (ImGui::Checkbox("Freeze Stance Frame", &state.freezeClip)) poseEdited = true;
						if (state.freezeClip)
						{
							if (ImGui::DragFloat("Stance Ref Time", &state.referenceTime, 0.01f, 0.0f, 30.0f, "%.2fs"))
							{
								state.referenceTime = std::max(0.0f, state.referenceTime);
								poseEdited = true;
							}
						}
						if (EditBoneOffsetsUI("Bone Offsets", state.boneOffsets)) poseEdited = true;
						ImGui::PopID();
					};
					EditStateUI("Idle State", prof.idle, 0);
					EditStateUI("Walk State", prof.walk, 1);
					EditStateUI("Run State", prof.run, 2);
					if (DrawStanceClipRulesUI(prof, FindMatchingStanceRule(prof, GetCurrentAnimationName())))
					{
						m_cachedStanceRuleBoneCount = 0;
						poseEdited = true;
					}
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
			if (removeProfileIdx >= 0)
			{
				RemoveStanceProfile(m_stanceProfiles[static_cast<size_t>(removeProfileIdx)].id);
				poseEdited = true;
			}
			ImGui::TreePop();
		}

		DrawProceduralModulesInspectorGUI();

		if (poseEdited)
		{
			EvaluateImmediate();
		}
	}

	std::string AnimatorComponent::ResolveStudioBaseClipName() const
	{
		if (m_studio.previewStateMode >= 0 && m_studio.previewStateMode <= 2)
		{
			return m_studio.stateBaseClips[m_studio.previewStateMode];
		}
		return m_studio.customClipName;
	}

	int AnimatorComponent::ClassifyLocomotionStateForClip(const std::string& clipName) const
	{
		if (clipName.empty()) return 3;
		const std::string low = ToLowerStanceAscii(clipName);

		// Match data-driven PoseSource locomotion tables before falling back to naming conventions.
		if (const DirectionalLocomotionPoseSource* dir = GetDirectionalPoseSource())
		{
			const DirectionalLocomotionConfig& cfg = dir->GetConfig();
			if (!cfg.idleClip.empty() && ToLowerStanceAscii(cfg.idleClip) == low) return 0;
			if (!cfg.walkFallbackClip.empty() && ToLowerStanceAscii(cfg.walkFallbackClip) == low) return 1;
			for (int i = 0; i < 4; ++i)
			{
				if (!cfg.walkClips[i].empty() && ToLowerStanceAscii(cfg.walkClips[i]) == low) return 1;
				if (!cfg.walkDiagClips[i].empty() && ToLowerStanceAscii(cfg.walkDiagClips[i]) == low) return 1;
				if (!cfg.runClips[i].empty() && ToLowerStanceAscii(cfg.runClips[i]) == low) return 2;
				if (!cfg.runDiagClips[i].empty() && ToLowerStanceAscii(cfg.runDiagClips[i]) == low) return 2;
			}
		}
		if (const MotionMatchingPoseSource* mm = GetMotionMatchingPoseSource())
		{
			const MotionMatchingConfig& cfg = mm->GetConfig();
			for (const MotionClipEntry& entry : cfg.clipEntries)
			{
				if (ToLowerStanceAscii(entry.clipName) != low) continue;
				for (const std::string& tag : entry.tags)
				{
					const std::string tagLow = ToLowerStanceAscii(tag);
					if (tagLow == "run" || tagLow == "sprint") return 2;
					if (tagLow == "walk") return 1;
					if (tagLow == "idle") return 0;
				}
			}
		}

		if (low.find("run") != std::string::npos || low.find("sprint") != std::string::npos) return 2;
		if (low.find("walk") != std::string::npos) return 1;
		if (low.find("idle") != std::string::npos) return 0;
		return 3;
	}

	void AnimatorComponent::SelectStudioPreviewClip(const std::string& clipName)
	{
		const int state = ClassifyLocomotionStateForClip(clipName);
		if (state >= 0 && state <= 2)
		{
			static const char* kStateLabels[3] = { "IDLE", "WALK", "RUN" };
			m_studio.previewStateMode = state;
			m_studio.stateBaseClips[state] = clipName;
			m_studio.statusMessage = std::string("Synced to ") + kStateLabels[state] + " stance for '" + clipName + "'.";
		}
		else
		{
			m_studio.previewStateMode = 3;
			m_studio.customClipName = clipName;
			m_studio.statusMessage = "Custom preview for '" + clipName + "'.";
		}
		m_studio.statusTimer = 3.0f;
		m_studio.playbackTime = 0.0;
	}

	void AnimatorComponent::EnsureStudioDefaults()
	{
		EnsureModelBound();

		auto PickFirstValidClip = [&](std::initializer_list<const char*> candidates) -> std::string
		{
			for (const char* cand : candidates)
			{
				if (cand && cand[0] != '\0' && HasAnimation(cand))
				{
					return cand;
				}
			}
			if (!m_clipSlotNames.empty())
			{
				return m_clipSlotNames.front();
			}
			return {};
		};

		const DirectionalLocomotionPoseSource* dir = GetDirectionalPoseSource();
		const std::string dirIdle = dir ? dir->GetConfig().idleClip : "Idle";
		const std::string dirWalk = dir ? dir->GetConfig().walkFallbackClip : "Walk";

		if (m_studio.stateBaseClips[0].empty() || !HasAnimation(m_studio.stateBaseClips[0]))
		{
			m_studio.stateBaseClips[0] = PickFirstValidClip({ "Idle", dirIdle.c_str(), "Anim0" });
		}
		if (m_studio.stateBaseClips[1].empty() || !HasAnimation(m_studio.stateBaseClips[1]))
		{
			m_studio.stateBaseClips[1] = PickFirstValidClip({ "Walk_Fwd", "Walk", dirWalk.c_str(), m_studio.stateBaseClips[0].c_str() });
		}
		if (m_studio.stateBaseClips[2].empty() || !HasAnimation(m_studio.stateBaseClips[2]))
		{
			m_studio.stateBaseClips[2] = PickFirstValidClip({ "Run_Fwd", "Run", m_studio.stateBaseClips[1].c_str(), m_studio.stateBaseClips[0].c_str() });
		}
		if (m_studio.customClipName.empty() || !HasAnimation(m_studio.customClipName))
		{
			const std::string curName = GetCurrentAnimationName();
			m_studio.customClipName = (!curName.empty() && HasAnimation(curName)) ? curName : m_studio.stateBaseClips[0];
		}

		if (m_studio.selectedStanceProfileId.empty() || FindStanceProfile(m_studio.selectedStanceProfileId) == nullptr)
		{
			if (!m_activeStanceProfileId.empty() && FindStanceProfile(m_activeStanceProfileId) != nullptr)
			{
				m_studio.selectedStanceProfileId = m_activeStanceProfileId;
			}
			else if (!m_stanceProfiles.empty())
			{
				m_studio.selectedStanceProfileId = m_stanceProfiles.front().id;
			}
			else
			{
				m_studio.selectedStanceProfileId.clear();
			}
		}

		if (!m_studio.camInitialized)
		{
			ResetStudioCamera();
		}
	}

	void AnimatorComponent::ResetStudioCamera()
	{
		SkinnedModelComponent* targetModel = ResolveTargetModel();
		if (!targetModel || !targetModel->GetModel())
		{
			m_studio.camYaw = 0.45f;
			m_studio.camPitch = 0.20f;
			m_studio.camDist = 6.0f;
			m_studio.camTarget = DirectX::SimpleMath::Vector3(0.0f, 1.5f, 0.0f);
			return;
		}

		DirectX::SimpleMath::Vector3 actorScale = DirectX::SimpleMath::Vector3::One;
		if (m_owner)
		{
			if (auto* tr = m_owner->GetComponent<TransformComponent>())
			{
				actorScale = tr->GetScale();
			}
		}
		const DirectX::SimpleMath::Matrix studioWorld = DirectX::SimpleMath::Matrix::CreateScale(actorScale);
		const DirectX::BoundingSphere bounds = targetModel->GetWorldBoundingSphere(studioWorld);
		m_studio.camTarget = DirectX::SimpleMath::Vector3(0.0f, std::max(0.5f, bounds.Center.y), 0.0f);
		m_studio.camDist = std::clamp(bounds.Radius * 2.6f, 2.5f, 45.0f);
		m_studio.camYaw = 0.45f;
		m_studio.camPitch = 0.20f;
		m_studio.camInitialized = true;
	}

	void AnimatorComponent::RenderStudioPreviewPass(
		GameContext& gameContext,
		ActorManager& actorManager,
		const DirectX::SimpleMath::Matrix& previewView,
		const DirectX::SimpleMath::Matrix& previewProj
	)
	{
		SkinnedModelComponent* targetModel = ResolveTargetModel();
		DirectX::Model* rawModel = targetModel ? targetModel->GetModel() : nullptr;
		if (!targetModel || !rawModel || rawModel->bones.empty()) return;

		EnsureStudioDefaults();
		const size_t boneCount = rawModel->bones.size();

		// Snapshot live scene bone matrices and visibility before evaluating the isolated preview pose.
		BonePoseSnapshot liveSnapshot;
		targetModel->CaptureBoneSnapshot(liveSnapshot);
		const bool wasVisible = targetModel->IsVisible();

		const double rawElapsed = gameContext.timer.GetElapsedSeconds();
		const float dt = (rawElapsed > 0.0)
			? static_cast<float>(std::clamp(rawElapsed, 0.0, 0.1))
			: 0.016f;
		if (m_studio.statusTimer > 0.0f)
		{
			m_studio.statusTimer = std::max(0.0f, m_studio.statusTimer - dt);
			if (m_studio.statusTimer <= 0.0f)
			{
				m_studio.statusMessage.clear();
			}
		}

		const std::string baseClipName = ResolveStudioBaseClipName();
		DX::AnimationSDKMESH* baseClip = FindAnimationWithPrefix(baseClipName);
		const double baseDur = baseClip ? baseClip->GetEndTime() : 0.0;
		if (baseClip && baseDur > 0.0001)
		{
			if (m_studio.isPlaying)
			{
				m_studio.playbackTime += static_cast<double>(dt) * static_cast<double>(m_studio.playbackSpeed);
			}
			if (m_studio.loop)
			{
				m_studio.playbackTime = std::fmod(m_studio.playbackTime, baseDur);
				if (m_studio.playbackTime < 0.0)
				{
					m_studio.playbackTime += baseDur;
				}
			}
			else
			{
				m_studio.playbackTime = std::clamp(m_studio.playbackTime, 0.0, baseDur);
			}
		}
		else
		{
			m_studio.playbackTime = 0.0;
		}

		if (m_studio.basePose.BoneCount() != boneCount)
		{
			m_studio.basePose.Resize(boneCount);
		}
		if (baseClip)
		{
			// Sample via explicit studio time so shared clip playback cursors in the live scene stay untouched.
			baseClip->SampleLocalTRSAtTime(*rawModel, m_studio.playbackTime, m_studio.loop, boneCount, m_studio.basePose.localBones.data());
			if (m_studio.lockRootXZ)
			{
				const int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0 && static_cast<size_t>(rootIdx) < boneCount)
				{
					const DirectX::SimpleMath::Vector3 bindRoot = baseClip->GetBindTranslation(rootIdx);
					BoneTRS& rootBone = m_studio.basePose.localBones[static_cast<size_t>(rootIdx)];
					rootBone.translation.x = bindRoot.x;
					rootBone.translation.z = bindRoot.z;
					if (baseClip->HasSeparateGroundRoot())
					{
						rootBone.rotation = baseClip->GetBindRotation(rootIdx);
					}
				}
			}
		}
		else
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_studio.basePose.localBones[i] = BoneTRS::FromMatrix(rawModel->boneMatrices[i]);
			}
		}

		// Layer the selected StancePoseProfile on top using state settings, clip rules, mesh-space blend, and bone offsets.
		const int effectiveState = (m_studio.previewStateMode >= 0 && m_studio.previewStateMode <= 2)
			? m_studio.previewStateMode
			: m_studio.customStanceState;
		const StancePoseProfile* activeProfile = (m_studio.applyStance && effectiveState >= 0 && effectiveState <= 2)
			? FindStanceProfile(m_studio.selectedStanceProfileId)
			: nullptr;
		bool hasPreviewMask = false;
		if (activeProfile)
		{
			const StanceClipRule* matchedRule = FindMatchingStanceRule(*activeProfile, baseClipName);
			std::string effClip = activeProfile->idle.clipName;
			float effWeight = activeProfile->idle.weight;
			const StancePoseState* effStatePtr = &activeProfile->idle;
			const std::vector<BoneRotationOffset>* effOffsets = &activeProfile->idle.boneOffsets;

			if (effectiveState == 1)
			{
				effStatePtr = &activeProfile->walk;
				if (!activeProfile->walk.clipName.empty() && HasAnimation(activeProfile->walk.clipName))
				{
					effClip = activeProfile->walk.clipName;
				}
				effWeight = activeProfile->walk.weight;
				if (!activeProfile->walk.boneOffsets.empty())
				{
					effOffsets = &activeProfile->walk.boneOffsets;
				}
			}
			else if (effectiveState == 2)
			{
				effStatePtr = &activeProfile->run;
				const std::string walkOrIdle = (!activeProfile->walk.clipName.empty() && HasAnimation(activeProfile->walk.clipName))
					? activeProfile->walk.clipName
					: activeProfile->idle.clipName;
				effClip = (!activeProfile->run.clipName.empty() && HasAnimation(activeProfile->run.clipName))
					? activeProfile->run.clipName
					: walkOrIdle;
				effWeight = activeProfile->run.weight;
				if (!activeProfile->run.boneOffsets.empty())
				{
					effOffsets = &activeProfile->run.boneOffsets;
				}
				else if (!activeProfile->walk.boneOffsets.empty())
				{
					effOffsets = &activeProfile->walk.boneOffsets;
				}
			}

			if (matchedRule && matchedRule->overrideWeight)
			{
				effWeight = std::clamp(matchedRule->weight, 0.0f, 1.0f);
			}
			const bool effMeshSpace = (matchedRule && matchedRule->overrideMeshSpace)
				? matchedRule->meshSpaceBlend
				: effStatePtr->meshSpaceBlend;
			const bool effFreeze = (matchedRule && matchedRule->overrideFreeze)
				? matchedRule->freezeClip
				: effStatePtr->freezeClip;
			const HumanoidBone effSplitBone = (matchedRule && matchedRule->overrideSplitBone)
				? matchedRule->splitBone
				: ResolveEffectiveSplitBone(*activeProfile, effectiveState);

			if (m_studio.cachedMaskBone != effSplitBone ||
				m_studio.cachedMaskBoneCount != boneCount ||
				m_studio.cachedFeatherSpine != activeProfile->featherSpine)
			{
				BuildStanceMaskAsset(effSplitBone, activeProfile->featherSpine, "StudioStanceMask", m_studio.stanceMask);
				m_studio.cachedMaskBone = effSplitBone;
				m_studio.cachedMaskBoneCount = boneCount;
				m_studio.cachedFeatherSpine = activeProfile->featherSpine;
			}
			hasPreviewMask = (m_studio.stanceMask.boneWeights.size() == boneCount);

			DX::AnimationSDKMESH* stanceClip = FindAnimationWithPrefix(effClip);
			if (effWeight > 0.001f)
			{
				if (stanceClip)
				{
					const double stanceDur = stanceClip->GetEndTime();
					double stanceTime = 0.0;
					if (effFreeze)
					{
						stanceTime = std::clamp(static_cast<double>(effStatePtr->referenceTime), 0.0, std::max(0.0, stanceDur));
					}
					else if (stanceDur > 0.0001)
					{
						stanceTime = std::fmod(m_studio.playbackTime, stanceDur);
						if (stanceTime < 0.0) stanceTime += stanceDur;
					}
					if (m_studio.stanceSamplePose.BoneCount() != boneCount)
					{
						m_studio.stanceSamplePose.Resize(boneCount);
					}
					stanceClip->SampleLocalTRSAtTime(*rawModel, stanceTime, !effFreeze, boneCount, m_studio.stanceSamplePose.localBones.data());

					if (activeProfile->isAdditive)
					{
						if (m_studio.stanceRefPose.BoneCount() != boneCount) m_studio.stanceRefPose.Resize(boneCount);
						if (m_studio.stanceDeltaPose.BoneCount() != boneCount) m_studio.stanceDeltaPose.Resize(boneCount);
						stanceClip->SampleLocalTRSAtTime(*rawModel, 0.0, false, boneCount, m_studio.stanceRefPose.localBones.data());
						PoseBlender::ComputeAdditiveDelta(
							m_studio.stanceSamplePose,
							m_studio.stanceRefPose,
							GetRootBoneIndex(),
							true,
							m_studio.stanceDeltaPose
						);
						PoseBlender::ApplyAdditive(m_studio.basePose, m_studio.stanceDeltaPose, &m_studio.stanceMask, effWeight);
					}
					else if (effMeshSpace)
					{
						const std::vector<int>& parents = targetModel->GetParentBoneIndices();
						const int* parentPtr = (parents.size() == boneCount) ? parents.data() : nullptr;
						const float autoReleaseEnd = std::max(0.0f, activeProfile->meshSpaceMaxTwistDeg);
						PoseBlender::BlendMaskedMeshSpaceOverride(
							m_studio.basePose,
							m_studio.stanceSamplePose,
							m_studio.stanceMask,
							parentPtr,
							effWeight,
							1.0f,
							autoReleaseEnd * 0.5f,
							autoReleaseEnd
						);
					}
					else
					{
						const bool stabilizeHead = activeProfile->featherSpine && activeProfile->stabilizeHeadInMeshSpace;
						const std::vector<int>& parents = targetModel->GetParentBoneIndices();
						const int* parentPtr = (stabilizeHead && parents.size() == boneCount) ? parents.data() : nullptr;
						const SkeletonProfile& studioSkel = targetModel->GetSkeletonProfile();
						const int neckIdx = parentPtr ? targetModel->GetBoneIndexConst(studioSkel.GetBone(HumanoidBone::Neck)) : -1;
						const int headIdx = parentPtr ? targetModel->GetBoneIndexConst(studioSkel.GetBone(HumanoidBone::Head)) : -1;
						PoseBlender::BlendMaskedOverride(m_studio.basePose, m_studio.stanceSamplePose, m_studio.stanceMask, effWeight, parentPtr, neckIdx, headIdx);
					}
				}

				const SkeletonProfile& skelProfile = targetModel->GetSkeletonProfile();
				for (const BoneRotationOffset& offset : *effOffsets)
				{
					if (offset.rotationDeg.LengthSquared() <= 1e-6f) continue;
					const int boneIdx = targetModel->GetBoneIndexConst(skelProfile.GetBone(offset.bone));
					if (boneIdx < 0 || static_cast<size_t>(boneIdx) >= boneCount) continue;

					const DirectX::XMVECTOR deltaQ = DirectX::XMQuaternionRotationRollPitchYaw(
						DirectX::XMConvertToRadians(offset.rotationDeg.x),
						DirectX::XMConvertToRadians(offset.rotationDeg.y),
						DirectX::XMConvertToRadians(offset.rotationDeg.z)
					);
					const DirectX::XMVECTOR scaledDelta = DirectX::XMQuaternionSlerp(
						DirectX::XMQuaternionIdentity(),
						deltaQ,
						effWeight
					);
					const DirectX::XMVECTOR baseQ = DirectX::XMQuaternionNormalize(
						DirectX::XMLoadFloat4(&m_studio.basePose.localBones[boneIdx].rotation)
					);
					const DirectX::XMVECTOR finalQ = DirectX::XMQuaternionNormalize(
						DirectX::XMQuaternionMultiply(scaledDelta, baseQ)
					);
					DirectX::XMStoreFloat4(&m_studio.basePose.localBones[boneIdx].rotation, finalQ);
				}
			}
		}

		DirectX::SimpleMath::Vector3 actorScale = DirectX::SimpleMath::Vector3::One;
		if (m_owner)
		{
			if (auto* tr = m_owner->GetComponent<TransformComponent>())
			{
				actorScale = tr->GetScale();
			}
		}
		const DirectX::SimpleMath::Matrix studioWorld = DirectX::SimpleMath::Matrix::CreateScale(actorScale);

		targetModel->SetVisible(true);
		targetModel->ApplyLocalPose(m_studio.basePose);
		targetModel->Draw(gameContext, studioWorld, previewView, previewProj);

		// Render attached child props (weapons, shields, etc.) using evaluated studio socket transforms without mutating child Transforms.
		if (m_studio.showAttachedProps && m_owner)
		{
			SocketComponent* ownerSockets = m_owner->GetComponent<SocketComponent>();
			for (ActorID childID : m_owner->GetChildren())
			{
				Actor* child = actorManager.GetActor(childID);
				if (!child || !child->IsVisible()) continue;

				DirectX::SimpleMath::Matrix parentMat = studioWorld;
				if (auto* attach = child->GetComponent<SocketAttachmentComponent>())
				{
					const std::wstring& sockName = attach->GetSocketName();
					if (ownerSockets && !sockName.empty() && ownerSockets->HasSocket(sockName))
					{
						parentMat = ownerSockets->GetSocketWorldMatrixForOwnerWorld(sockName, studioWorld);
					}
				}

				DirectX::SimpleMath::Matrix childLocal = DirectX::SimpleMath::Matrix::Identity;
				if (auto* childTr = child->GetComponent<TransformComponent>())
				{
					childLocal =
						DirectX::SimpleMath::Matrix::CreateScale(childTr->GetScale()) *
						DirectX::SimpleMath::Matrix::CreateFromQuaternion(childTr->GetRotation()) *
						DirectX::SimpleMath::Matrix::CreateTranslation(childTr->GetPosition());
				}
				const DirectX::SimpleMath::Matrix childWorld = childLocal * parentMat;

				if (auto* staticModel = child->GetComponent<StaticModelComponent>())
				{
					staticModel->Draw(gameContext, childWorld, previewView, previewProj);
				}
			}
		}

		if (m_studio.showSkeleton && gameContext.debugRenderer)
		{
			ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
			if (context)
			{
				context->OMSetDepthStencilState(gameContext.commonStates.DepthNone(), 0);
			}
			gameContext.debugRenderer->Begin(previewView, previewProj);
			for (size_t bi = 0; bi < boneCount; ++bi)
			{
				const int parentIdx = rawModel->bones[bi].parentIndex;
				if (parentIdx < 0 || static_cast<size_t>(parentIdx) >= boneCount) continue;

				const DirectX::SimpleMath::Vector3 p0 = targetModel->GetBoneWorldMatrix(parentIdx, studioWorld).Translation();
				const DirectX::SimpleMath::Vector3 p1 = targetModel->GetBoneWorldMatrix(static_cast<int>(bi), studioWorld).Translation();
				const bool inMask = hasPreviewMask && m_studio.stanceMask.boneWeights[bi] > 0.001f;
				const DirectX::XMVECTOR color = inMask
					? DirectX::XMVectorSet(1.0f, 0.82f, 0.20f, 1.0f)
					: DirectX::XMVectorSet(0.45f, 0.52f, 0.62f, 0.85f);
				gameContext.debugRenderer->DrawLine(p0, p1, color);
			}
			gameContext.debugRenderer->End();
			if (context)
			{
				context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
			}
		}

		// Restore exact live scene pose and GPU skinning buffers so Scene View / Game View remain uncorrupted.
		targetModel->RestoreBoneSnapshot(liveSnapshot);
		targetModel->SetVisible(wasVisible);
		if (wasVisible)
		{
			targetModel->DispatchSkinning(gameContext);
		}
	}

	void AnimatorComponent::DrawAnimationViewportOverlayUI(
		GameContext& /*gameContext*/,
		const ImVec2& contentPos,
		const ImVec2& contentSize
	)
	{
		EnsureStudioDefaults();
		ImDrawList* dl = ImGui::GetWindowDrawList();

		// Top status banner
		const float bannerH = 26.0f;
		const std::string activeClip = ResolveStudioBaseClipName();
		const int effBannerState = (m_studio.previewStateMode >= 0 && m_studio.previewStateMode <= 2)
			? m_studio.previewStateMode
			: m_studio.customStanceState;
		const char* modeTag = (m_studio.previewStateMode == 0) ? "IDLE"
			: (m_studio.previewStateMode == 1) ? "WALK"
			: (m_studio.previewStateMode == 2) ? "RUN"
			: "CUSTOM";
		const StancePoseProfile* bannerProf = (m_studio.applyStance && effBannerState >= 0 && effBannerState <= 2)
			? FindStanceProfile(m_studio.selectedStanceProfileId)
			: nullptr;
		const std::string stanceLabel = bannerProf ? bannerProf->id : "None";
		std::string splitInfo;
		if (bannerProf)
		{
			const StanceClipRule* bannerRule = FindMatchingStanceRule(*bannerProf, activeClip);
			const HumanoidBone effSplit = (bannerRule && bannerRule->overrideSplitBone)
				? bannerRule->splitBone
				: ResolveEffectiveSplitBone(*bannerProf, effBannerState);
			const StancePoseState& effStateRef = (effBannerState == 2)
				? bannerProf->run
				: ((effBannerState == 1) ? bannerProf->walk : bannerProf->idle);
			const bool effMeshSpace = (bannerRule && bannerRule->overrideMeshSpace)
				? bannerRule->meshSpaceBlend
				: effStateRef.meshSpaceBlend;
			const bool effFreeze = (bannerRule && bannerRule->overrideFreeze)
				? bannerRule->freezeClip
				: effStateRef.freezeClip;

			splitInfo = std::string(" | Split: ") + GetHumanoidBoneName(static_cast<int>(effSplit));
			if (effMeshSpace)
			{
				splitInfo += " [MeshSpace]";
			}
			if (effFreeze)
			{
				splitInfo += " [Frozen]";
			}
			if (bannerRule)
			{
				splitInfo += " [Rule: " + bannerRule->matchTagOrToken + "]";
			}
		}
		char bannerBuf[320];
		sprintf_s(
			bannerBuf,
			"[ Animation Studio ] [%s] Clip: %s  |  Stance: %s%s",
			modeTag,
			activeClip.empty() ? "None" : activeClip.c_str(),
			stanceLabel.c_str(),
			splitInfo.c_str()
		);
		dl->AddRectFilled(contentPos, ImVec2(contentPos.x + contentSize.x, contentPos.y + bannerH), IM_COL32(16, 20, 26, 220));
		dl->AddText(ImVec2(contentPos.x + 10.0f, contentPos.y + 5.0f), IM_COL32(115, 220, 255, 255), bannerBuf);

		// Floating top-left playback & state bar drawn first cleanly inside the canvas area
		const DX::AnimationSDKMESH* baseClip = FindAnimationWithPrefix(activeClip);
		const float clipDur = baseClip ? static_cast<float>(baseClip->GetEndTime()) : 0.0f;

		const ImVec2 ctrlPos(contentPos.x + 10.0f, contentPos.y + bannerH + 8.0f);
		const float ctrlW = std::min(405.0f, std::max(260.0f, contentSize.x - 20.0f));
		ImGui::SetCursorScreenPos(ctrlPos);
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.10f, 0.14f, 0.82f));
		if (ImGui::BeginChild("AnimationOverlayControls", ImVec2(ctrlW, 134.0f), true, ImGuiWindowFlags_NoScrollbar))
		{
			const char* stateLabels[4] = { "Idle", "Walk", "Run", "Custom" };
			for (int s = 0; s < 4; ++s)
			{
				if (s > 0) ImGui::SameLine();
				const bool selected = (m_studio.previewStateMode == s);
				if (selected)
				{
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.68f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.68f, 0.80f, 1.0f));
				}
				if (ImGui::Button(stateLabels[s]))
				{
					m_studio.previewStateMode = s;
					m_studio.playbackTime = 0.0;
				}
				if (selected) ImGui::PopStyleColor(2);
			}

			if (ImGui::Button(m_studio.isPlaying ? "Pause" : "Play"))
			{
				if (!m_studio.isPlaying && !m_studio.loop && clipDur > 0.001f && m_studio.playbackTime >= static_cast<double>(clipDur) - 0.001)
				{
					m_studio.playbackTime = 0.0;
				}
				m_studio.isPlaying = !m_studio.isPlaying;
			}
			ImGui::SameLine();
			if (ImGui::Button("|<"))
			{
				m_studio.playbackTime = 0.0;
			}
			ImGui::SameLine();
			ImGui::Checkbox("Loop", &m_studio.loop);
			ImGui::SameLine();
			if (ImGui::SmallButton("Reset Cam"))
			{
				ResetStudioCamera();
			}

			ImGui::SetNextItemWidth(130.0f);
			ImGui::SliderFloat("Speed", &m_studio.playbackSpeed, 0.05f, 2.0f, "%.2fx");
			ImGui::SameLine();
			float scrubTime = static_cast<float>(m_studio.playbackTime);
			ImGui::SetNextItemWidth(160.0f);
			if (ImGui::SliderFloat("##TimeScrub", &scrubTime, 0.0f, std::max(0.01f, clipDur), "%.2fs"))
			{
				m_studio.playbackTime = static_cast<double>(scrubTime);
				m_studio.isPlaying = false;
			}

			ImGui::Checkbox("Stance", &m_studio.applyStance);
			ImGui::SameLine();
			ImGui::Checkbox("Lock Root", &m_studio.lockRootXZ);
			ImGui::SameLine();
			ImGui::Checkbox("Props", &m_studio.showAttachedProps);
			ImGui::SameLine();
			ImGui::Checkbox("Skel", &m_studio.showSkeleton);
			ImGui::SameLine();
			ImGui::Checkbox("Grid", &m_studio.showGrid);
		}
		ImGui::EndChild();
		ImGui::PopStyleColor();

		// Full-canvas camera orbit / pan / zoom area placed after controls so HUD clicks take priority cleanly
		ImGui::SetCursorScreenPos(contentPos);
		ImGui::SetNextItemAllowOverlap();
		ImGui::InvisibleButton("AnimationViewportCanvas", contentSize);
		const bool isHovered = ImGui::IsItemHovered();
		const bool isActive = ImGui::IsItemActive();

		if (isActive && ImGui::IsMouseDragging(ImGuiMouseButton_Right))
		{
			const ImVec2 delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Right);
			ImGui::ResetMouseDragDelta(ImGuiMouseButton_Right);
			m_studio.camYaw += delta.x * 0.008f;
			m_studio.camPitch = std::clamp(m_studio.camPitch + delta.y * 0.008f, -1.45f, 1.45f);
		}
		if (isActive && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
		{
			const ImVec2 delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Middle);
			ImGui::ResetMouseDragDelta(ImGuiMouseButton_Middle);
			m_studio.camTarget.y += delta.y * 0.01f;
		}
		if (isHovered)
		{
			const float wheel = ImGui::GetIO().MouseWheel;
			if (std::abs(wheel) > 0.01f)
			{
				m_studio.camDist = std::clamp(m_studio.camDist - wheel * 0.6f, 1.2f, 80.0f);
			}
		}

		// Bottom-right navigation hint
		const char* hint = "RMB: Orbit | MMB: Pan Y | Wheel: Zoom";
		const ImVec2 hintSize = ImGui::CalcTextSize(hint);
		dl->AddText(
			ImVec2(contentPos.x + contentSize.x - hintSize.x - 12.0f, contentPos.y + contentSize.y - hintSize.y - 6.0f),
			IM_COL32(180, 185, 195, 210),
			hint
		);
	}

	void AnimatorComponent::DrawAnimationStudioEditorUI(GameContext& gameContext)
	{
		EnsureStudioDefaults();
		ImGui::PushID(this);

		ImGui::TextColored(ImVec4(0.45f, 0.88f, 1.0f, 1.0f), "Animation & Stance Studio");
		if (!m_studio.statusMessage.empty())
		{
			ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.0f), "%s", m_studio.statusMessage.c_str());
		}
		ImGui::Separator();

		auto DrawClipCombo = [&](const char* label, std::string& targetClip, bool allowInherit) -> bool
		{
			bool changed = false;
			const char* preview = targetClip.empty() ? (allowInherit ? "(Inherit)" : "[None]") : targetClip.c_str();
			if (ImGui::BeginCombo(label, preview))
			{
				if (allowInherit || targetClip.empty())
				{
					const char* emptyLabel = allowInherit ? "(Inherit)" : "[None]";
					if (ImGui::Selectable(emptyLabel, targetClip.empty()))
					{
						targetClip.clear();
						changed = true;
					}
				}
				for (const auto& pair : m_animations)
				{
					const bool selected = (targetClip == pair.first);
					if (ImGui::Selectable(pair.first.c_str(), selected))
					{
						targetClip = pair.first;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			return changed;
		};

		if (ImGui::CollapsingHeader("Preview Base Clip & Display", ImGuiTreeNodeFlags_DefaultOpen))
		{
			const char* stateLabels[4] = { "Idle", "Walk", "Run", "Custom" };
			for (int s = 0; s < 4; ++s)
			{
				if (s > 0) ImGui::SameLine();
				const bool selected = (m_studio.previewStateMode == s);
				if (selected)
				{
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.68f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.68f, 0.80f, 1.0f));
				}
				if (ImGui::SmallButton(stateLabels[s]))
				{
					m_studio.previewStateMode = s;
					m_studio.playbackTime = 0.0;
				}
				if (selected) ImGui::PopStyleColor(2);
			}

			std::string pickedClip = ResolveStudioBaseClipName();
			if (DrawClipCombo("Preview Clip", pickedClip, false))
			{
				SelectStudioPreviewClip(pickedClip);
			}
			ImGui::ColorEdit3("Studio Background", m_studio.bgColor);
			ImGui::SliderFloat("Studio Light", &m_studio.lightBrightness, 0.25f, 2.50f, "%.2fx");
			ImGui::Checkbox("Light Follows Camera", &m_studio.lightFollowCamera);
			if (!m_studio.lightFollowCamera)
			{
				ImGui::SliderAngle("Light Angle", &m_studio.lightYaw, -180.0f, 180.0f);
			}
			if (ImGui::Button("Apply Stance to Scene View"))
			{
				SetActiveStance(m_studio.selectedStanceProfileId);
				EvaluateImmediate();
				m_studio.statusMessage = "Applied stance '" + m_studio.selectedStanceProfileId + "' to Scene View.";
				m_studio.statusTimer = 3.0f;
			}
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.30f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.68f, 0.38f, 1.0f));
			if (ImGui::Button("Save Scene"))
			{
				if (m_studio.applyStance && !m_studio.selectedStanceProfileId.empty())
				{
					SetActiveStance(m_studio.selectedStanceProfileId);
				}
				EvaluateImmediate();
				SaveLinkedStanceProfiles();
				gameContext.requestQuickSaveScene = true;
				m_studio.statusMessage = "Saving scene & linked stances...";
				m_studio.statusTimer = 3.5f;
			}
			ImGui::PopStyleColor(2);
		}

		if (ImGui::CollapsingHeader("Stance Pose Profile Editor", ImGuiTreeNodeFlags_DefaultOpen))
		{
			const char* profPreview = m_studio.selectedStanceProfileId.empty() ? "[None]" : m_studio.selectedStanceProfileId.c_str();
			if (ImGui::BeginCombo("Selected Profile", profPreview))
			{
				if (ImGui::Selectable("[None]", m_studio.selectedStanceProfileId.empty()))
				{
					m_studio.selectedStanceProfileId.clear();
				}
				for (const auto& p : m_stanceProfiles)
				{
					const bool sel = (p.id == m_studio.selectedStanceProfileId);
					if (ImGui::Selectable(p.id.c_str(), sel))
					{
						m_studio.selectedStanceProfileId = p.id;
					}
				}
				ImGui::EndCombo();
			}

			if (ImGui::SmallButton("Set Active"))
			{
				SetActiveStance(m_studio.selectedStanceProfileId);
				EvaluateImmediate();
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("+ New"))
			{
				StancePoseProfile added;
				added.id = "Stance_" + std::to_string(m_stanceProfiles.size());
				added.idle.clipName = ResolveStudioBaseClipName();
				m_stanceProfiles.push_back(added);
				m_studio.selectedStanceProfileId = added.id;
			}
			ImGui::SameLine();
			StancePoseProfile* prof = FindStanceProfileMutable(m_studio.selectedStanceProfileId);
			if (prof && ImGui::SmallButton("Duplicate"))
			{
				StancePoseProfile copy = *prof;
				copy.id = prof->id + "_Copy";
				copy.assetPath.clear();
				m_stanceProfiles.push_back(std::move(copy));
				m_studio.selectedStanceProfileId = m_stanceProfiles.back().id;
				prof = FindStanceProfileMutable(m_studio.selectedStanceProfileId);
			}
			if (prof)
			{
				ImGui::SameLine();
				if (ImGui::SmallButton("Delete"))
				{
					const std::string removeId = prof->id;
					RemoveStanceProfile(removeId);
					m_studio.selectedStanceProfileId = m_stanceProfiles.empty() ? std::string() : m_stanceProfiles.front().id;
					prof = FindStanceProfileMutable(m_studio.selectedStanceProfileId);
				}
			}

			if (ImGui::SmallButton("Import JSON"))
			{
				const std::wstring file = EditorUtils::OpenFileDialog(
					L"Stance JSON\0*.json\0All Files\0*.*\0",
					gameContext.deviceResources.GetWindow()
				);
				if (!file.empty())
				{
					StancePoseProfile imported;
					const std::string relPath = StringUtils::ToString(EditorUtils::MakeRelativePath(file));
					if (LoadStanceProfileFromFile(relPath, imported) && !imported.id.empty())
					{
						imported.assetPath = NormalizeStanceAssetPath(relPath);
						AddOrUpdateStanceProfile(imported);
						m_studio.selectedStanceProfileId = imported.id;
						prof = FindStanceProfileMutable(m_studio.selectedStanceProfileId);
						m_studio.statusMessage = "Imported & linked '" + imported.id + "' (click Save Scene to keep).";
						m_studio.statusTimer = 4.0f;
					}
				}
			}
			if (prof)
			{
				ImGui::SameLine();
				if (ImGui::SmallButton("Save Stance JSON"))
				{
					const std::string targetPath = ResolveProfileSavePath(*prof);
					prof->assetPath = targetPath;
					if (SaveStanceProfileToFile(*prof, targetPath))
					{
						m_studio.statusMessage = "Saved & linked " + targetPath + " (click Save Scene to keep in scene).";
						m_studio.statusTimer = 4.5f;
					}
					else
					{
						m_studio.statusMessage = "Failed to save " + targetPath;
						m_studio.statusTimer = 4.0f;
					}
				}
				if (!prof->assetPath.empty())
				{
					ImGui::TextDisabled("Linked: %s", prof->assetPath.c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton("Unlink##StanceAsset"))
					{
						prof->assetPath.clear();
					}
				}
				else
				{
					ImGui::TextDisabled("Stored inline in Scene JSON (click Save Scene or Save Stance JSON).");
				}
			}

			if (prof)
			{
				ImGui::Separator();
				if (m_studio.profileIdDraftOwner != prof->id)
				{
					m_studio.profileIdDraft = prof->id;
					m_studio.profileIdDraftOwner = prof->id;
				}
				const bool enterPressed = ImGui::InputText("Profile Id", &m_studio.profileIdDraft, ImGuiInputTextFlags_EnterReturnsTrue);
				if (enterPressed || ImGui::IsItemDeactivatedAfterEdit())
				{
					if (!m_studio.profileIdDraft.empty() && m_studio.profileIdDraft != prof->id && FindStanceProfile(m_studio.profileIdDraft) == nullptr)
					{
						if (m_activeStanceProfileId == prof->id) m_activeStanceProfileId = m_studio.profileIdDraft;
						prof->id = m_studio.profileIdDraft;
						m_studio.selectedStanceProfileId = m_studio.profileIdDraft;
						m_studio.profileIdDraftOwner = m_studio.profileIdDraft;
					}
					else
					{
						m_studio.profileIdDraft = prof->id;
					}
				}
				ImGui::Checkbox("Is Additive", &prof->isAdditive);
				if (ImGui::Checkbox("Feather Spine", &prof->featherSpine))
				{
					m_studio.cachedMaskBoneCount = 0;
				}
				if (prof->featherSpine)
				{
					ImGui::Checkbox("Stabilize Head Gaze (Mesh-Space)", &prof->stabilizeHeadInMeshSpace);
				}
				ImGui::Checkbox("Apply During Jump", &prof->applyDuringJump);
				ImGui::DragFloat("Walk Ref Speed", &prof->walkRefSpeed, 0.25f, 0.5f, 60.0f);
				ImGui::DragFloat("Run Speed Threshold", &prof->runSpeedThreshold, 0.5f, 0.5f, 100.0f);
				ImGui::SliderFloat("Auto-Release Angle", &prof->meshSpaceMaxTwistDeg, 0.0f, 180.0f, "%.0f deg");
				if (ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("Smoothly relaxes Mesh-Space Anti-Swing when spine/hip turns past half this angle (0 = off).");
				}

				ImGui::Separator();
				int activeStanceState = m_studio.previewStateMode;
				if (m_studio.previewStateMode == 3)
				{
					ImGui::TextUnformatted("Overlay Stance For Custom Clip:");
					const char* subNames[4] = { "Idle##Sub", "Walk##Sub", "Run##Sub", "Off##Sub" };
					for (int k = 0; k < 4; ++k)
					{
						if (k > 0) ImGui::SameLine();
						ImGui::RadioButton(subNames[k], &m_studio.customStanceState, k);
					}
					activeStanceState = m_studio.customStanceState;
				}
				else
				{
					const char* stateTitles[3] = { "Editing State: IDLE", "Editing State: WALK", "Editing State: RUN" };
					ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.35f, 1.0f), "%s", stateTitles[activeStanceState]);
				}

				if (activeStanceState >= 0 && activeStanceState <= 2)
				{
					StancePoseState* editState = &prof->idle;
					if (activeStanceState == 1) editState = &prof->walk;
					else if (activeStanceState == 2) editState = &prof->run;

					DrawClipCombo("Stance Clip", editState->clipName, activeStanceState > 0);
					ImGui::SliderFloat("Stance Weight", &editState->weight, 0.0f, 1.0f);

					if (activeStanceState == 0)
					{
						int splitIdx = static_cast<int>(prof->splitBone);
						if (ImGui::Combo("Split Bone", &splitIdx, kHumanoidBoneNames, kHumanoidBoneCount))
						{
							prof->splitBone = static_cast<HumanoidBone>(splitIdx);
							prof->idle.overrideSplitBone = false;
							prof->idle.splitBone = prof->splitBone;
							m_studio.cachedMaskBoneCount = 0;
						}
					}
					else
					{
						const HumanoidBone inheritedSplit = ResolveEffectiveSplitBone(*prof, activeStanceState - 1);
						const std::string inheritLabel = std::string("(Inherit: ") + GetHumanoidBoneName(static_cast<int>(inheritedSplit)) + ")";
						const char* splitPreview = editState->overrideSplitBone
							? GetHumanoidBoneName(static_cast<int>(editState->splitBone))
							: inheritLabel.c_str();
						if (ImGui::BeginCombo("Split Bone", splitPreview))
						{
							if (ImGui::Selectable(inheritLabel.c_str(), !editState->overrideSplitBone))
							{
								editState->overrideSplitBone = false;
								m_studio.cachedMaskBoneCount = 0;
							}
							for (int bi = 0; bi < kHumanoidBoneCount; ++bi)
							{
								const bool sel = editState->overrideSplitBone && static_cast<int>(editState->splitBone) == bi;
								if (ImGui::Selectable(kHumanoidBoneNames[bi], sel))
								{
									editState->overrideSplitBone = true;
									editState->splitBone = static_cast<HumanoidBone>(bi);
									m_studio.cachedMaskBoneCount = 0;
								}
							}
							ImGui::EndCombo();
						}
					}

					ImGui::Checkbox("Mesh-Space Blend (Anti-Swing)", &editState->meshSpaceBlend);
					if (ImGui::IsItemHovered())
					{
						ImGui::SetTooltip("Blends split bone orientation in character space so spine twist stops swinging the arm.");
					}
					ImGui::Checkbox("Freeze Stance Frame", &editState->freezeClip);
					if (editState->freezeClip)
					{
						std::string resolvedStanceClip = editState->clipName;
						if (resolvedStanceClip.empty() && activeStanceState >= 1)
						{
							resolvedStanceClip = (!prof->walk.clipName.empty() && HasAnimation(prof->walk.clipName))
								? prof->walk.clipName
								: prof->idle.clipName;
						}
						if (resolvedStanceClip.empty() && activeStanceState == 2)
						{
							resolvedStanceClip = prof->idle.clipName;
						}
						const DX::AnimationSDKMESH* stanceClipObj = FindAnimationWithPrefix(resolvedStanceClip);
						const float maxDur = stanceClipObj ? std::max(0.05f, static_cast<float>(stanceClipObj->GetEndTime())) : 5.0f;
						ImGui::SliderFloat("Stance Ref Time", &editState->referenceTime, 0.0f, maxDur, "%.2fs");
					}

					ImGui::Separator();
					ImGui::TextUnformatted("Bone Rotation Offsets:");
					if (activeStanceState > 0 && editState->boneOffsets.empty())
					{
						ImGui::TextDisabled("Inheriting offsets from %s", (activeStanceState == 1 || prof->walk.boneOffsets.empty()) ? "Idle" : "Walk");
						if (ImGui::SmallButton("Customize (Copy Inherited)"))
						{
							if (activeStanceState == 1)
							{
								editState->boneOffsets = prof->idle.boneOffsets;
							}
							else
							{
								editState->boneOffsets = prof->walk.boneOffsets.empty() ? prof->idle.boneOffsets : prof->walk.boneOffsets;
							}
						}
					}

					if (ImGui::SmallButton("+ Add Bone"))
					{
						editState->boneOffsets.push_back(BoneRotationOffset{});
					}
					auto AddBoneChain = [&](const char* btnLabel, std::initializer_list<HumanoidBone> chain)
					{
						ImGui::SameLine();
						if (ImGui::SmallButton(btnLabel))
						{
							for (HumanoidBone targetBone : chain)
							{
								if (!ContainsBoneOffset(editState->boneOffsets, targetBone))
								{
									BoneRotationOffset added;
									added.bone = targetBone;
									editState->boneOffsets.push_back(added);
								}
							}
						}
					};
					AddBoneChain("+ Right Arm", { HumanoidBone::RightShoulder, HumanoidBone::RightArm, HumanoidBone::RightForeArm, HumanoidBone::RightHand });
					AddBoneChain("+ Left Arm", { HumanoidBone::LeftShoulder, HumanoidBone::LeftArm, HumanoidBone::LeftForeArm, HumanoidBone::LeftHand });
					AddBoneChain("+ Spine", { HumanoidBone::Spine, HumanoidBone::Spine1, HumanoidBone::Spine2 });

					if (activeStanceState > 0)
					{
						if (ImGui::SmallButton("Copy From Idle"))
						{
							editState->boneOffsets = prof->idle.boneOffsets;
						}
						if (activeStanceState == 2)
						{
							ImGui::SameLine();
							if (ImGui::SmallButton("Copy From Walk"))
							{
								editState->boneOffsets = prof->walk.boneOffsets;
							}
						}
					}

					// Scope BoneOffsets row indices separately from ClipRules so `"X"` delete IDs never collide.
					ImGui::PushID("StudioBoneOffsets");
					int removeOffIdx = -1;
					for (size_t oi = 0; oi < editState->boneOffsets.size(); ++oi)
					{
						BoneRotationOffset& off = editState->boneOffsets[oi];
						ImGui::PushID(static_cast<int>(oi));
						int bIdx = static_cast<int>(off.bone);
						ImGui::SetNextItemWidth(110.0f);
						if (ImGui::Combo("##Bone", &bIdx, kHumanoidBoneNames, kHumanoidBoneCount))
						{
							off.bone = static_cast<HumanoidBone>(bIdx);
						}
						ImGui::SameLine();
						ImGui::SetNextItemWidth(190.0f);
						ImGui::DragFloat3("##Deg", &off.rotationDeg.x, 0.5f, -180.0f, 180.0f, "%.1f");
						ImGui::SameLine();
						if (ImGui::SmallButton("Zero##StudioBoneOff"))
						{
							off.rotationDeg = DirectX::SimpleMath::Vector3::Zero;
						}
						ImGui::SameLine();
						if (ImGui::SmallButton("X##RemoveStudioBoneOff"))
						{
							removeOffIdx = static_cast<int>(oi);
						}
						ImGui::PopID();
					}
					if (removeOffIdx >= 0)
					{
						editState->boneOffsets.erase(editState->boneOffsets.begin() + removeOffIdx);
					}
					ImGui::PopID();
				}

				if (DrawStanceClipRulesUI(*prof, FindMatchingStanceRule(*prof, ResolveStudioBaseClipName())))
				{
					m_studio.cachedMaskBoneCount = 0;
				}
			}
			else
			{
				ImGui::TextDisabled("No StancePoseProfile selected. Click '+ New' to author a stance.");
			}
		}

		if (ImGui::CollapsingHeader("Clips & AnimSet"))
		{
			if (ImGui::InputText("Base AnimSet Path", &m_baseAnimSetPath))
			{
				ReloadAllAnimations();
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse##StudioAnimSet"))
			{
				const std::wstring file = EditorUtils::OpenFileDialog(
					L"AnimSet JSON\0*.json\0All Files\0*.*\0",
					gameContext.deviceResources.GetWindow()
				);
				if (!file.empty())
				{
					SetBaseAnimSetPath(StringUtils::ToString(EditorUtils::MakeRelativePath(file)));
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Reload##StudioAnimSet"))
			{
				ReloadAllAnimations();
			}

			int retargetModeInt = static_cast<int>(m_translationRetargetMode);
			const char* retargetModeLabels[] = { "Animation (Raw)", "SkeletonScaledRoot (Proportion-Safe)" };
			if (ImGui::Combo("Translation Retarget", &retargetModeInt, retargetModeLabels, 2))
			{
				SetTranslationRetargetMode(static_cast<DX::TranslationRetargetMode>(retargetModeInt));
			}

			ImGui::PushID("StudioClipsList");
			std::string animToRemove;
			for (const auto& pair : m_animations)
			{
				const bool isOverride = m_animationPaths.find(pair.first) != m_animationPaths.end();
				const bool isBase = m_baseAnimationPaths.find(pair.first) != m_baseAnimationPaths.end();
				const char* originTag = isOverride ? "[Override]" : (isBase ? "[Base]" : "[Direct]");

				ImGui::PushID(pair.first.c_str());
				if (ImGui::SmallButton("Preview"))
				{
					SelectStudioPreviewClip(pair.first);
					m_studio.isPlaying = true;
				}
				ImGui::SameLine();
				ImGui::Text("%s %s", pair.first.c_str(), originTag);
				ImGui::SameLine();
				if (isOverride || !isBase)
				{
					if (ImGui::SmallButton(isOverride && isBase ? "Revert" : "Remove"))
					{
						animToRemove = pair.first;
					}
				}
				else
				{
					ImGui::TextDisabled("(Base Set)");
					if (ImGui::IsItemHovered())
					{
						ImGui::SetTooltip("Defined in Base AnimSet JSON.");
					}
				}
				ImGui::PopID();
			}
			ImGui::PopID();
			if (!animToRemove.empty())
			{
				RemoveAnimation(animToRemove);
			}

			ImGui::Separator();
			static std::string studioNewAnimName;
			ImGui::InputText("New Anim Name##Studio", &studioNewAnimName);
			if (ImGui::Button("Load Animation...##Studio"))
			{
				const std::wstring file = EditorUtils::OpenFileDialog(
					L"Animation Files\0*.sdkmesh_anim\0All Files\0*.*\0",
					gameContext.deviceResources.GetWindow()
				);
				if (!file.empty())
				{
					std::string name = studioNewAnimName;
					if (name.empty()) name = "Anim" + std::to_string(m_animations.size());
					LoadAnimation(name, EditorUtils::MakeRelativePath(file).c_str());
					if (HasAnimation(name))
					{
						m_studio.statusMessage = "Loaded clip '" + name + "' (click Save Scene to keep).";
						m_studio.statusTimer = 4.0f;
						studioNewAnimName.clear();
					}
				}
			}
		}

		ImGui::PopID();
	}
#else
	void AnimatorComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif
}
