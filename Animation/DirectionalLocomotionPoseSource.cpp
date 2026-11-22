#include "pch.h"
#include "DirectionalLocomotionPoseSource.h"
#include "../Components/SkinnedModelComponent.h"
#include <cmath>

namespace HEIN
{
	static int ResolveHorizontalAxis(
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

		// Project normalized move direction onto actor horizontal axes (Fwd, Bwd, Left, Right).
		const float fwdDot = horizDir.Dot(fwd);
		const float rightDot = horizDir.Dot(right);
		if (std::abs(fwdDot) >= std::abs(rightDot))
		{
			return (fwdDot >= 0.0f) ? 0 : 1;
		}
		return (rightDot >= 0.0f) ? 3 : 2;
	}

	void DirectionalLocomotionPoseSource::SetConfig(const DirectionalLocomotionConfig& config)
	{
		m_config = config;
		m_configDirty = true;
	}

	void DirectionalLocomotionPoseSource::OnAnimSetChanged(const SkinnedModelComponent& model)
	{
		m_idleHandle = model.GetClipHandle(m_config.idleClip);
		m_walkFallbackHandle = model.GetClipHandle(m_config.walkFallbackClip);
		for (int i = 0; i < 4; ++i)
		{
			m_walkHandles[i] = model.GetClipHandle(m_config.walkClips[i]);
			m_runHandles[i] = model.GetClipHandle(m_config.runClips[i]);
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
			int axis = 0;
			if (!intent.orientToMovement || hasStrafeTag)
			{
				horizVel.Normalize();
				axis = ResolveHorizontalAxis(horizVel, actorForward, actorRight);
			}

			const bool isSprinting = (m_sprintTagBit != TagBitset::INVALID_BIT) &&
				intent.requiredTags.HasBit(m_sprintTagBit);
			if (isSprinting)
			{
				if (m_runHandles[axis].IsValid()) selectedClip = m_runHandles[axis];
				else if (m_runHandles[0].IsValid()) selectedClip = m_runHandles[0];
			}

			if (!selectedClip.IsValid())
			{
				if (m_walkHandles[axis].IsValid()) selectedClip = m_walkHandles[axis];
				else if (m_walkHandles[0].IsValid()) selectedClip = m_walkHandles[0];
				else if (m_walkFallbackHandle.IsValid()) selectedClip = m_walkFallbackHandle;
				else selectedClip = m_idleHandle;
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
