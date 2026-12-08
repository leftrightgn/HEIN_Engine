#include "pch.h"
#include "TransitCameraMode.h"
#include "CameraCollisionHelper.h"
#include <algorithm>
#include <cmath>

namespace HEIN
{
	TransitCameraMode::TransitCameraMode(ActorManager* manager, const TransitCameraConfig& config)
		: m_manager(manager)
		, m_config(config)
	{
	}

	void TransitCameraMode::OnEnter(CameraData& data)
	{
		m_currentPos = data.position;
		m_currentFovDeg = DirectX::XMConvertToDegrees(data.fov);
		if (m_currentFovDeg < 20.0f || m_currentFovDeg > 110.0f)
		{
			m_currentFovDeg = m_config.aimFovDegrees;
		}

		// Extract initial yaw and pitch from the previous camera forward vector so aiming never snaps.
		DirectX::SimpleMath::Matrix invView = data.viewMatrix.Invert();
		DirectX::SimpleMath::Vector3 forward = invView.Forward();
		if (forward.LengthSquared() < 1e-4f)
		{
			forward = DirectX::SimpleMath::Vector3::UnitZ;
		}
		else
		{
			forward.Normalize();
		}

		m_aimYaw = std::atan2(forward.x, forward.z);
		m_aimPitch = std::clamp(-std::asin(std::clamp(forward.y, -0.95f, 0.95f)), -0.35f, 0.75f);
		m_manualYawOffset = 0.0f;
		m_manualPitchOffset = 0.0f;
		m_currentLook = m_currentPos + forward * 30.0f;
		m_interceptTimer = 0.0f;
		m_isInitialized = true;
	}

	void TransitCameraMode::SetPhase(TransitCameraPhase phase) noexcept
	{
		if (m_phase != phase && phase == TransitCameraPhase::Intercept)
		{
			m_interceptTimer = 0.0f;
		}
		m_phase = phase;
	}

	void TransitCameraMode::SetFramingAnchors(
		const DirectX::SimpleMath::Vector3& sourcePos,
		const DirectX::SimpleMath::Vector3& targetPos,
		const DirectX::SimpleMath::Vector3& transitPos,
		const DirectX::SimpleMath::Vector3& flightDir,
		ActorID ignoredActorID
	) noexcept
	{
		m_sourcePos = sourcePos;
		m_targetPos = targetPos;
		m_transitPos = transitPos;
		m_ignoredActorID = ignoredActorID;
		if (flightDir.LengthSquared() > 1e-4f)
		{
			m_flightDir = flightDir;
			m_flightDir.Normalize();
		}
	}

	void TransitCameraMode::SetThreatFocus(bool hasThreat, const DirectX::SimpleMath::Vector3& threatPos) noexcept
	{
		m_hasThreat = hasThreat;
		m_threatPos = threatPos;
	}

	void TransitCameraMode::SetAimTensionRatio(float ratio) noexcept
	{
		m_aimTensionRatio = std::clamp(ratio, 0.0f, 1.0f);
	}

	void TransitCameraMode::SetInterceptPoint(const DirectX::SimpleMath::Vector3& interceptPos) noexcept
	{
		m_interceptPos = interceptPos;
	}

	DirectX::SimpleMath::Vector3 TransitCameraMode::GetAimForward() const noexcept
	{
		const float cosPitch = std::cos(m_aimPitch);
		DirectX::SimpleMath::Vector3 forward(
			std::sin(m_aimYaw) * cosPitch,
			-std::sin(m_aimPitch),
			std::cos(m_aimYaw) * cosPitch
		);
		if (forward.LengthSquared() > 1e-4f)
		{
			forward.Normalize();
		}
		return forward;
	}

	void TransitCameraMode::ProcessInput(const CameraInputState& input)
	{
		if (m_phase != TransitCameraPhase::Aim) return;
		m_aimYaw -= input.mouseX * m_config.aimMouseSensitivity;
		m_aimPitch = std::clamp(m_aimPitch + input.mouseY * m_config.aimMouseSensitivity, -0.35f, 0.78f);
		m_manualYawOffset = std::clamp(m_manualYawOffset - input.mouseX * m_config.aimMouseSensitivity * 0.65f, -0.55f, 0.55f);
		m_manualPitchOffset = std::clamp(m_manualPitchOffset + input.mouseY * m_config.aimMouseSensitivity * 8.0f, -6.0f, 10.0f);
	}

