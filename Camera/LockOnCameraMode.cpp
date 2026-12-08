#include "pch.h"
#include "LockOnCameraMode.h"
#include "CameraCollisionHelper.h"
#include "Components/FactionComponent.h"
#include "Components/HealthComponent.h"
#include "Components/SkinnedModelComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <cmath>


namespace HEIN
{
static DirectX::SimpleMath::Vector3 ResolveAnchorOffset(
	Actor* actor,
	const DirectX::SimpleMath::Vector3& defaultOffset)
{
	if (actor != nullptr)
	{
		if (const auto* faction = actor->GetComponent<FactionComponent>())
		{
			return faction->GetLockOnOffset();
		}
	}
	return defaultOffset;
}

static bool IsValidLockOnTarget(Actor* ownerActor, Actor* candidate)
{
	if (!candidate || !candidate->IsActive() || candidate == ownerActor)
	{
		return false;
	}
	if (const auto* health = candidate->GetComponent<HealthComponent>())
	{
		if (health->isDead())
		{
			return false;
		}
	}
	const auto* candFaction = candidate->GetComponent<FactionComponent>();
	if (candFaction != nullptr && !candFaction->IsTargetable())
	{
		return false;
	}
	if (ownerActor != nullptr)
	{
		if (const auto* ownerFaction = ownerActor->GetComponent<FactionComponent>())
		{
			return ownerFaction->IsHostileTo(candFaction);
		}
	}
	return candidate->GetComponent<HealthComponent>() != nullptr;
}

template <typename Fn>
static void ForEachLockOnCandidate(ActorManager* manager, Actor* ownerActor, Fn&& fn)
{
	if (!manager) return;
	if (ownerActor != nullptr && ownerActor->GetComponent<FactionComponent>() != nullptr)
	{
		// Fast path: check only active actors carrying FactionComponent instead of every prop/wall
		for (FactionComponent* candFaction : manager->GetActiveComponents<FactionComponent>())
		{
			if (candFaction && candFaction->GetOwner())
			{
				fn(candFaction->GetOwner());
			}
		}
		return;
	}

	for (const auto& [id, actorPtr] : manager->GetAllActors())
	{
		if (actorPtr)
		{
			fn(actorPtr.get());
		}
	}
}

HEIN::LockOnCameraMode::LockOnCameraMode(
	HEIN::ActorManager* manager,
	HEIN::ActorID ownerID,
	HEIN::ActorID targetID,
	float freq
)
	: m_manager(manager)
	, m_ownerID(ownerID)
	, m_targetID(targetID)
	, m_currentPosition(DirectX::SimpleMath::Vector3::Zero)
	, m_positionVelocity(DirectX::SimpleMath::Vector3::Zero)
	, m_currentFollowDistance(BASE_FOLLOW_DISTANCE)
	, m_currentFov(50.0f)
	, m_switchCooldown(0.0f)
	, m_currentLookTarget(DirectX::SimpleMath::Vector3::Zero)
	, m_currentOrbitDir(DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f))
	, m_stiffness(0.0f)
	, m_damping(0.0f)
	, m_isInitialized(false)
	, m_isLookTargetInitialized(false)
	, m_invalidFrames(0)
	, m_autoRetargetOnDeath(true)
{
	m_config.followFrequency = freq;
	SetFrequency(freq);
}

