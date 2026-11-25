#include "pch.h"
#include "DirectionalLocomotionPoseSource.h"
#include "../Components/AnimatorComponent.h"
#include <cmath>

namespace HEIN
{
	// Resolves 8-way sector: 0=Fwd, 1=Bwd, 2=Left, 3=Right, 4=FwdLeft, 5=FwdRight, 6=BwdLeft, 7=BwdRight.
	static int ResolveHorizontalSector8Way(
		const DirectX::SimpleMath::Vector3& horizDir,
		const DirectX::SimpleMath::Vector3& actorForward,
		const DirectX::SimpleMath::Vector3& actorRight
	) noexcept
	{
		DirectX::SimpleMath::Vector3 fwd(actorForward.x, 0.0f, actorForward.z);
		if (fwd.LengthSquared() > 0.0001f) fwd.Normalize();
		else fwd = DirectX::SimpleMath::Vector3::Forward;

		DirectX::SimpleMath::Vector3 right(actorRight.x, 0.0f, actorRight.z);
		if (right.LengthSquared() > 0.0001f) right.Normalize();
		else right = DirectX::SimpleMath::Vector3::Right;

		// Project normalized move direction onto actor horizontal axes (diag if both > sin(22.5 deg)).
		static constexpr float DIAG_THRESHOLD = 0.38268343f;
		const float fwdDot = horizDir.Dot(fwd);
		const float rightDot = horizDir.Dot(right);
		if (std::abs(fwdDot) > DIAG_THRESHOLD && std::abs(rightDot) > DIAG_THRESHOLD)
		{
			if (fwdDot >= 0.0f) return (rightDot >= 0.0f) ? 5 : 4;
			return (rightDot >= 0.0f) ? 7 : 6;
		}
		if (std::abs(fwdDot) >= std::abs(rightDot))
		{
			return (fwdDot >= 0.0f) ? 0 : 1;
		}
		return (rightDot >= 0.0f) ? 3 : 2;
	}

	static int FallbackCardinalAxis(int sector) noexcept
	{
		if (sector == 4 || sector == 5) return 0;
		if (sector == 6 || sector == 7) return 1;
		return sector;
	}

	void DirectionalLocomotionPoseSource::SetConfig(const DirectionalLocomotionConfig& config)
	{
		m_config = config;
		m_configDirty = true;
	}

	void DirectionalLocomotionPoseSource::OnAnimSetChanged(const AnimatorComponent& animator)
	{
		m_idleHandle = animator.GetClipHandle(m_config.idleClip);
		m_walkFallbackHandle = animator.GetClipHandle(m_config.walkFallbackClip);
		for (int i = 0; i < 4; ++i)
		{
			m_walkHandles[i] = animator.GetClipHandle(m_config.walkClips[i]);
			m_walkDiagHandles[i] = animator.GetClipHandle(m_config.walkDiagClips[i]);
			m_runHandles[i] = animator.GetClipHandle(m_config.runClips[i]);
			m_runDiagHandles[i] = animator.GetClipHandle(m_config.runDiagClips[i]);
		}

		// Resolve tag bits once at bind/reload time so hot-path Evaluate checks bits in O(1).
		TagRegistry& registry = TagRegistry::Instance();
		m_sprintTagBit = registry.GetOrRegisterBit(m_config.sprintTag);
		m_strafeTagBit = registry.GetOrRegisterBit(m_config.strafeTag);
		m_configDirty = false;
	}

	void DirectionalLocomotionPoseSource::Evaluate(
		float /*deltaTime*/,
		const LocomotionIntent& intent,
		const DirectX::SimpleMath::Vector3& actorForward,
		const DirectX::SimpleMath::Vector3& actorRight,
		const PoseQueryContext& /*context*/,
		PoseSourceCommand& outCommand
	)
	{
		outCommand = PoseSourceCommand{};

		DirectX::SimpleMath::Vector3 horizVel(intent.desiredVelocity.x, 0.0f, intent.desiredVelocity.z);
		const float horizSpeedSq = horizVel.LengthSquared();
		const float thresholdSq = m_config.moveSpeedThreshold * m_config.moveSpeedThreshold;

		ClipHandle selectedClip;
		if (horizSpeedSq <= thresholdSq)
		{
			selectedClip = m_idleHandle;
		}
		else
		{
			const bool hasStrafeTag = (m_strafeTagBit != TagBitset::INVALID_BIT) &&
				intent.requiredTags.HasBit(m_strafeTagBit);
			int sector = 0;
			if (!intent.orientToMovement || hasStrafeTag)
			{
				horizVel.Normalize();
				sector = ResolveHorizontalSector8Way(horizVel, actorForward, actorRight);
			}
			const int cardinalAxis = FallbackCardinalAxis(sector);

			const bool isSprinting = (m_sprintTagBit != TagBitset::INVALID_BIT) &&
				intent.requiredTags.HasBit(m_sprintTagBit);
			if (isSprinting)
			{
				if (sector >= 4 && m_runDiagHandles[sector - 4].IsValid())
				{
					selectedClip = m_runDiagHandles[sector - 4];
				}
				else if (m_runHandles[cardinalAxis].IsValid())
				{
					selectedClip = m_runHandles[cardinalAxis];
				}
				else if (m_runHandles[0].IsValid())
				{
					selectedClip = m_runHandles[0];
				}
			}

			if (!selectedClip.IsValid())
			{
				if (sector >= 4 && m_walkDiagHandles[sector - 4].IsValid())
				{
					selectedClip = m_walkDiagHandles[sector - 4];
				}
				else if (m_walkHandles[cardinalAxis].IsValid())
				{
					selectedClip = m_walkHandles[cardinalAxis];
				}
				else if (m_walkHandles[0].IsValid())
				{
					selectedClip = m_walkHandles[0];
				}
				else if (m_walkFallbackHandle.IsValid())
				{
					selectedClip = m_walkFallbackHandle;
				}
				else
				{
					selectedClip = m_idleHandle;
				}
			}
		}

		if (selectedClip.IsValid())
		{
			outCommand.clip = selectedClip;
			outCommand.blendDuration = m_config.blendDuration;
			outCommand.seekTime = -1.0f;
			outCommand.forceRestart = false;
			outCommand.hasCommand = true;
		}
	}
}