	void TransitCameraMode::Update(CameraData& outData, float deltaTime, ICameraController& /*controller*/)
	{
		const float dt = std::clamp(deltaTime, 0.0001f, 0.05f);
		DirectX::SimpleMath::Vector3 desiredPos = m_currentPos;
		DirectX::SimpleMath::Vector3 desiredLook = m_currentLook;
		DirectX::SimpleMath::Vector3 occlusionOrigin = m_sourcePos + DirectX::SimpleMath::Vector3(0.0f, 8.0f, 0.0f);
		float desiredFovDeg = m_config.aimFovDegrees;

		if (m_phase == TransitCameraPhase::Aim)
		{
			const DirectX::SimpleMath::Vector3 sourceAnchor = m_sourcePos;
			occlusionOrigin = sourceAnchor;

			if (m_hasThreat)
			{
				// Keep the camera behind the active vessel facing the Boss so slow-mo windups stay front-and-center.
				DirectX::SimpleMath::Vector3 toBoss = m_threatPos - sourceAnchor;
				toBoss.y = 0.0f;
				if (toBoss.LengthSquared() < 1e-4f) toBoss = GetAimForward();
				else toBoss.Normalize();

				if (std::abs(m_manualYawOffset) > 0.0001f)
				{
					const DirectX::SimpleMath::Matrix yawRot = DirectX::SimpleMath::Matrix::CreateRotationY(m_manualYawOffset);
					toBoss = DirectX::SimpleMath::Vector3::TransformNormal(toBoss, yawRot);
					if (toBoss.LengthSquared() > 1e-4f) toBoss.Normalize();
				}

				DirectX::SimpleMath::Vector3 right = toBoss.Cross(DirectX::SimpleMath::Vector3::Up);
				if (right.LengthSquared() > 1e-4f) right.Normalize();

				desiredPos = sourceAnchor
					- toBoss * m_config.aimFollowDistance
					+ DirectX::SimpleMath::Vector3::Up * (m_config.aimHeightOffset + m_manualPitchOffset)
					+ right * m_config.aimShoulderOffset;

				desiredLook = DirectX::SimpleMath::Vector3::Lerp(sourceAnchor, m_threatPos, m_config.aimFocusBias);
			}
			else
			{
				// No hostile nearby: free tactical orbit aimed toward the mouse direction.
				const DirectX::SimpleMath::Vector3 aimForward = GetAimForward();
				DirectX::SimpleMath::Vector3 horizFwd(aimForward.x, 0.0f, aimForward.z);
				if (horizFwd.LengthSquared() < 1e-4f) horizFwd = DirectX::SimpleMath::Vector3::UnitZ;
				horizFwd.Normalize();

				DirectX::SimpleMath::Vector3 right = horizFwd.Cross(DirectX::SimpleMath::Vector3::Up);
				if (right.LengthSquared() > 1e-4f) right.Normalize();

				desiredPos = sourceAnchor
					- aimForward * m_config.aimFollowDistance
					+ DirectX::SimpleMath::Vector3::Up * m_config.aimHeightOffset
					+ right * m_config.aimShoulderOffset;
				desiredLook = sourceAnchor + aimForward * 45.0f;
			}

			// Gradually tighten FOV as aim hold time fills to give a bow-draw tension cue.
			desiredFovDeg = std::lerp(m_config.aimFovDegrees, m_config.aimMaxDrawFovDegrees, m_aimTensionRatio);
		}
		else if (m_phase == TransitCameraPhase::Flight)
		{
			occlusionOrigin = m_transitPos;

			if (m_hasThreat)
			{
				// Glide alongside the flying Soul while keeping the Boss locked front-and-center in frame.
				DirectX::SimpleMath::Vector3 soulToBoss = m_threatPos - m_transitPos;
				soulToBoss.y = 0.0f;
				if (soulToBoss.LengthSquared() < 1e-4f) soulToBoss = m_flightDir;
				else soulToBoss.Normalize();

				DirectX::SimpleMath::Vector3 right = soulToBoss.Cross(DirectX::SimpleMath::Vector3::Up);
				if (right.LengthSquared() > 1e-4f) right.Normalize();

				desiredPos = m_transitPos
					- soulToBoss * m_config.flightFollowDistance
					+ DirectX::SimpleMath::Vector3::Up * m_config.flightHeightOffset
					+ right * m_config.flightShoulderOffset;

				desiredLook = DirectX::SimpleMath::Vector3::Lerp(m_transitPos, m_threatPos, m_config.flightFocusBias);
			}
			else
			{
				// Out of combat: chase cleanly behind the flying Soul toward the destination vessel.
				DirectX::SimpleMath::Vector3 forward = m_flightDir;
				if (forward.LengthSquared() < 1e-4f) forward = DirectX::SimpleMath::Vector3::UnitZ;
				forward.Normalize();

				DirectX::SimpleMath::Vector3 right = forward.Cross(DirectX::SimpleMath::Vector3::Up);
				if (right.LengthSquared() > 1e-4f) right.Normalize();

				desiredPos = m_transitPos
					- forward * m_config.flightFollowDistance
					+ DirectX::SimpleMath::Vector3::Up * m_config.flightHeightOffset
					+ right * m_config.flightShoulderOffset;

				desiredLook = m_targetPos;
			}
			desiredFovDeg = m_config.flightFovDegrees;
		}
		else
		{
			// Intercept kill-cam: punch in tightly on the impact point while facing the attacking hostile.
			m_interceptTimer += dt;
			DirectX::SimpleMath::Vector3 toThreat = m_hasThreat ? (m_threatPos - m_interceptPos) : m_flightDir;
			toThreat.y = 0.0f;
			if (toThreat.LengthSquared() < 1e-4f) toThreat = DirectX::SimpleMath::Vector3::UnitZ;
			else toThreat.Normalize();

			DirectX::SimpleMath::Vector3 right = toThreat.Cross(DirectX::SimpleMath::Vector3::Up);
			if (right.LengthSquared() > 1e-4f) right.Normalize();

			occlusionOrigin = m_interceptPos;
			const float shakeDecay = std::exp(-6.0f * m_interceptTimer);
			const float shakeX = std::sin(m_interceptTimer * 58.0f) * m_config.interceptShakeAmplitude * shakeDecay;
			const float shakeY = std::cos(m_interceptTimer * 47.0f) * m_config.interceptShakeAmplitude * 0.7f * shakeDecay;

			desiredPos = m_interceptPos
				- toThreat * m_config.interceptFollowDistance
				+ DirectX::SimpleMath::Vector3::Up * (m_config.interceptHeightOffset + shakeY)
				+ right * (3.5f + shakeX);

			desiredLook = m_hasThreat
				? DirectX::SimpleMath::Vector3::Lerp(m_interceptPos, m_threatPos, 0.55f)
				: m_interceptPos;
			desiredFovDeg = m_config.interceptFovDegrees;
		}

		// Prevent clipping into walls or floor during high-speed bullet-cam travel.
		desiredPos = CameraCollisionHelper::ResolveOcclusion(
			m_manager,
			m_ignoredActorID,
			occlusionOrigin,
			desiredPos,
			0.6f,
			2.0f
		);

		if (!m_isInitialized)
		{
			m_currentPos = desiredPos;
			m_currentLook = desiredLook;
			m_currentFovDeg = desiredFovDeg;
			m_isInitialized = true;
		}
		else
		{
			const float posAlpha = 1.0f - std::exp(-m_config.positionSmoothSpeed * dt);
			const float lookAlpha = 1.0f - std::exp(-m_config.lookSmoothSpeed * dt);
			const float fovAlpha = 1.0f - std::exp(-m_config.fovSmoothSpeed * dt);
			m_currentPos = DirectX::SimpleMath::Vector3::Lerp(m_currentPos, desiredPos, posAlpha);
			m_currentLook = DirectX::SimpleMath::Vector3::Lerp(m_currentLook, desiredLook, lookAlpha);
			m_currentFovDeg = std::lerp(m_currentFovDeg, desiredFovDeg, fovAlpha);
		}

		DirectX::SimpleMath::Vector3 toLook = m_currentLook - m_currentPos;
		if (toLook.LengthSquared() < 0.05f)
		{
			m_currentLook = m_currentPos + DirectX::SimpleMath::Vector3::UnitZ * 5.0f;
		}

		outData.position = m_currentPos;
		outData.fov = DirectX::XMConvertToRadians(std::clamp(m_currentFovDeg, 25.0f, 105.0f));
		outData.viewMatrix = DirectX::SimpleMath::Matrix::CreateLookAt(
			outData.position,
			m_currentLook,
			DirectX::SimpleMath::Vector3::Up
		);
		DirectX::SimpleMath::Matrix invView = outData.viewMatrix.Invert();
		outData.rotation = DirectX::SimpleMath::Quaternion::CreateFromRotationMatrix(invView);
	}
}