void HEIN::LockOnCameraMode::SetConfig(const LockOnCameraConfig& config)
{
	m_config = config;
	m_config.followFrequency = std::clamp(m_config.followFrequency, 1.0f, 30.0f);
	m_config.minFollowDistance = std::clamp(m_config.minFollowDistance, 5.0f, 150.0f);
	m_config.maxFollowDistance = std::max(m_config.minFollowDistance, std::clamp(m_config.maxFollowDistance, 5.0f, 200.0f));
	m_config.baseFollowDistance = std::clamp(m_config.baseFollowDistance, m_config.minFollowDistance, m_config.maxFollowDistance);
	m_config.separationDistanceScale = std::clamp(m_config.separationDistanceScale, 0.0f, 2.0f);
	m_config.heightOffset = std::clamp(m_config.heightOffset, 2.0f, 60.0f);
	m_config.shoulderOffsetX = std::clamp(m_config.shoulderOffsetX, -20.0f, 20.0f);
	m_config.fovDegrees = std::clamp(m_config.fovDegrees, 25.0f, 110.0f);
	m_config.orbitFollowSpeed = std::clamp(m_config.orbitFollowSpeed, 1.0f, 30.0f);
	m_config.lookTargetBias = std::clamp(m_config.lookTargetBias, 0.0f, 1.0f);
	m_config.maxLockRange = std::clamp(m_config.maxLockRange, 50.0f, 2000.0f);
	m_config.switchFlickThreshold = std::clamp(m_config.switchFlickThreshold, 4.0f, 100.0f);
	m_autoRetargetOnDeath = m_config.autoRetargetOnDeath;
	SetFrequency(m_config.followFrequency);
}

void HEIN::LockOnCameraMode::OnEnter(CameraData& data)
{
	m_currentPosition = data.position;
	m_positionVelocity = DirectX::SimpleMath::Vector3::Zero;
	m_currentFollowDistance = m_config.baseFollowDistance;
	m_currentFov = m_config.fovDegrees;
	m_switchCooldown = 0.0f;
	m_isInitialized = true;
	m_isLookTargetInitialized = false;
	m_invalidFrames = 0;
	m_manualPitchOffset = 0.0f;
	m_manualYawOffset = 0.0f;
	m_currentOrbitDir = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f);

	if (m_manager != nullptr)
	{
		HEIN::Actor* activeOwner = m_manager->GetActor(m_ownerID);
		if (activeOwner != nullptr)
		{
			// Non-combat observer actors (untargetable with no hostile mask) cannot engage combat lock-on.
			if (const auto* ownerFaction = activeOwner->GetComponent<FactionComponent>())
			{
				if (!ownerFaction->IsTargetable() && ownerFaction->GetHostileMask() == 0u)
				{
					return;
				}
			}
		}

		if (m_targetID == HEIN::INVALID_ACTOR_ID || m_manager->GetActor(m_targetID) == nullptr)
		{
			m_targetID = FindNextAutoTarget();
		}

		if (m_targetID != HEIN::INVALID_ACTOR_ID)
		{
			HEIN::Actor* ownerActor = m_manager->GetActor(m_ownerID);
			HEIN::Actor* target = m_manager->GetActor(m_targetID);
			if (ownerActor != nullptr)
			{
				auto* tracking = ownerActor->GetComponent<FactionComponent>();
				if (tracking != nullptr)
				{
					tracking->SetLockedOn(true);
					tracking->SetTargetID(m_targetID);
				}
			}
			if (ownerActor != nullptr && target != nullptr)
			{
				auto* pTrans = ownerActor->GetComponent<TransformComponent>();
				auto* tTrans = target->GetComponent<TransformComponent>();
				if (pTrans != nullptr && tTrans != nullptr)
				{
					DirectX::SimpleMath::Vector3 camOffset = data.position - pTrans->GetPosition();
					camOffset.y = 0.0f;
					if (camOffset.LengthSquared() > 0.001f)
					{
						camOffset.Normalize();
						m_currentOrbitDir = camOffset;
					}
					else
					{
						DirectX::SimpleMath::Vector3 initialDiff = pTrans->GetPosition() - tTrans->GetPosition();
						initialDiff.y = 0.0f;
						if (initialDiff.LengthSquared() > 0.001f)
						{
							initialDiff.Normalize();
							m_currentOrbitDir = initialDiff;
						}
					}

					m_currentFollowDistance = std::clamp(
						(data.position - pTrans->GetPosition()).Length(),
						m_config.minFollowDistance,
						m_config.maxFollowDistance
					);
					m_currentPosition = data.position;
					m_positionVelocity = DirectX::SimpleMath::Vector3::Zero;

					DirectX::SimpleMath::Vector3 incomingForward = DirectX::SimpleMath::Vector3::Transform(
						DirectX::SimpleMath::Vector3::Forward,
						data.rotation
					);
					float focusDist = std::clamp((tTrans->GetPosition() - data.position).Length(), 15.0f, 120.0f);
					m_currentLookTarget = data.position + incomingForward * focusDist;
					m_isLookTargetInitialized = true;
				}
			}
		}
	}
}

