#include "pch.h"
#include "SpringCameraMode.h"
#include "CameraCollisionHelper.h"
#include "Components/TransformComponent.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <cmath>


namespace HEIN
{
HEIN::SpringCameraMode::SpringCameraMode(
	HEIN::ActorManager* manager,
	HEIN::ActorID targetID,
	const DirectX::SimpleMath::Vector3* desiredTarget, 
	float followDistance, 
	float heightOffset, 
	float /*freq*/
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
			if (m_hasPrevActorPos && m_manualInputCooldown <= 0.0f && deltaTime > 0.0001f)
			{
				float distMoved = moveDelta.Length();
				float speed = distMoved / deltaTime;
				if (speed > 2.0f && distMoved > 0.0001f)
				{
					DirectX::SimpleMath::Vector3 moveDir = moveDelta / distMoved;
					DirectX::SimpleMath::Quaternion yawOnly = DirectX::SimpleMath::Quaternion::CreateFromYawPitchRoll(m_currentYaw, 0.0f, 0.0f);
					DirectX::SimpleMath::Vector3 camRightFlat = DirectX::SimpleMath::Vector3::Transform(DirectX::SimpleMath::Vector3::Right, yawOnly);
					camRightFlat.y = 0.0f;
					if (camRightFlat.LengthSquared() > 0.0001f)
					{
						camRightFlat.Normalize();
						m_targetYaw += -moveDir.Dot(camRightFlat) * 0.45f * deltaTime;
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
		m_currentYaw = m_targetYaw;
		m_currentPitch = m_targetPitch;
		m_currentDistance = m_followDistance;
		m_isInitialized = true;
	}

	// Smooth Pivot Point (Target Lag / Anti-Jitter for Head Bobbing)
	float pivotAlpha = 1.0f - std::exp(-PIVOT_SMOOTH_SPEED * deltaTime);
	m_currentPivot = DirectX::SimpleMath::Vector3::Lerp(m_currentPivot, rawTarget, pivotAlpha);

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

void HEIN::SpringCameraMode::SetFrequency(float /*freq*/)
{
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
