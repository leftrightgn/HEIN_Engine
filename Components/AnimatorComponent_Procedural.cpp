//--------------------------------------------------------------------------------------
// File: AnimatorComponent_Procedural.cpp
// Author: HEIN SOE KHANT
//--------------------------------------------------------------------------------------
#include "pch.h"
#include "AnimatorComponent.h"
#include "Common/SkeletonProfile.h"
#include "Common/StringUtils.h"
#include "Components/RigidBodyComponent.h"
#include "Components/SkinnedModelComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#include "System/PhysicsSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif

namespace HEIN
{
AnimatorComponent::~AnimatorComponent()
{
	if (m_idleVariant.phase == IdleVariantSettings::Phase::IdleBreak)
	{
		SetPoseSourcePaused(false);
	}
}

void AnimatorComponent::Start()
{
	EnsureModelBound();
	m_ik.boneCacheDirty = true;
	StartIdleVariant();
}

// ============================================================================
// Integrated Idle Variant Module
// ============================================================================
float AnimatorComponent::RollIdleBaseHoldDuration()
{
	const float safeMin = std::max(0.5f, m_idleVariant.minBaseHoldSeconds);
	const float safeMax = std::max(safeMin, m_idleVariant.maxBaseHoldSeconds);
	if ((safeMax - safeMin) <= 0.001f)
	{
		return safeMin;
	}
	std::uniform_real_distribution<float> dist(safeMin, safeMax);
	return dist(m_idleVariant.rng);
}

std::string AnimatorComponent::PickNextIdleClip(
	const std::vector<std::string>& pool,
	const std::string& avoidClip
) const
{
	std::vector<std::string> candidates;
	candidates.reserve(pool.size());
	for (const std::string& clipName : pool)
	{
		if (!clipName.empty() && HasAnimation(clipName))
		{
			candidates.push_back(clipName);
		}
	}
	if (candidates.empty()) return "";
	if (candidates.size() == 1) return candidates[0];

	std::vector<std::string> nonRepeating;
	nonRepeating.reserve(candidates.size());
	for (const std::string& clipName : candidates)
	{
		if (clipName != avoidClip)
		{
			nonRepeating.push_back(clipName);
		}
	}
	const std::vector<std::string>& pickFrom = nonRepeating.empty() ? candidates : nonRepeating;
	std::uniform_int_distribution<size_t> dist(0, pickFrom.size() - 1);
	return pickFrom[dist(const_cast<std::mt19937&>(m_idleVariant.rng))];
}

bool AnimatorComponent::IsLocomotionAtRestForIdle() const
{
	// Yield immediately whenever combat or another system disables locomotion or activates an upper-body overlay.
	if (!IsLocomotionDriven() || IsOverlayActive())
	{
		return false;
	}
	const float maxSpeedSq = m_idleVariant.maxIdleSpeed * m_idleVariant.maxIdleSpeed;
	const LocomotionIntent& intent = GetLocomotionIntent();
	if (intent.desiredVelocity.LengthSquared() > maxSpeedSq ||
		intent.currentVelocity.LengthSquared() > maxSpeedSq)
	{
		return false;
	}
	if (m_owner)
	{
		if (const auto* rb = m_owner->GetComponent<RigidBodyComponent>())
		{
			const DirectX::SimpleMath::Vector3 vel = rb->GetVelocity();
			if (std::abs(vel.y) > 0.5f) return false;
			if ((vel.x * vel.x + vel.z * vel.z) > maxSpeedSq) return false;
		}
	}
	return true;
}

void AnimatorComponent::CancelIdleVariantToLocomotion()
{
	if (m_idleVariant.phase == IdleVariantSettings::Phase::IdleBreak)
	{
		SetPoseSourcePaused(false);
	}
	m_idleVariant.phase = IdleVariantSettings::Phase::BaseIdle;
	m_idleVariant.stateTimer = 0.0f;
	m_idleVariant.activeClipName.clear();
}

void AnimatorComponent::StartIdleVariant()
{
	m_idleVariant.phase = IdleVariantSettings::Phase::BaseIdle;
	m_idleVariant.stateTimer = 0.0f;
	m_idleVariant.targetHoldDuration = RollIdleBaseHoldDuration();
	m_idleVariant.initializedPlayback = false;
	if (!m_owner || !m_idleVariant.enabled) return;

	if (m_idleVariant.applyActorTimeScale)
	{
		m_owner->SetLocalTimeScale(std::clamp(m_idleVariant.actorTimeScale, 0.25f, 2.0f));
	}
	if (!m_idleVariant.requireLocomotionIdle)
	{
		ReturnToBaseIdle(true);
	}
}

void AnimatorComponent::ReturnToBaseIdle(bool instant)
{
	if (m_idleVariant.requireLocomotionIdle)
	{
		SetPoseSourcePaused(false);
	}
	std::string baseClip = PickNextIdleClip(m_idleVariant.baseIdleClips, m_idleVariant.lastBaseClip);
	if (baseClip.empty() && HasAnimation("Idle"))
	{
		baseClip = "Idle";
	}
	if (!baseClip.empty())
	{
		if (instant || !HasEvaluatedPose())
		{
			ChangeAnimation(baseClip);
		}
		else
		{
			CrossfadeAnimation(baseClip, std::max(0.05f, m_idleVariant.blendOutDuration), false);
		}
		m_idleVariant.lastBaseClip = baseClip;
		m_idleVariant.activeClipName = baseClip;
		m_idleVariant.initializedPlayback = true;
	}
	m_idleVariant.phase = IdleVariantSettings::Phase::BaseIdle;
	m_idleVariant.stateTimer = 0.0f;
	m_idleVariant.targetHoldDuration = RollIdleBaseHoldDuration();
}

void AnimatorComponent::TriggerRandomIdleBreakNow()
{
	if (m_idleVariant.requireLocomotionIdle && !IsLocomotionAtRestForIdle())
	{
		return;
	}
	std::string nextClip = PickNextIdleClip(m_idleVariant.idleBreakClips, m_idleVariant.lastBreakClip);
	if (!nextClip.empty())
	{
		if (m_idleVariant.requireLocomotionIdle)
		{
			SetPoseSourcePaused(true);
		}
		CrossfadeAnimation(nextClip, std::max(0.05f, m_idleVariant.blendInDuration), true);
		m_idleVariant.lastBreakClip = nextClip;
		m_idleVariant.activeClipName = nextClip;
		m_idleVariant.phase = IdleVariantSettings::Phase::IdleBreak;
		m_idleVariant.stateTimer = 0.0f;
		m_idleVariant.initializedPlayback = true;
		return;
	}
	if (m_idleVariant.baseIdleClips.size() > 1)
	{
		ReturnToBaseIdle(false);
	}
}

void AnimatorComponent::UpdateIdleVariant(float deltaTime)
{
	if (!m_owner || !m_idleVariant.enabled) return;
	const float dt = std::max(0.0f, deltaTime);

	if (m_idleVariant.applyActorTimeScale)
	{
		m_owner->SetLocalTimeScale(std::clamp(m_idleVariant.actorTimeScale, 0.25f, 2.0f));
	}
	if (m_idleVariant.requireLocomotionIdle)
	{
		if (!IsLocomotionAtRestForIdle())
		{
			CancelIdleVariantToLocomotion();
			return;
		}
		if (m_idleVariant.phase == IdleVariantSettings::Phase::IdleBreak && !IsPoseSourcePaused())
		{
			m_idleVariant.phase = IdleVariantSettings::Phase::BaseIdle;
			m_idleVariant.stateTimer = 0.0f;
			m_idleVariant.activeClipName.clear();
			return;
		}
		if (m_idleVariant.phase == IdleVariantSettings::Phase::BaseIdle && !IsCurrentAnimationLooping())
		{
			m_idleVariant.stateTimer = 0.0f;
			return;
		}
	}
	else if (!m_idleVariant.initializedPlayback)
	{
		ReturnToBaseIdle(true);
	}

	m_idleVariant.stateTimer += dt;
	if (m_idleVariant.phase == IdleVariantSettings::Phase::BaseIdle)
	{
		if (m_idleVariant.stateTimer >= m_idleVariant.targetHoldDuration)
		{
			TriggerRandomIdleBreakNow();
		}
		return;
	}

	const float clipDuration = GetCurrentAnimationDuration();
	const float clipTime = GetCurrentAnimationTime();
	const float safeLead = std::clamp(m_idleVariant.earlyReturnLeadTime, 0.05f, std::max(0.05f, clipDuration * 0.45f));
	const bool nearEnd = (clipDuration > 0.10f) && ((clipDuration - clipTime) <= safeLead);
	const bool timedOut = (clipDuration > 0.10f)
		? (m_idleVariant.stateTimer >= clipDuration + 0.15f)
		: (m_idleVariant.stateTimer >= 3.0f);
	if (nearEnd || timedOut)
	{
		ReturnToBaseIdle(false);
	}
}

// ============================================================================
// Integrated Whole-Body Two-Bone IK Post-Pass
// ============================================================================
void AnimatorComponent::EnsureDefaultFootIKChains()
{
	if (!m_ik.chains.empty()) return;
	const auto& profile = SkeletonProfile::DefaultMixamo();
	m_ik.chains.push_back({ profile.leftFoot, profile.leftLeg, profile.leftUpLeg, profile.leftToe, 1.0f, 0.0f, true });
	m_ik.chains.push_back({ profile.rightFoot, profile.rightLeg, profile.rightUpLeg, profile.rightToe, 1.0f, 0.0f, true });
	m_ik.boneCacheDirty = true;
}

void AnimatorComponent::LateUpdate(float deltaTime)
{
	m_ik.debugLines.clear();
	if (!m_ik.enabled || m_ik.globalWeight <= 0.01f || m_ik.chains.empty()) return;
	SolveWholeBodyIK(deltaTime);
}

void AnimatorComponent::Draw(
	GameContext& gameContext,
	const DirectX::SimpleMath::Matrix& /*world*/,
	const DirectX::SimpleMath::Matrix& /*view*/,
	const DirectX::SimpleMath::Matrix& /*proj*/
)
{
	if (!gameContext.isEditorMode || !gameContext.showColliders) return;
	if (gameContext.debugCollisionRenderer && !m_ik.debugLines.empty())
	{
		for (const auto& line : m_ik.debugLines)
		{
			gameContext.debugCollisionRenderer->QueueLine(line.start, line.end, line.color);
		}
	}
}

void AnimatorComponent::RefreshIKBoneIndexCache(SkinnedModelComponent* model)
{
	if (!model) return;
	m_ik.cachedHipsIdx = -1;
	m_ik.cachedSpineIdx = model->GetBoneIndex(model->GetSkeletonProfile().spine);
	for (auto& chain : m_ik.chains)
	{
		chain.cachedEffectorIdx = model->GetBoneIndex(chain.effectorBoneName);
		chain.cachedMidIdx = model->GetBoneIndex(chain.midBoneName);
		chain.cachedRootIdx = model->GetBoneIndex(chain.rootBoneName);
		chain.cachedToeIdx = chain.toeBoneName.empty() ? -1 : model->GetBoneIndex(chain.toeBoneName);
		if (chain.isFoot && m_ik.cachedHipsIdx < 0 && chain.cachedRootIdx >= 0)
		{
			m_ik.cachedHipsIdx = model->GetParentBoneIndex(chain.cachedRootIdx);
		}
	}
	m_ik.cachedModelVersion = model->GetModelVersion();
	m_ik.boneCacheDirty = false;
}

bool AnimatorComponent::QueryIKGroundHeight(
	const DirectX::SimpleMath::Vector3& pos,
	float& outHeight,
	DirectX::SimpleMath::Vector3* outNormal
) const
{
	ActorManager* actorMgr = m_owner ? m_owner->GetActorManager() : nullptr;
	if (!actorMgr) return false;
	const ActorID ignoredID = m_owner ? m_owner->GetID() : INVALID_ACTOR_ID;
	return PhysicsSystem::QueryGroundHeight(*actorMgr, pos, outHeight, outNormal, ignoredID);
}

void AnimatorComponent::SolveWholeBodyIK(float deltaTime)
{
	SkinnedModelComponent* model = ResolveTargetModel();
	if (!model) return;

	const DirectX::SimpleMath::Matrix* currentLocalBones = model->GetCurrentLocalBones();
	const size_t boneCount = model->GetBoneCount();
	if (!currentLocalBones || boneCount == 0) return;

	TransformComponent* transform = m_owner ? m_owner->GetComponent<TransformComponent>() : nullptr;
	if (!transform) return;

	m_ik.modifiedBones.assign(currentLocalBones, currentLocalBones + boneCount);
	const DirectX::SimpleMath::Matrix actorWorld = transform->GetWorldMatrix();

	if (m_ik.boneCacheDirty || m_ik.cachedModelVersion != model->GetModelVersion())
	{
		RefreshIKBoneIndexCache(model);
	}

	auto ComputeBoneWorldMat = [&](int idx) -> DirectX::SimpleMath::Matrix
	{
		DirectX::SimpleMath::Matrix m = m_ik.modifiedBones[idx];
		for (int p = model->GetParentBoneIndex(idx); p >= 0; p = model->GetParentBoneIndex(p))
		{
			m = m * m_ik.modifiedBones[p];
		}
		return m * actorWorld;
	};

	bool actorGrounded = true;
	if (auto* rb = m_owner->GetComponent<RigidBodyComponent>())
	{
		actorGrounded = rb->IsGrounded();
	}

	// Verify animated torso uprightness before ground IK so knockdown/roll poses ease offsets cleanly back to zero.
	bool poseSupportsGroundIK = actorGrounded;
	if (m_ik.cachedHipsIdx >= 0 && m_ik.cachedHipsIdx < static_cast<int>(boneCount))
	{
		const DirectX::SimpleMath::Matrix rawHipsWorld = ComputeBoneWorldMat(m_ik.cachedHipsIdx);
		DirectX::SimpleMath::Vector3 torsoUp(rawHipsWorld._21, rawHipsWorld._22, rawHipsWorld._23);
		if (m_ik.cachedSpineIdx >= 0 && m_ik.cachedSpineIdx < static_cast<int>(boneCount) && m_ik.cachedSpineIdx != m_ik.cachedHipsIdx)
		{
			torsoUp = ComputeBoneWorldMat(m_ik.cachedSpineIdx).Translation() - rawHipsWorld.Translation();
		}
		if (torsoUp.LengthSquared() > 1e-6f)
		{
			torsoUp.Normalize();
			if (torsoUp.y < 0.72f) poseSupportsGroundIK = false;
		}
	}

	if (!poseSupportsGroundIK)
	{
		const float decay = std::exp(-25.0f * std::max(0.0f, deltaTime));
		m_ik.pelvisOffset *= decay;
		for (auto& chain : m_ik.chains) chain.currentOffset *= decay;
		if (m_ik.cachedHipsIdx >= 0 && m_ik.cachedHipsIdx < static_cast<int>(boneCount) && std::abs(m_ik.pelvisOffset) > 0.0005f)
		{
			DirectX::SimpleMath::Matrix hipsParentModel = DirectX::SimpleMath::Matrix::Identity;
			for (int p = model->GetParentBoneIndex(m_ik.cachedHipsIdx); p >= 0; p = model->GetParentBoneIndex(p))
			{
				hipsParentModel = hipsParentModel * m_ik.modifiedBones[p];
			}
			const DirectX::SimpleMath::Matrix hipsParentWorld = hipsParentModel * actorWorld;
			DirectX::SimpleMath::Matrix hipsWorld = m_ik.modifiedBones[m_ik.cachedHipsIdx] * hipsParentWorld;
			hipsWorld._42 += m_ik.pelvisOffset;
			m_ik.modifiedBones[m_ik.cachedHipsIdx] = hipsWorld * hipsParentWorld.Invert();
			model->OverrideBones(m_ik.modifiedBones.data());
		}
		return;
	}

	float targetPelvisOffset = 0.0f;
	for (const auto& chain : m_ik.chains)
	{
		if (!chain.isFoot) continue;
		const float w = std::clamp(chain.weight * m_ik.globalWeight, 0.0f, 1.0f);
		if (w <= 0.001f) continue;
		if (chain.cachedRootIdx >= 0 && chain.cachedMidIdx >= 0 && chain.cachedEffectorIdx >= 0)
		{
			const float uLen = DirectX::SimpleMath::Vector3::Distance(ComputeBoneWorldMat(chain.cachedRootIdx).Translation(), ComputeBoneWorldMat(chain.cachedMidIdx).Translation());
			const float lLen = DirectX::SimpleMath::Vector3::Distance(ComputeBoneWorldMat(chain.cachedMidIdx).Translation(), ComputeBoneWorldMat(chain.cachedEffectorIdx).Translation());
			const float footLift = ComputeBoneWorldMat(chain.cachedEffectorIdx).Translation().y - actorWorld.Translation().y;
			if (footLift > (uLen + lLen) * 0.22f) continue;
		}
		targetPelvisOffset = std::min(targetPelvisOffset, chain.currentOffset);
	}

	const float pelvisLerp = std::clamp(1.0f - std::exp(-12.0f * deltaTime), 0.0f, 1.0f);
	m_ik.pelvisOffset += (targetPelvisOffset - m_ik.pelvisOffset) * pelvisLerp;
	if (m_ik.cachedHipsIdx >= 0 && m_ik.cachedHipsIdx < static_cast<int>(boneCount) && std::abs(m_ik.pelvisOffset) > 0.0005f)
	{
		DirectX::SimpleMath::Matrix hipsParentModel = DirectX::SimpleMath::Matrix::Identity;
		for (int p = model->GetParentBoneIndex(m_ik.cachedHipsIdx); p >= 0; p = model->GetParentBoneIndex(p))
		{
			hipsParentModel = hipsParentModel * m_ik.modifiedBones[p];
		}
		const DirectX::SimpleMath::Matrix hipsParentWorld = hipsParentModel * actorWorld;
		DirectX::SimpleMath::Matrix hipsWorld = m_ik.modifiedBones[m_ik.cachedHipsIdx] * hipsParentWorld;
		hipsWorld._42 += m_ik.pelvisOffset;
		m_ik.modifiedBones[m_ik.cachedHipsIdx] = hipsWorld * hipsParentWorld.Invert();
	}

	float actorGroundHeight = 0.0f;
	const bool hasActorGround = QueryIKGroundHeight(actorWorld.Translation(), actorGroundHeight);

	for (auto& chain : m_ik.chains)
	{
		const float weight = std::clamp(chain.weight * m_ik.globalWeight, 0.0f, 1.0f);
		if (weight <= 0.001f) continue;
		if (chain.cachedRootIdx < 0 || chain.cachedMidIdx < 0 || chain.cachedEffectorIdx < 0) continue;

		SolveTwoBoneIK(
			model,
			m_ik.modifiedBones.data(),
			chain.cachedRootIdx,
			chain.cachedMidIdx,
			chain.cachedEffectorIdx,
			chain.cachedToeIdx,
			actorWorld,
			hasActorGround,
			actorGroundHeight,
			weight,
			chain.heightOffset,
			chain.isFoot,
			deltaTime,
			chain.currentOffset,
			chain.currentNormal,
			chain.lastHingeAxis
		);
	}

	model->OverrideBones(m_ik.modifiedBones.data());
}

void AnimatorComponent::SolveTwoBoneIK(
	SkinnedModelComponent* model,
	DirectX::SimpleMath::Matrix* localBones,
	int rootIdx,
	int midIdx,
	int effectorIdx,
	int toeIdx,
	const DirectX::SimpleMath::Matrix& worldMatrix,
	bool hasActorGround,
	float actorGroundHeight,
	float weight,
	float heightOffset,
	bool alignToTerrain,
	float deltaTime,
	float& currentOffset,
	DirectX::SimpleMath::Vector3& currentNormal,
	DirectX::SimpleMath::Vector3& lastHingeAxis
)
{
	if (!localBones || !model || weight <= 0.001f) return;
	const int boneCount = static_cast<int>(model->GetBoneCount());
	if (rootIdx < 0 || midIdx < 0 || effectorIdx < 0 ||
		rootIdx >= boneCount || midIdx >= boneCount || effectorIdx >= boneCount) return;
	if (model->GetParentBoneIndex(midIdx) != rootIdx || model->GetParentBoneIndex(effectorIdx) != midIdx) return;

	auto modelMatrix = [&](int idx) -> DirectX::SimpleMath::Matrix
	{
		DirectX::SimpleMath::Matrix m = localBones[idx];
		for (int p = model->GetParentBoneIndex(idx); p >= 0; p = model->GetParentBoneIndex(p))
		{
			m = m * localBones[p];
		}
		return m;
	};

	auto rotateInPlace = [](const DirectX::SimpleMath::Matrix& m, const DirectX::SimpleMath::Matrix& rot) -> DirectX::SimpleMath::Matrix
	{
		DirectX::SimpleMath::Matrix r = m;
		const DirectX::SimpleMath::Vector3 t = m.Translation();
		r.Translation(DirectX::SimpleMath::Vector3::Zero);
		r = r * rot;
		r.Translation(t);
		return r;
	};

	const int rootParent = model->GetParentBoneIndex(rootIdx);
	const DirectX::SimpleMath::Matrix rootParentModel = (rootParent >= 0) ? modelMatrix(rootParent) : DirectX::SimpleMath::Matrix::Identity;
	const DirectX::SimpleMath::Matrix rootParentWorld = rootParentModel * worldMatrix;
	const DirectX::SimpleMath::Matrix rootWorld = localBones[rootIdx] * rootParentWorld;
	const DirectX::SimpleMath::Matrix midWorld = localBones[midIdx] * rootWorld;
	const DirectX::SimpleMath::Matrix effWorld = localBones[effectorIdx] * midWorld;

	const DirectX::SimpleMath::Vector3 rootPos = rootWorld.Translation();
	const DirectX::SimpleMath::Vector3 midPos = midWorld.Translation();
	const DirectX::SimpleMath::Vector3 effPos = effWorld.Translation();

	const float upperLen = DirectX::SimpleMath::Vector3::Distance(rootPos, midPos);
	const float lowerLen = DirectX::SimpleMath::Vector3::Distance(midPos, effPos);
	if (upperLen < 0.0001f || lowerLen < 0.0001f) return;

	DirectX::SimpleMath::Vector3 targetPos = effPos;
	DirectX::SimpleMath::Vector3 footNormal = DirectX::SimpleMath::Vector3::Up;
	float targetOffset = 0.0f;

	float activeWeight = weight;
	if (alignToTerrain)
	{
		const float legLen = upperLen + lowerLen;
		const float animFootLift = (effPos.y - m_ik.pelvisOffset) - worldMatrix.Translation().y;
		const float liftStart = legLen * 0.22f;
		const float liftFull = legLen * 0.42f;
		if (animFootLift > liftStart)
		{
			const float fadeT = std::clamp((animFootLift - liftStart) / std::max(0.001f, liftFull - liftStart), 0.0f, 1.0f);
			activeWeight *= (1.0f - fadeT);
		}
		if (activeWeight <= 0.001f)
		{
			currentOffset *= std::exp(-20.0f * std::max(0.0f, deltaTime));
			return;
		}
	}

	bool isGrounded = true;
	if (m_owner)
	{
		if (auto* rb = m_owner->GetComponent<RigidBodyComponent>())
		{
			if (!rb->IsGrounded()) isGrounded = false;
		}
	}

	if (alignToTerrain && isGrounded && m_owner && m_owner->GetActorManager() != nullptr)
	{
		float groundAtActor = actorGroundHeight;
		DirectX::SimpleMath::Vector3 footDir = worldMatrix.Forward();
		footDir.y = 0.0f;
		if (footDir.LengthSquared() > 1e-6f) footDir.Normalize();

		DirectX::SimpleMath::Vector3 toePos = effPos + footDir * 0.15f;
		DirectX::SimpleMath::Vector3 heelPos = effPos - footDir * 0.05f;
		if (toeIdx >= 0 && toeIdx < boneCount)
		{
			toePos = (modelMatrix(toeIdx) * worldMatrix).Translation();
			footDir = toePos - effPos;
			footDir.y = 0.0f;
			if (footDir.LengthSquared() > 1e-6f)
			{
				footDir.Normalize();
				heelPos = effPos - footDir * 0.05f;
			}
		}

		float toeHeight = 0.0f, heelHeight = 0.0f, ankleHeight = 0.0f;
		DirectX::SimpleMath::Vector3 terrainNormal = DirectX::SimpleMath::Vector3::Up;
		DirectX::SimpleMath::Vector3 ankleNormal = DirectX::SimpleMath::Vector3::Up;
		const bool hitToe = QueryIKGroundHeight(toePos, toeHeight, &terrainNormal);
		const bool hitHeel = QueryIKGroundHeight(heelPos, heelHeight);
		const bool hitAnkle = QueryIKGroundHeight(effPos, ankleHeight, &ankleNormal);

		if (hasActorGround || hitToe || hitHeel || hitAnkle)
		{
			if (!hasActorGround) groundAtActor = hitAnkle ? ankleHeight : (hitToe ? toeHeight : heelHeight);
			if (!hitToe) toeHeight = groundAtActor;
			if (!hitHeel) heelHeight = groundAtActor;
			if (!hitAnkle) ankleHeight = groundAtActor;

			if (hitToe && hitAnkle) footNormal = terrainNormal + ankleNormal;
			else if (hitAnkle) footNormal = ankleNormal;
			else if (hitToe) footNormal = terrainNormal;
			footNormal.Normalize();

			const float optimalAnkleHeight = std::max(ankleHeight, heelHeight + (toeHeight - heelHeight) * 0.25f);
			targetOffset = std::clamp(optimalAnkleHeight - groundAtActor, -5.0f, 5.0f);
		}
	}

	if (std::abs(targetOffset - currentOffset) < 0.01f) targetOffset = currentOffset;
	const float lerpSpeed = std::clamp(1.0f - std::exp(-15.0f * deltaTime), 0.0f, 1.0f);
	currentOffset += (targetOffset - currentOffset) * lerpSpeed;
	currentNormal = DirectX::SimpleMath::Vector3::Lerp(currentNormal, footNormal, lerpSpeed);
	currentNormal.Normalize();

	const float pelvisComp = alignToTerrain ? m_ik.pelvisOffset : 0.0f;
	const float netVerticalOffset = (currentOffset * activeWeight) - pelvisComp + heightOffset;
	if (std::abs(netVerticalOffset) < 0.0005f && std::abs(targetOffset) < 0.0005f &&
		currentNormal.y > 0.999f && std::abs(heightOffset) < 0.0001f)
	{
		return;
	}

	targetPos.y += netVerticalOffset;
	DirectX::SimpleMath::Vector3 toTarget = targetPos - rootPos;
	float dist = toTarget.Length();
	if (dist < 0.0001f) return;

	const float maxDist = (upperLen + lowerLen) * 0.999f;
	const float minDist = std::min(maxDist, std::abs(upperLen - lowerLen) + 0.001f);
	dist = std::clamp(dist, minDist, maxDist);
	toTarget.Normalize();
	targetPos = rootPos + toTarget * dist;

	DirectX::SimpleMath::Vector3 U = midPos - rootPos; U.Normalize();
	DirectX::SimpleMath::Vector3 L = effPos - midPos; L.Normalize();

	DirectX::SimpleMath::Vector3 lateralAxis = worldMatrix.Right();
	if (lateralAxis.LengthSquared() > 1e-6f) lateralAxis.Normalize();
	else lateralAxis = DirectX::SimpleMath::Vector3::Right;

	DirectX::SimpleMath::Vector3 referenceHinge = lateralAxis - U * lateralAxis.Dot(U);
	if (referenceHinge.LengthSquared() > 1e-4f) referenceHinge.Normalize();
	else referenceHinge = lateralAxis;

	DirectX::SimpleMath::Vector3 naturalHinge = U.Cross(L);
	const float hingeMag = naturalHinge.Length();
	DirectX::SimpleMath::Vector3 axis;
	if (hingeMag > 1e-4f)
	{
		naturalHinge /= hingeMag;
		if (naturalHinge.Dot(referenceHinge) < 0.0f) referenceHinge = -referenceHinge;
		const float blendFactor = std::clamp(hingeMag / 0.25f, 0.0f, 1.0f);
		axis = DirectX::SimpleMath::Vector3::Lerp(referenceHinge, naturalHinge, blendFactor);
		axis.Normalize();
	}
	else
	{
		if (lastHingeAxis.LengthSquared() > 0.5f && referenceHinge.Dot(lastHingeAxis) < 0.0f) referenceHinge = -referenceHinge;
		axis = referenceHinge;
	}
	lastHingeAxis = axis;

	const float curBend = std::acos(std::clamp(U.Dot(L), -1.0f, 1.0f));
	const float cosInterior = std::clamp((upperLen * upperLen + lowerLen * lowerLen - dist * dist) / (2.0f * upperLen * lowerLen), -1.0f, 1.0f);
	const float wantedBend = DirectX::XM_PI - std::acos(cosInterior);

	auto safeInvert = [](const DirectX::SimpleMath::Matrix& m, bool& outSuccess) -> DirectX::SimpleMath::Matrix
	{
		const float a11 = m._11, a12 = m._12, a13 = m._13;
		const float a21 = m._21, a22 = m._22, a23 = m._23;
		const float a31 = m._31, a32 = m._32, a33 = m._33;
		const float det = a11 * (a22 * a33 - a23 * a32) - a12 * (a21 * a33 - a23 * a31) + a13 * (a21 * a32 - a22 * a31);
		if (std::abs(det) < 1e-10f)
		{
			outSuccess = false;
			return DirectX::SimpleMath::Matrix::Identity;
		}
		const float invDet = 1.0f / det;
		outSuccess = true;
		DirectX::SimpleMath::Matrix invM = DirectX::SimpleMath::Matrix::Identity;
		invM._11 = (a22 * a33 - a23 * a32) * invDet;
		invM._12 = -(a12 * a33 - a13 * a32) * invDet;
		invM._13 = (a12 * a23 - a13 * a22) * invDet;
		invM._21 = -(a21 * a33 - a23 * a31) * invDet;
		invM._22 = (a11 * a33 - a13 * a31) * invDet;
		invM._23 = -(a11 * a23 - a13 * a21) * invDet;
		invM._31 = (a21 * a32 - a22 * a31) * invDet;
		invM._32 = -(a11 * a32 - a12 * a31) * invDet;
		invM._33 = (a11 * a22 - a12 * a21) * invDet;
		const float tx = m._41, ty = m._42, tz = m._43;
		invM._41 = -(tx * invM._11 + ty * invM._21 + tz * invM._31);
		invM._42 = -(tx * invM._12 + ty * invM._22 + tz * invM._32);
		invM._43 = -(tx * invM._13 + ty * invM._23 + tz * invM._33);
		return invM;
	};

	const DirectX::SimpleMath::Matrix bendRot = DirectX::SimpleMath::Matrix::CreateFromAxisAngle(axis, wantedBend - curBend);
	const DirectX::SimpleMath::Matrix newMidWorld = rotateInPlace(midWorld, bendRot);

	bool invertSuccess = false;
	const DirectX::SimpleMath::Matrix rootWorldInv = safeInvert(rootWorld, invertSuccess);
	if (!invertSuccess) return;
	localBones[midIdx] = newMidWorld * rootWorldInv;

	const DirectX::SimpleMath::Matrix newEffWorld = localBones[effectorIdx] * newMidWorld;
	DirectX::SimpleMath::Vector3 curDir = newEffWorld.Translation() - rootPos;
	curDir.Normalize();
	const DirectX::SimpleMath::Vector3 swingAxis = curDir.Cross(toTarget);
	const float swingSin = swingAxis.Length();
	const float swingCos = curDir.Dot(toTarget);
	if (swingSin > 1e-6f)
	{
		const float angle = std::atan2(swingSin, swingCos);
		const DirectX::SimpleMath::Matrix swingRot = DirectX::SimpleMath::Matrix::CreateFromAxisAngle(swingAxis / swingSin, angle);
		const DirectX::SimpleMath::Matrix newRootWorld = rotateInPlace(rootWorld, swingRot);
		const DirectX::SimpleMath::Matrix rootParentInv = safeInvert(rootParentWorld, invertSuccess);
		if (invertSuccess) localBones[rootIdx] = newRootWorld * rootParentInv;
	}

	const DirectX::SimpleMath::Matrix finalMidWorld = localBones[midIdx] * (localBones[rootIdx] * rootParentWorld);
	const DirectX::SimpleMath::Matrix naturalEffWorld = localBones[effectorIdx] * finalMidWorld;
	if (alignToTerrain && currentNormal.y > 0.001f)
	{
		DirectX::SimpleMath::Vector3 alignAxis = DirectX::SimpleMath::Vector3::Up.Cross(currentNormal);
		const float alignSin = alignAxis.Length();
		const float alignCos = DirectX::SimpleMath::Vector3::Up.Dot(currentNormal);
		if (alignSin > 1e-5f)
		{
			alignAxis.Normalize();
			const float alignAngle = std::clamp(std::atan2(alignSin, alignCos), -DirectX::XMConvertToRadians(35.0f), DirectX::XMConvertToRadians(35.0f));
			const DirectX::SimpleMath::Matrix alignRot = DirectX::SimpleMath::Matrix::CreateFromAxisAngle(alignAxis, alignAngle * activeWeight);
			const DirectX::SimpleMath::Matrix alignedEffWorld = rotateInPlace(naturalEffWorld, alignRot);
			const DirectX::SimpleMath::Matrix midInv = safeInvert(finalMidWorld, invertSuccess);
			if (invertSuccess) localBones[effectorIdx] = alignedEffWorld * midInv;
		}
	}
}

// ============================================================================
// Serialization & Backwards-Compatible Legacy Auto-Migration
// ============================================================================
void AnimatorComponent::SerializeProceduralModules(nlohmann::json& data) const
{
	if (m_idleVariant.enabled || !m_idleVariant.baseIdleClips.empty() || !m_idleVariant.idleBreakClips.empty())
	{
		nlohmann::json iv;
		iv["Enabled"] = m_idleVariant.enabled;
		iv["RequireLocomotionIdle"] = m_idleVariant.requireLocomotionIdle;
		iv["MinBaseHoldSeconds"] = m_idleVariant.minBaseHoldSeconds;
		iv["MaxBaseHoldSeconds"] = m_idleVariant.maxBaseHoldSeconds;
		iv["BlendInDuration"] = m_idleVariant.blendInDuration;
		iv["BlendOutDuration"] = m_idleVariant.blendOutDuration;
		iv["EarlyReturnLeadTime"] = m_idleVariant.earlyReturnLeadTime;
		iv["MaxIdleSpeed"] = m_idleVariant.maxIdleSpeed;
		iv["ApplyActorTimeScale"] = m_idleVariant.applyActorTimeScale;
		iv["ActorTimeScale"] = m_idleVariant.actorTimeScale;
		iv["BaseIdleClips"] = m_idleVariant.baseIdleClips;
		iv["IdleBreakClips"] = m_idleVariant.idleBreakClips;
		data["IdleVariant"] = std::move(iv);
	}

	if (m_ik.enabled || !m_ik.chains.empty())
	{
		nlohmann::json ik;
		ik["Enabled"] = m_ik.enabled;
		ik["GlobalIKWeight"] = m_ik.globalWeight;
		nlohmann::json chainsJson = nlohmann::json::array();
		for (const auto& chain : m_ik.chains)
		{
			nlohmann::json c;
			c["Effector"] = StringUtils::ToString(chain.effectorBoneName);
			c["Mid"] = StringUtils::ToString(chain.midBoneName);
			c["Root"] = StringUtils::ToString(chain.rootBoneName);
			c["Toe"] = StringUtils::ToString(chain.toeBoneName);
			c["Weight"] = chain.weight;
			c["HeightOffset"] = chain.heightOffset;
			c["IsFoot"] = chain.isFoot;
			chainsJson.push_back(std::move(c));
		}
		ik["IKChains"] = std::move(chainsJson);
		data["ProceduralIK"] = std::move(ik);
	}
}

void AnimatorComponent::DeserializeLegacyIdleVariant(const nlohmann::json& iv)
{
	if (iv.contains("Enabled")) m_idleVariant.enabled = iv["Enabled"].get<bool>();
	if (iv.contains("RequireLocomotionIdle")) m_idleVariant.requireLocomotionIdle = iv["RequireLocomotionIdle"].get<bool>();
	if (iv.contains("MinBaseHoldSeconds")) m_idleVariant.minBaseHoldSeconds = iv["MinBaseHoldSeconds"].get<float>();
	if (iv.contains("MaxBaseHoldSeconds")) m_idleVariant.maxBaseHoldSeconds = iv["MaxBaseHoldSeconds"].get<float>();
	if (iv.contains("BlendInDuration")) m_idleVariant.blendInDuration = iv["BlendInDuration"].get<float>();
	if (iv.contains("BlendOutDuration")) m_idleVariant.blendOutDuration = iv["BlendOutDuration"].get<float>();
	if (iv.contains("EarlyReturnLeadTime")) m_idleVariant.earlyReturnLeadTime = iv["EarlyReturnLeadTime"].get<float>();
	if (iv.contains("MaxIdleSpeed")) m_idleVariant.maxIdleSpeed = iv["MaxIdleSpeed"].get<float>();
	if (iv.contains("ApplyActorTimeScale")) m_idleVariant.applyActorTimeScale = iv["ApplyActorTimeScale"].get<bool>();
	if (iv.contains("ActorTimeScale")) m_idleVariant.actorTimeScale = iv["ActorTimeScale"].get<float>();
	m_idleVariant.minBaseHoldSeconds = std::max(0.5f, m_idleVariant.minBaseHoldSeconds);
	m_idleVariant.maxBaseHoldSeconds = std::max(m_idleVariant.minBaseHoldSeconds, m_idleVariant.maxBaseHoldSeconds);

	m_idleVariant.baseIdleClips.clear();
	if (iv.contains("BaseIdleClips") && iv["BaseIdleClips"].is_array())
	{
		for (const auto& entry : iv["BaseIdleClips"]) m_idleVariant.baseIdleClips.push_back(entry.get<std::string>());
	}
	m_idleVariant.idleBreakClips.clear();
	if (iv.contains("IdleBreakClips") && iv["IdleBreakClips"].is_array())
	{
		for (const auto& entry : iv["IdleBreakClips"]) m_idleVariant.idleBreakClips.push_back(entry.get<std::string>());
	}
	m_idleVariant.phase = IdleVariantSettings::Phase::BaseIdle;
	m_idleVariant.stateTimer = 0.0f;
	m_idleVariant.targetHoldDuration = RollIdleBaseHoldDuration();
	m_idleVariant.initializedPlayback = false;
}

void AnimatorComponent::DeserializeLegacyProceduralIK(const nlohmann::json& ik)
{
	if (ik.contains("Enabled")) m_ik.enabled = ik["Enabled"].get<bool>();
	if (ik.contains("GlobalIKWeight")) m_ik.globalWeight = ik["GlobalIKWeight"].get<float>();
	if (ik.contains("IKChains") && ik["IKChains"].is_array())
	{
		m_ik.chains.clear();
		for (const auto& c : ik["IKChains"])
		{
			IKChain chain;
			if (c.contains("Effector")) chain.effectorBoneName = StringUtils::ToWString(c["Effector"].get<std::string>());
			if (c.contains("Mid")) chain.midBoneName = StringUtils::ToWString(c["Mid"].get<std::string>());
			if (c.contains("Root")) chain.rootBoneName = StringUtils::ToWString(c["Root"].get<std::string>());
			if (c.contains("Toe")) chain.toeBoneName = StringUtils::ToWString(c["Toe"].get<std::string>());
			if (c.contains("Weight")) chain.weight = c["Weight"].get<float>();
			if (c.contains("HeightOffset")) chain.heightOffset = c["HeightOffset"].get<float>();
			if (c.contains("IsFoot")) chain.isFoot = c["IsFoot"].get<bool>();
			m_ik.chains.push_back(std::move(chain));
		}
	}
	m_ik.boneCacheDirty = true;
}

void AnimatorComponent::DeserializeProceduralModules(const nlohmann::json& data)
{
	if (data.contains("IdleVariant") && data["IdleVariant"].is_object())
	{
		DeserializeLegacyIdleVariant(data["IdleVariant"]);
	}
	if (data.contains("ProceduralIK") && data["ProceduralIK"].is_object())
	{
		DeserializeLegacyProceduralIK(data["ProceduralIK"]);
	}
}

void AnimatorComponent::DrawProceduralModulesInspectorGUI()
{
#if HEIN_WITH_EDITOR
	if (ImGui::TreeNode("Idle Variant Sequencer"))
	{
		ImGui::Checkbox("Enable Idle Variants", &m_idleVariant.enabled);
		ImGui::Checkbox("Require Locomotion Idle (Gameplay Mode)", &m_idleVariant.requireLocomotionIdle);
		if (ImGui::SliderFloat("Min Base Hold (s)", &m_idleVariant.minBaseHoldSeconds, 0.5f, 20.0f, "%.1f s"))
		{
			m_idleVariant.maxBaseHoldSeconds = std::max(m_idleVariant.minBaseHoldSeconds, m_idleVariant.maxBaseHoldSeconds);
		}
		if (ImGui::SliderFloat("Max Base Hold (s)", &m_idleVariant.maxBaseHoldSeconds, 0.5f, 30.0f, "%.1f s"))
		{
			m_idleVariant.maxBaseHoldSeconds = std::max(m_idleVariant.minBaseHoldSeconds, m_idleVariant.maxBaseHoldSeconds);
		}
		ImGui::SliderFloat("Blend In Duration (s)", &m_idleVariant.blendInDuration, 0.05f, 1.5f, "%.2f s");
		ImGui::SliderFloat("Blend Out Duration (s)", &m_idleVariant.blendOutDuration, 0.05f, 1.5f, "%.2f s");
		ImGui::SliderFloat("Early Return Lead (s)", &m_idleVariant.earlyReturnLeadTime, 0.05f, 1.0f, "%.2f s");
		if (m_idleVariant.requireLocomotionIdle)
		{
			ImGui::SliderFloat("Max Idle Speed", &m_idleVariant.maxIdleSpeed, 0.05f, 2.0f, "%.2f");
		}
		ImGui::Checkbox("Override Actor Time Scale", &m_idleVariant.applyActorTimeScale);
		if (m_idleVariant.applyActorTimeScale)
		{
			ImGui::SliderFloat("Actor Time Scale", &m_idleVariant.actorTimeScale, 0.5f, 1.5f, "%.2fx");
		}
		if (ImGui::Button("Play Break Now"))
		{
			TriggerRandomIdleBreakNow();
		}

		auto drawClipList = [](const char* title, const char* idPrefix, std::vector<std::string>& clips)
		{
			if (ImGui::TreeNode(title))
			{
				int removeIdx = -1;
				for (int i = 0; i < static_cast<int>(clips.size()); ++i)
				{
					ImGui::PushID(idPrefix);
					ImGui::PushID(i);
					char buf[128] = {};
					std::snprintf(buf, sizeof(buf), "%s", clips[i].c_str());
					ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 32.0f);
					if (ImGui::InputText("##Clip", buf, sizeof(buf))) clips[i] = buf;
					ImGui::SameLine();
					if (ImGui::Button("X")) removeIdx = i;
					ImGui::PopID();
					ImGui::PopID();
				}
				if (removeIdx >= 0) clips.erase(clips.begin() + removeIdx);
				if (ImGui::Button((std::string("+ Add ") + title).c_str())) clips.emplace_back("");
				ImGui::TreePop();
			}
		};
		drawClipList("Base Idle Clips", "BaseIdle", m_idleVariant.baseIdleClips);
		drawClipList("Idle Break Clips", "IdleBreak", m_idleVariant.idleBreakClips);
		ImGui::TreePop();
	}