void HEIN::LockOnCameraMode::OnExit(CameraData& /*data*/)
{
	if (m_manager != nullptr)
	{
		HEIN::Actor* ownerActor = m_manager->GetActor(m_ownerID);
		if (ownerActor != nullptr)
		{
			if (auto* tracking = ownerActor->GetComponent<FactionComponent>())
			{
				tracking->SetLockedOn(false);
				tracking->SetTargetID(HEIN::INVALID_ACTOR_ID);
			}
		}
	}
}

void HEIN::LockOnCameraMode::ProcessInput(const CameraInputState& input)
{
	// Subtle mouse look adjustment so mouse input feels alive and responsive
	m_manualPitchOffset += -input.mouseY * 0.04f;
	m_manualPitchOffset = std::clamp(m_manualPitchOffset, -8.0f, 8.0f);

	m_manualYawOffset += -input.mouseX * 0.002f;
	m_manualYawOffset = std::clamp(m_manualYawOffset, -0.45f, 0.45f);

	if (m_switchCooldown > 0.0f) return;

	if (std::abs(input.mouseX) >= m_config.switchFlickThreshold)
	{
		float flickDir = (input.mouseX > 0.0f) ? 1.0f : -1.0f;
		HEIN::ActorID newTarget = FindSwitchTarget(flickDir);
		if (newTarget != HEIN::INVALID_ACTOR_ID && newTarget != m_targetID)
		{
			m_targetID = newTarget;
			m_switchCooldown = 0.35f;

			if (m_manager != nullptr)
			{
				HEIN::Actor* ownerActor = m_manager->GetActor(m_ownerID);
				if (ownerActor != nullptr)
				{
					auto* tracking = ownerActor->GetComponent<FactionComponent>();
					if (tracking != nullptr)
					{
						tracking->SetTargetID(newTarget);
					}
				}
			}
		}
	}
}

