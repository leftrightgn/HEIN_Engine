#include "pch.h"
#include "SpringCameraMode.h"
#include "CameraCollisionHelper.h"
#include "Components/TransformComponent.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <cmath>


namespace HEIN
{
// Integrate a critically-damped horizontal follow spring so camera motion lags gently at start and recenters without overshoot.
static void StepCriticallyDampedSpringXZ(
	DirectX::SimpleMath::Vector2& inOutPos,
	DirectX::SimpleMath::Vector2& inOutVel,
	const DirectX::SimpleMath::Vector2& target,
	float omega,
	float deltaTime)
{
	const float w = std::max(0.5f, omega);
	const DirectX::SimpleMath::Vector2 x0 = inOutPos - target;
	const DirectX::SimpleMath::Vector2 temp = inOutVel + x0 * w;
	const float decay = std::exp(-w * deltaTime);
	inOutPos = target + (x0 + temp * deltaTime) * decay;
	inOutVel = (inOutVel - temp * (w * deltaTime)) * decay;
}

HEIN::SpringCameraMode::SpringCameraMode(
	HEIN::ActorManager* manager,
	HEIN::ActorID targetID,
	const DirectX::SimpleMath::Vector3* desiredTarget, 
	float followDistance, 
	float heightOffset, 
	float freq
)
	: m_manager(manager)
	, m_targetID(targetID)
	, m_desiredTarget(desiredTarget)
	, m_currentPivot(DirectX::SimpleMath::Vector3::Zero)
	, m_currentDistance(followDistance)
	, m_targetYaw(0.0f)
	, m_currentYaw(0.0f)
	, m_targetPitch(-0.35f)
	, m_currentPitch(-0.35f)
	, m_roll(0.0f)
	, m_mouseSensitivity(DEFAULT_MOUSE_SENSITIVITY)
	, m_followDistance(followDistance)
	, m_heightOffset(heightOffset)
	, m_shoulderOffset(DEFAULT_SHOULDER_OFFSET)
	, m_standingHeight(15.0f)
	, m_isInitialized(false)
{
	m_config.followFrequencyXZ = std::clamp(freq, 0.5f, 30.0f);
}

void HEIN::SpringCameraMode::OnEnter(CameraData& data)
{
	DirectX::SimpleMath::Vector3 backward = DirectX::SimpleMath::Vector3::Transform(
		DirectX::SimpleMath::Vector3::Backward,
		data.rotation
	);

	m_targetYaw = m_currentYaw = std::atan2(backward.x, backward.z);
	m_targetPitch = m_currentPitch = std::asin(std::clamp(-backward.y, -0.99f, 0.99f));
	m_targetPitch = std::clamp(m_targetPitch, MIN_PITCH, MAX_PITCH);
	m_currentPitch = m_targetPitch;

	m_currentDistance = m_followDistance;
	if (m_desiredTarget != nullptr)
	{
		float incomingDist = (data.position - *m_desiredTarget).Length();
		if (incomingDist >= MIN_DISTANCE && incomingDist <= 120.0f)
		{
			m_currentDistance = incomingDist;
			m_currentPivot = data.position - (backward * m_currentDistance) - DirectX::SimpleMath::Vector3(0.0f, m_heightOffset, 0.0f);
		}
		else
		{
			m_currentPivot = *m_desiredTarget;
		}
	}
	m_hasPrevActorPos = false;
	m_manualInputCooldown = 0.0f;
	m_pivotVelocityXZ = DirectX::SimpleMath::Vector2::Zero;
	m_isInitialized = true;
}
void HEIN::SpringCameraMode::ProcessInput(const CameraInputState& input)
{
	m_targetYaw += -input.mouseX * m_mouseSensitivity;
	m_targetPitch += -input.mouseY * m_mouseSensitivity;

	// Clamp pitch to avoid gimbal lock and extreme flip angles
	m_targetPitch = std::clamp(m_targetPitch, MIN_PITCH, MAX_PITCH);

	if (std::abs(input.mouseX) > 0.01f || std::abs(input.mouseY) > 0.01f)
	{
		m_manualInputCooldown = 0.65f;
	}
}

void HEIN::SpringCameraMode::Update(CameraData& outData, float deltaTime, ICameraController& /*controller*/)
{
	if (!m_desiredTarget) return;

	// Prevent physics/lag glitches if frame rate spikes or drops
	deltaTime = std::clamp(deltaTime, 0.0001f, 0.1f);

	DirectX::SimpleMath::Vector3 rawTarget = *m_desiredTarget;

	if (m_manualInputCooldown > 0.0f)
	{
		m_manualInputCooldown = std::max(0.0f, m_manualInputCooldown - deltaTime);
	}

	// Prevent camera from diving into the floor when player dodges / rolls
	bool isActorMoving = false;
	Actor* targetActor = m_manager ? m_manager->GetActor(m_targetID) : nullptr;
	if (targetActor != nullptr)
	{
		TransformComponent* transform = targetActor->GetComponent<TransformComponent>();
		if (transform != nullptr)
		{
			float heightAboveFeet = rawTarget.y - transform->GetPosition().y;
			if (heightAboveFeet > 8.0f)
			{
				m_standingHeight = heightAboveFeet;
			}
			else if (heightAboveFeet < 6.0f)
			{
				// Character is rolling or diving down - maintain stable focus above root
				rawTarget.y = transform->GetPosition().y + m_standingHeight;
			}

			DirectX::SimpleMath::Vector3 actorPos = transform->GetPosition();
			DirectX::SimpleMath::Vector3 moveDelta = actorPos - m_prevActorPos;
			moveDelta.y = 0.0f;
			if (m_hasPrevActorPos && deltaTime > 0.0001f)
			{
				float distMoved = moveDelta.Length();
				float speed = distMoved / deltaTime;
				if (speed > 1.0f && distMoved > 0.0001f)
				{
					isActorMoving = true;
					// Only auto-rotate camera behind sideways movement when explicitly configured (> 0).
					if (m_config.autoFollowYawRate > 0.0001f && m_manualInputCooldown <= 0.0f)
					{
						DirectX::SimpleMath::Vector3 moveDir = moveDelta / distMoved;
						DirectX::SimpleMath::Quaternion yawOnly = DirectX::SimpleMath::Quaternion::CreateFromYawPitchRoll(m_currentYaw, 0.0f, 0.0f);
						DirectX::SimpleMath::Vector3 camRightFlat = DirectX::SimpleMath::Vector3::Transform(DirectX::SimpleMath::Vector3::Right, yawOnly);
						camRightFlat.y = 0.0f;
						if (camRightFlat.LengthSquared() > 0.0001f)
						{
							camRightFlat.Normalize();
							m_targetYaw += -moveDir.Dot(camRightFlat) * m_config.autoFollowYawRate * deltaTime;
						}
					}
				}
			}
			m_prevActorPos = actorPos;
			m_hasPrevActorPos = true;
		}
	}

	if (!m_isInitialized)
	{
		m_currentPivot = rawTarget;
		m_pivotVelocityXZ = DirectX::SimpleMath::Vector2::Zero;
		m_currentYaw = m_targetYaw;
		m_currentPitch = m_targetPitch;
		m_currentDistance = m_followDistance;
		m_isInitialized = true;
	}

	// Hold camera inside a soft deadzone on initial steps, trail smoothly during movement, and recenter at rest.
	const DirectX::SimpleMath::Vector2 targetXZ(rawTarget.x, rawTarget.z);
	DirectX::SimpleMath::Vector2 pivotXZ(m_currentPivot.x, m_currentPivot.z);
	const DirectX::SimpleMath::Vector2 toTarget = targetXZ - pivotXZ;
	const float distXZ = toTarget.Length();

	DirectX::SimpleMath::Vector2 springGoalXZ = targetXZ;
	if (isActorMoving && m_config.deadzoneRadius > 0.001f)
	{
		if (distXZ <= m_config.deadzoneRadius)
		{
			springGoalXZ = pivotXZ;
		}
		else
		{
			springGoalXZ = targetXZ - (toTarget / distXZ) * m_config.deadzoneRadius;
		}
	}

	const float activeOmega = isActorMoving ? m_config.followFrequencyXZ : m_config.recenterFrequencyXZ;
	StepCriticallyDampedSpringXZ(pivotXZ, m_pivotVelocityXZ, springGoalXZ, activeOmega, deltaTime);

	// Clamp horizontal lag so sprinting or knockback never lets the character leave the frame.
	const DirectX::SimpleMath::Vector2 postOffset = targetXZ - pivotXZ;
	const float postDist = postOffset.Length();
	if (m_config.maxLagDistance > 0.1f && postDist > m_config.maxLagDistance)
	{
		const DirectX::SimpleMath::Vector2 dir = postOffset / postDist;
		pivotXZ = targetXZ - dir * m_config.maxLagDistance;
		const float velAlongDir = m_pivotVelocityXZ.Dot(dir);
		if (velAlongDir < 0.0f)
		{
			m_pivotVelocityXZ -= dir * velAlongDir;
		}
	}

	const float vertAlpha = 1.0f - std::exp(-std::max(0.5f, m_config.verticalFollowSpeed) * deltaTime);
	m_currentPivot.x = pivotXZ.x;
	m_currentPivot.y = std::lerp(m_currentPivot.y, rawTarget.y, vertAlpha);
	m_currentPivot.z = pivotXZ.y;

	// Smooth Camera Orbit Rotation (Yaw & Pitch)
	float rotAlpha = 1.0f - std::exp(-ROTATION_SMOOTH_SPEED * deltaTime);

	// Shortest-angle interpolation for Yaw
	float yawDiff = m_targetYaw - m_currentYaw;
	while (yawDiff < -DirectX::XM_PI) yawDiff += DirectX::XM_2PI;
	while (yawDiff > DirectX::XM_PI) yawDiff -= DirectX::XM_2PI;
	m_currentYaw += yawDiff * rotAlpha;

	m_currentPitch = std::lerp(m_currentPitch, m_targetPitch, rotAlpha);

	DirectX::SimpleMath::Quaternion rotation =
		DirectX::SimpleMath::Quaternion::CreateFromYawPitchRoll(m_currentYaw, m_currentPitch, m_roll);

	// Direction Vectors & Pivot Focus
	DirectX::SimpleMath::Vector3 camBackward =
		DirectX::SimpleMath::Vector3::Transform(DirectX::SimpleMath::Vector3::Backward, rotation);

	DirectX::SimpleMath::Vector3 rotRight =
		DirectX::SimpleMath::Vector3::Transform(DirectX::SimpleMath::Vector3::Right, rotation);

	DirectX::SimpleMath::Vector3 shoulder = rotRight * m_shoulderOffset;
	DirectX::SimpleMath::Vector3 upOffset = DirectX::SimpleMath::Vector3::Up * m_heightOffset;
	DirectX::SimpleMath::Vector3 pivotWithOffset = m_currentPivot + upOffset + shoulder;

	// Distance Occlusion Query 
	float occludedDist = CameraCollisionHelper::ResolveOcclusionDistance(
		m_manager,
		m_targetID,
		pivotWithOffset,
		camBackward,
		m_followDistance,
		CAMERA_RADIUS,
		MIN_DISTANCE
	);

	// Asymmetric Distance Smoothing ("Fast In, Smooth Out")
	if (occludedDist < m_currentDistance)
	{
		// Zooming in (wall hit): Fast response so near-plane never clips into geometry
		float inAlpha = 1.0f - std::exp(-ZOOM_IN_SPEED * deltaTime);
		m_currentDistance = std::lerp(m_currentDistance, occludedDist, inAlpha);
		if (m_currentDistance > occludedDist)
		{
			m_currentDistance = occludedDist;
		}
	}
	else
	{
		// Zooming out (open space): Smooth, graceful return to ideal distance
		float outAlpha = 1.0f - std::exp(-ZOOM_OUT_SPEED * deltaTime);
		m_currentDistance = std::lerp(m_currentDistance, occludedDist, outAlpha);
	}

	// Final Camera Placement (Perfect spherical orbit around focus pivot)
	DirectX::SimpleMath::Vector3 finalCamPos = pivotWithOffset + (camBackward * m_currentDistance);

	outData.position = finalCamPos;
	outData.rotation = rotation;

	DirectX::SimpleMath::Matrix camWorld = DirectX::SimpleMath::Matrix::CreateFromQuaternion(rotation);
	camWorld.Translation(finalCamPos);
	outData.viewMatrix = camWorld.Invert();

	outData.fov = DirectX::XMConvertToRadians(SPRING_CAM_FOV);
}

void HEIN::SpringCameraMode::SetFrequency(float freq)
{
	m_config.followFrequencyXZ = std::clamp(freq, 0.5f, 30.0f);
}

void HEIN::SpringCameraMode::SetConfig(const SpringCameraConfig& config) noexcept
{
	m_config.followFrequencyXZ = std::clamp(config.followFrequencyXZ, 0.5f, 30.0f);
	m_config.recenterFrequencyXZ = std::clamp(config.recenterFrequencyXZ, 0.5f, 30.0f);
	m_config.verticalFollowSpeed = std::clamp(config.verticalFollowSpeed, 0.5f, 30.0f);
	m_config.deadzoneRadius = std::clamp(config.deadzoneRadius, 0.0f, 10.0f);
	m_config.maxLagDistance = std::clamp(config.maxLagDistance, 0.5f, 40.0f);
	m_config.autoFollowYawRate = std::clamp(config.autoFollowYawRate, 0.0f, 2.0f);
}

void HEIN::SpringCameraMode::RecenterBehindActor()
{
	if (!m_manager) return;

	Actor* targetActor = m_manager->GetActor(m_targetID);
	if (!targetActor) return;

	TransformComponent* transform = targetActor->GetComponent<TransformComponent>();
	if (!transform) return;

	DirectX::SimpleMath::Vector3 actorForward = transform->GetForward();
	actorForward.y = 0.0f;
	if (actorForward.LengthSquared() < 0.0001f) return;
	actorForward.Normalize();

	float desiredYaw = std::atan2(-actorForward.x, -actorForward.z);
	float diff = desiredYaw - m_currentYaw;
	while (diff < -DirectX::XM_PI) diff += DirectX::XM_2PI;
	while (diff > DirectX::XM_PI) diff -= DirectX::XM_2PI;
	m_targetYaw = m_currentYaw + diff;
	m_targetPitch = -0.25f;
}

} // namespace HEIN