	if (ImGui::TreeNode("Procedural Animation (Post-Pose IK)"))
	{
		ImGui::Checkbox("Enable Procedural IK", &m_ik.enabled);
		ImGui::SliderFloat("Global IK Weight", &m_ik.globalWeight, 0.0f, 1.0f);
		if (m_ik.chains.empty())
		{
			if (ImGui::Button("Add Default Foot IK Chains")) EnsureDefaultFootIKChains();
		}
		for (size_t i = 0; i < m_ik.chains.size(); ++i)
		{
			ImGui::PushID(static_cast<int>(i));
			auto& chain = m_ik.chains[i];
			auto drawStr = [this](const char* label, std::wstring& ws)
			{
				std::string s = StringUtils::ToString(ws);
				char buf[256] = {};
				std::snprintf(buf, sizeof(buf), "%s", s.c_str());
				if (ImGui::InputText(label, buf, sizeof(buf)))
				{
					ws = StringUtils::ToWString(buf);
					m_ik.boneCacheDirty = true;
				}
			};
			drawStr("Effector", chain.effectorBoneName);
			drawStr("Mid", chain.midBoneName);
			drawStr("Root", chain.rootBoneName);
			drawStr("Toe", chain.toeBoneName);
			ImGui::SliderFloat("Weight", &chain.weight, 0.0f, 1.0f);
			ImGui::DragFloat("Height Offset", &chain.heightOffset, 0.1f);
			ImGui::Checkbox("Is Foot", &chain.isFoot);
			if (ImGui::Button("Remove Chain"))
			{
				m_ik.chains.erase(m_ik.chains.begin() + static_cast<ptrdiff_t>(i));
				m_ik.boneCacheDirty = true;
				ImGui::PopID();
				break;
			}
			ImGui::PopID();
			ImGui::Separator();
		}
		if (ImGui::Button("Add IK Chain"))
		{
			m_ik.chains.push_back({ L"NewEffector", L"NewMid", L"NewRoot", L"NewToe", 1.0f, 0.0f, false });
			m_ik.boneCacheDirty = true;
		}
		ImGui::TreePop();
	}
#endif
}
}