void HEIN::LockOnCameraMode::Update(CameraData& outData, float deltaTime, ICameraController& controller)
{
	if (m_switchCooldown > 0.0f)
	{
		m_switchCooldown -= deltaTime;
		if (m_switchCooldown < 0.0f) m_switchCooldown = 0.0f;
	}

	HEIN::Actor* ownerActor = m_manager ? m_manager->GetActor(m_ownerID) : nullptr;
	const auto* ownerFaction = ownerActor ? ownerActor->GetComponent<FactionComponent>() : nullptr;
	const bool ownerIsNonCombatObserver = (ownerFaction != nullptr && !ownerFaction->IsTargetable() && ownerFaction->GetHostileMask() == 0u);
	if (ownerActor == nullptr || !ownerActor->IsActive() || ownerIsNonCombatObserver)
	{
		if (ownerActor != nullptr)
		{
			if (auto* tracking = ownerActor->GetComponent<FactionComponent>())
			{
				tracking->SetLockedOn(false);
			}
		}
		controller.RequestSwitch(CameraType::Spring);
		return;
	}

	HEIN::Actor* targetActor = m_manager ? m_manager->GetActor(m_targetID) : nullptr;
	if (targetActor == nullptr && m_manager != nullptr && m_autoRetargetOnDeath)
	{
		HEIN::ActorID nextTarget = FindNextAutoTarget();
		if (nextTarget != HEIN::INVALID_ACTOR_ID)
		{
			m_targetID = nextTarget;
			targetActor = m_manager->GetActor(m_targetID);
		}
	}

	if (targetActor == nullptr)
	{
		m_invalidFrames++;
		if (m_invalidFrames > 5)
		{
			controller.RequestSwitch(CameraType::Spring);
		}
		return;
	}

	// Re-check validity every frame so death, locks, or faction swaps immediately drop or switch targets
	if (!IsValidLockOnTarget(ownerActor, targetActor))
	{
		if (m_autoRetargetOnDeath)
		{
			HEIN::ActorID nextTarget = FindNextAutoTarget();
			if (nextTarget != HEIN::INVALID_ACTOR_ID && nextTarget != m_targetID)
			{
				m_targetID = nextTarget;
				targetActor = m_manager->GetActor(m_targetID);
				m_switchCooldown = 0.35f;
				if (ownerActor != nullptr)
				{
					auto* tracking = ownerActor->GetComponent<FactionComponent>();
					if (tracking != nullptr)
					{
						tracking->SetTargetID(nextTarget);
					}
				}
			}
			else
			{
				controller.RequestSwitch(CameraType::Spring);
				return;
			}
		}
		else
		{
			controller.RequestSwitch(CameraType::Spring);
			return;
		}
	}

	m_invalidFrames = 0;

	if (auto* tracking = ownerActor->GetComponent<FactionComponent>())
	{
		tracking->SetLockedOn(true);
		tracking->SetTargetID(m_targetID);
	}

	HEIN::TransformComponent* playerTrans = ownerActor->GetComponent<HEIN::TransformComponent>();
	HEIN::TransformComponent* targetTrans = targetActor->GetComponent<HEIN::TransformComponent>();
	if (!playerTrans || !targetTrans)
	{
		controller.RequestSwitch(CameraType::Spring);
		return;
	}

	DirectX::SimpleMath::Vector3 playerPos = playerTrans->GetPosition();
	DirectX::SimpleMath::Vector3 targetPos = targetTrans->GetPosition();

	DirectX::SimpleMath::Vector3 diff = playerPos - targetPos;
	float separationDistance = diff.Length();

	if (separationDistance > m_config.maxLockRange)
	{
		controller.RequestSwitch(CameraType::Spring);
		return;
	}

	DirectX::SimpleMath::Vector3 horizDiff = diff;
	horizDiff.y = 0.0f;
	float horizDist = horizDiff.Length();

	// Smoothly interpolate orbit direction to prevent jarring 180-degree flips
	if (horizDist > 1.5f)
	{
		DirectX::SimpleMath::Vector3 targetOrbit = horizDiff / horizDist;
		float orbitAlpha = 1.0f - std::exp(-m_config.orbitFollowSpeed * deltaTime);
		m_currentOrbitDir = DirectX::SimpleMath::Vector3::Lerp(m_currentOrbitDir, targetOrbit, orbitAlpha);
		if (m_currentOrbitDir.LengthSquared() > 0.001f)
		{
			m_currentOrbitDir.Normalize();
		}
	}
	else if (m_currentOrbitDir.LengthSquared() < 0.001f)
	{
		m_currentOrbitDir = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f);
	}

	// Smoothly decay manual mouse look offsets back towards neutral framing
	m_manualYawOffset = std::lerp(m_manualYawOffset, 0.0f, 1.0f - std::exp(-2.5f * deltaTime));
	m_manualPitchOffset = std::lerp(m_manualPitchOffset, 0.0f, 1.0f - std::exp(-2.5f * deltaTime));

	DirectX::SimpleMath::Vector3 dirFromEnemyToPlayer = m_currentOrbitDir;
	if (std::abs(m_manualYawOffset) > 0.0001f)
	{
		DirectX::SimpleMath::Matrix yawRot = DirectX::SimpleMath::Matrix::CreateRotationY(m_manualYawOffset);
		dirFromEnemyToPlayer = DirectX::SimpleMath::Vector3::TransformNormal(dirFromEnemyToPlayer, yawRot);
	}

	float targetDistance = std::clamp(
		m_config.baseFollowDistance + separationDistance * m_config.separationDistanceScale,
		m_config.minFollowDistance,
		m_config.maxFollowDistance
	);
	float distAlpha = 1.0f - std::exp(-5.0f * deltaTime);
	m_currentFollowDistance = std::lerp(m_currentFollowDistance, targetDistance, distAlpha);

	float heightOffset = m_config.heightOffset + m_manualPitchOffset + separationDistance * 0.06f;
	heightOffset = std::clamp(heightOffset, 2.0f, 60.0f);

	DirectX::SimpleMath::Vector3 orbitRight = (-dirFromEnemyToPlayer).Cross(DirectX::SimpleMath::Vector3::Up);
	if (orbitRight.LengthSquared() > 0.001f)
	{
		orbitRight.Normalize();
	}

	DirectX::SimpleMath::Vector3 desiredPosition = playerPos
		+ (dirFromEnemyToPlayer * m_currentFollowDistance)
		+ (DirectX::SimpleMath::Vector3::Up * heightOffset)
		+ (orbitRight * m_config.shoulderOffsetX);

	// Occlusion resolution against level geometry
	const DirectX::SimpleMath::Vector3 ownerAnchorOffset = ResolveAnchorOffset(ownerActor, DirectX::SimpleMath::Vector3(0.0f, 8.0f, 0.0f));
	const DirectX::SimpleMath::Vector3 targetAnchorOffset = ResolveAnchorOffset(targetActor, DirectX::SimpleMath::Vector3(0.0f, 10.0f, 0.0f));
	DirectX::SimpleMath::Vector3 focusOrigin = playerPos + ownerAnchorOffset;
	desiredPosition = CameraCollisionHelper::ResolveOcclusion(
		m_manager,
		m_ownerID,
		focusOrigin,
		desiredPosition,
		0.5f,
		1.0f
	);

	if (!m_isInitialized)
	{
		m_currentPosition = desiredPosition;
		m_isInitialized = true;
	}

	UpdateSpring(desiredPosition, m_currentPosition, m_positionVelocity, deltaTime);

	DirectX::SimpleMath::Vector3 safePosition = CameraCollisionHelper::ResolveOcclusion(
		m_manager,
		m_ownerID,
		focusOrigin,
		m_currentPosition,
		0.5f,
		1.0f
	);

	outData.position = safePosition;

	// Generic framing anchor: look toward mid-upper body between owner and target
	DirectX::SimpleMath::Vector3 ownerAnchor = playerPos + ownerAnchorOffset;
	DirectX::SimpleMath::Vector3 targetAnchor = targetPos + targetAnchorOffset;
	DirectX::SimpleMath::Vector3 targetLookPos = DirectX::SimpleMath::Vector3::Lerp(ownerAnchor, targetAnchor, m_config.lookTargetBias);

	// Temporal low-pass filter on look-at target to eliminate animation jitter
	if (!m_isLookTargetInitialized)
	{
		m_currentLookTarget = targetLookPos;
		m_isLookTargetInitialized = true;
	}
	else
	{
		float lookAlpha = 1.0f - std::exp(-16.0f * deltaTime);
		m_currentLookTarget = DirectX::SimpleMath::Vector3::Lerp(m_currentLookTarget, targetLookPos, lookAlpha);
	}

	DirectX::SimpleMath::Vector3 lookDir = m_currentLookTarget - outData.position;
	if (lookDir.LengthSquared() < 0.1f)
	{
		outData.position -= dirFromEnemyToPlayer * 5.0f;
	}

	outData.viewMatrix = DirectX::SimpleMath::Matrix::CreateLookAt(
		outData.position,
		m_currentLookTarget,
		DirectX::SimpleMath::Vector3::Up
	);

	outData.fov = DirectX::XMConvertToRadians(m_config.fovDegrees);

	DirectX::SimpleMath::Matrix invView = outData.viewMatrix.Invert();
	outData.rotation = DirectX::SimpleMath::Quaternion::CreateFromRotationMatrix(invView);
}

HEIN::ActorID HEIN::LockOnCameraMode::FindNextAutoTarget() const
{
	if (!m_manager) return HEIN::INVALID_ACTOR_ID;

	HEIN::Actor* ownerActor = m_manager->GetActor(m_ownerID);
	if (!ownerActor) return HEIN::INVALID_ACTOR_ID;

	auto* ownerTrans = ownerActor->GetComponent<TransformComponent>();
	if (!ownerTrans) return HEIN::INVALID_ACTOR_ID;

	DirectX::SimpleMath::Vector3 ownerPos = ownerTrans->GetPosition();
	HEIN::ActorID bestCandidateID = HEIN::INVALID_ACTOR_ID;
	float minDistance = MAX_LOCK_RANGE;

	bool currentTargetValid = false;
	if (m_targetID != HEIN::INVALID_ACTOR_ID)
	{
		if (HEIN::Actor* curr = m_manager->GetActor(m_targetID))
		{
			currentTargetValid = IsValidLockOnTarget(ownerActor, curr);
		}
	}

	ForEachLockOnCandidate(m_manager, ownerActor, [&](Actor* candidate)
	{
		const ActorID id = candidate->GetID();
		if (currentTargetValid && id == m_targetID) return;
		if (!IsValidLockOnTarget(ownerActor, candidate)) return;

		auto* candidateTrans = candidate->GetComponent<TransformComponent>();
		if (!candidateTrans) return;

		DirectX::SimpleMath::Vector3 candidatePos = candidateTrans->GetPosition();
		float dist = (candidatePos - ownerPos).Length();
		if (dist < minDistance)
		{
			minDistance = dist;
			bestCandidateID = id;
		}
	});

	return bestCandidateID;
}

HEIN::ActorID HEIN::LockOnCameraMode::FindSwitchTarget(float flickDirection) const
{
	if (!m_manager) return HEIN::INVALID_ACTOR_ID;

	HEIN::Actor* ownerActor = m_manager->GetActor(m_ownerID);
	HEIN::Actor* currentTarget = m_manager->GetActor(m_targetID);
	if (!ownerActor || !currentTarget) return HEIN::INVALID_ACTOR_ID;

	auto* ownerTrans = ownerActor->GetComponent<TransformComponent>();
	auto* currTargetTrans = currentTarget->GetComponent<TransformComponent>();
	if (!ownerTrans || !currTargetTrans) return HEIN::INVALID_ACTOR_ID;

	DirectX::SimpleMath::Vector3 ownerPos = ownerTrans->GetPosition();
	DirectX::SimpleMath::Vector3 currTargetPos = currTargetTrans->GetPosition();

	DirectX::SimpleMath::Vector3 toCurrTarget = currTargetPos - ownerPos;
	toCurrTarget.y = 0.0f;
	if (toCurrTarget.LengthSquared() < 0.001f) return HEIN::INVALID_ACTOR_ID;
	toCurrTarget.Normalize();

	DirectX::SimpleMath::Vector3 camRight = toCurrTarget.Cross(DirectX::SimpleMath::Vector3::Up);
	camRight.Normalize();

	HEIN::ActorID bestCandidateID = HEIN::INVALID_ACTOR_ID;
	float bestScore = FLT_MAX;

	ForEachLockOnCandidate(m_manager, ownerActor, [&](Actor* candidate)
	{
		const ActorID id = candidate->GetID();
		if (id == m_targetID) return;
		if (!IsValidLockOnTarget(ownerActor, candidate)) return;

		auto* candidateTrans = candidate->GetComponent<TransformComponent>();
		if (!candidateTrans) return;

		DirectX::SimpleMath::Vector3 candidatePos = candidateTrans->GetPosition();
		DirectX::SimpleMath::Vector3 toCandidate = candidatePos - ownerPos;
		float dist = toCandidate.Length();
		if (dist > MAX_LOCK_RANGE) return;

		toCandidate.y = 0.0f;
		if (toCandidate.LengthSquared() < 0.001f) return;
		toCandidate.Normalize();

		float lateralDot = toCandidate.Dot(camRight);

		if (flickDirection > 0.0f && lateralDot <= 0.05f) return;
		if (flickDirection < 0.0f && lateralDot >= -0.05f) return;

		float score = dist - std::abs(lateralDot) * 15.0f;
		if (score < bestScore)
		{
			bestScore = score;
			bestCandidateID = id;
		}
	});

	return bestCandidateID;
}

void HEIN::LockOnCameraMode::SetFrequency(float freq)
{
	m_stiffness = freq * freq;
	m_damping = DAMPING * freq;
}

void HEIN::LockOnCameraMode::UpdateSpring(
	const DirectX::SimpleMath::Vector3& target,
	DirectX::SimpleMath::Vector3& current,
	DirectX::SimpleMath::Vector3& velocity,
	float elapsedTime
) const
{
	float safeDt = std::clamp(elapsedTime, 0.0001f, 0.033f);
	DirectX::SimpleMath::Vector3 delta = target - current;
	DirectX::SimpleMath::Vector3 accel = (m_stiffness * delta) - (m_damping * velocity);
	velocity += accel * safeDt;
	current += velocity * safeDt;
}

void HEIN::LockOnCameraMode::SetTargetID(HEIN::ActorID target)
{
	m_targetID = target;
	if (m_manager != nullptr && m_targetID != HEIN::INVALID_ACTOR_ID)
	{
		HEIN::Actor* ownerActor = m_manager->GetActor(m_ownerID);
		HEIN::Actor* targetActor = m_manager->GetActor(m_targetID);
		if (ownerActor != nullptr)
		{
			if (auto* tracking = ownerActor->GetComponent<FactionComponent>())
			{
				tracking->SetLockedOn(true);
				tracking->SetTargetID(m_targetID);
			}
		}
		if (!m_isInitialized && ownerActor != nullptr && targetActor != nullptr)
		{
			auto* pTrans = ownerActor->GetComponent<TransformComponent>();
			auto* tTrans = targetActor->GetComponent<TransformComponent>();
			if (pTrans != nullptr && tTrans != nullptr)
			{
				DirectX::SimpleMath::Vector3 initialDiff = pTrans->GetPosition() - tTrans->GetPosition();
				initialDiff.y = 0.0f;
				if (initialDiff.LengthSquared() > 0.001f)
				{
					initialDiff.Normalize();
					m_currentOrbitDir = initialDiff;
				}
			}
		}
	}
}

void HEIN::LockOnCameraMode::SnapOrbitBehindOwner()
{
	if (!m_manager || m_ownerID == HEIN::INVALID_ACTOR_ID || m_targetID == HEIN::INVALID_ACTOR_ID) return;
	HEIN::Actor* ownerActor = m_manager->GetActor(m_ownerID);
	HEIN::Actor* targetActor = m_manager->GetActor(m_targetID);
	if (!ownerActor || !targetActor) return;
	auto* pTrans = ownerActor->GetComponent<TransformComponent>();
	auto* tTrans = targetActor->GetComponent<TransformComponent>();
	if (!pTrans || !tTrans) return;

	// Place Lock-On cleanly behind the owner facing the target so vessel swaps whip-blend cleanly instead of starting near the old body.
	const DirectX::SimpleMath::Vector3 ownerPos = pTrans->GetPosition();
	const DirectX::SimpleMath::Vector3 targetPos = tTrans->GetPosition();
	DirectX::SimpleMath::Vector3 awayFromTarget = ownerPos - targetPos;
	const float separation = awayFromTarget.Length();
	awayFromTarget.y = 0.0f;
	if (awayFromTarget.LengthSquared() > 0.001f)
	{
		awayFromTarget.Normalize();
		m_currentOrbitDir = awayFromTarget;
	}

	m_manualYawOffset = 0.0f;
	m_manualPitchOffset = 0.0f;
	m_positionVelocity = DirectX::SimpleMath::Vector3::Zero;
	m_currentFollowDistance = std::clamp(
		m_config.baseFollowDistance + separation * m_config.separationDistanceScale,
		m_config.minFollowDistance,
		m_config.maxFollowDistance
	);
	const float heightOffset = std::clamp(m_config.heightOffset + separation * 0.06f, 2.0f, 60.0f);
	DirectX::SimpleMath::Vector3 orbitRight = (-m_currentOrbitDir).Cross(DirectX::SimpleMath::Vector3::Up);
	if (orbitRight.LengthSquared() > 0.001f)
	{
		orbitRight.Normalize();
	}
	m_currentPosition = ownerPos + (m_currentOrbitDir * m_currentFollowDistance) + (DirectX::SimpleMath::Vector3::Up * heightOffset) + (orbitRight * m_config.shoulderOffsetX);
	const DirectX::SimpleMath::Vector3 ownerAnchor = ownerPos + ResolveAnchorOffset(ownerActor, DirectX::SimpleMath::Vector3(0.0f, 8.0f, 0.0f));
	const DirectX::SimpleMath::Vector3 targetAnchor = targetPos + ResolveAnchorOffset(targetActor, DirectX::SimpleMath::Vector3(0.0f, 10.0f, 0.0f));
	m_currentLookTarget = DirectX::SimpleMath::Vector3::Lerp(ownerAnchor, targetAnchor, m_config.lookTargetBias);
	m_isInitialized = true;
	m_isLookTargetInitialized = true;
}

HEIN::ActorID HEIN::LockOnCameraMode::FindBestLockOnTarget(
	HEIN::ActorManager* manager,
	HEIN::ActorID ownerID,
	const DirectX::SimpleMath::Vector3& camPos,
	const DirectX::SimpleMath::Vector3& camForward,
	float maxRange
)
{
	if (!manager) return HEIN::INVALID_ACTOR_ID;

	HEIN::Actor* ownerActor = manager->GetActor(ownerID);

	DirectX::SimpleMath::Vector3 ownerPos = camPos;
	if (ownerActor != nullptr)
	{
		if (auto* pTrans = ownerActor->GetComponent<TransformComponent>())
		{
			ownerPos = pTrans->GetPosition();
		}
	}

	DirectX::SimpleMath::Vector3 camForwardNorm = camForward;
	if (camForwardNorm.LengthSquared() < 0.0001f)
	{
		camForwardNorm = DirectX::SimpleMath::Vector3::Forward;
	}
	else
	{
		camForwardNorm.Normalize();
	}

	HEIN::ActorID bestTargetID = HEIN::INVALID_ACTOR_ID;
	float bestScore = FLT_MAX;

	ForEachLockOnCandidate(manager, ownerActor, [&](Actor* candidate)
	{
		if (!IsValidLockOnTarget(ownerActor, candidate)) return;

		auto* candidateTrans = candidate->GetComponent<TransformComponent>();
		if (!candidateTrans) return;

		DirectX::SimpleMath::Vector3 candidatePos = candidateTrans->GetPosition();
		float dist = (candidatePos - ownerPos).Length();
		if (dist > maxRange) return;

		DirectX::SimpleMath::Vector3 targetCenter = candidatePos + ResolveAnchorOffset(candidate, DirectX::SimpleMath::Vector3(0.0f, 10.0f, 0.0f));
		DirectX::SimpleMath::Vector3 toTargetFromCam = targetCenter - camPos;
		if (toTargetFromCam.LengthSquared() < 0.001f) return;
		toTargetFromCam.Normalize();

		float dot = toTargetFromCam.Dot(camForwardNorm);
		if (dot < 0.15f) return;

		float score = (1.0f - dot) * 2.0f + (dist / std::max(maxRange, 1.0f)) * 0.35f;
		if (score < bestScore)
		{
			bestScore = score;
			bestTargetID = candidate->GetID();
		}
	});

	return bestTargetID;
}

} // namespace HEIN
