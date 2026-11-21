#include "pch.h"
#include "Inertializer.h"
#include <algorithm>
#include <cmath>

namespace HEIN
{
	static DirectX::SimpleMath::Vector3 ClampVectorLength(
		const DirectX::SimpleMath::Vector3& v,
		float maxLen
	) noexcept
	{
		const float lenSq = v.LengthSquared();
		if (lenSq <= maxLen * maxLen) return v;
		const float invLen = maxLen / std::sqrt(lenSq);
		return v * invLen;
	}

	// Converts a unit quaternion to scaled angle-axis (axis * angle) with a small-angle Taylor guard.
	static DirectX::SimpleMath::Vector3 QuatToScaledAngleAxis(DirectX::FXMVECTOR qIn) noexcept
	{
		DirectX::XMVECTOR q = DirectX::XMQuaternionNormalize(qIn);
		if (DirectX::XMVectorGetW(q) < 0.0f)
		{
			q = DirectX::XMVectorNegate(q);
		}

		DirectX::XMFLOAT4 qf;
		DirectX::XMStoreFloat4(&qf, q);

		const float sinHalf = std::sqrt(qf.x * qf.x + qf.y * qf.y + qf.z * qf.z);
		if (sinHalf < 1e-6f)
		{
			return DirectX::SimpleMath::Vector3(2.0f * qf.x, 2.0f * qf.y, 2.0f * qf.z);
		}

		const float angle = 2.0f * std::atan2(sinHalf, qf.w);
		const float scale = angle / sinHalf;
		return DirectX::SimpleMath::Vector3(qf.x * scale, qf.y * scale, qf.z * scale);
	}

	static DirectX::SimpleMath::Quaternion QuatFromScaledAngleAxis(
		const DirectX::SimpleMath::Vector3& scaledAxis
	) noexcept
	{
		const float angle = scaledAxis.Length();
		if (angle < 1e-6f)
		{
			DirectX::SimpleMath::Quaternion q(
				0.5f * scaledAxis.x,
				0.5f * scaledAxis.y,
				0.5f * scaledAxis.z,
				1.0f
			);
			q.Normalize();
			return q;
		}

		const float halfAngle = 0.5f * angle;
		const float s = std::sin(halfAngle) / angle;
		const float c = std::cos(halfAngle);
		DirectX::SimpleMath::Quaternion q(
			scaledAxis.x * s,
			scaledAxis.y * s,
			scaledAxis.z * s,
			c
		);
		q.Normalize();
		return q;
	}

	static void DecaySpringVector3(
		DirectX::SimpleMath::Vector3& x,
		DirectX::SimpleMath::Vector3& v,
		float y,
		float dt,
		float eydt
	) noexcept
	{
		// Exact closed-form critically damped spring step that converges smoothly without overshoot.
		const DirectX::SimpleMath::Vector3 j1 = v + x * y;
		x = (x + j1 * dt) * eydt;
		v = (v - j1 * (y * dt)) * eydt;
	}

	void Inertializer::Resize(size_t boneCount)
	{
		m_lastOutputPose.Resize(boneCount);
		m_lastVelT.assign(boneCount, DirectX::SimpleMath::Vector3::Zero);
		m_lastVelR.assign(boneCount, DirectX::SimpleMath::Vector3::Zero);
		m_offsetT.assign(boneCount, DirectX::SimpleMath::Vector3::Zero);
		m_offsetVelT.assign(boneCount, DirectX::SimpleMath::Vector3::Zero);
		m_offsetR.assign(boneCount, DirectX::SimpleMath::Quaternion::Identity);
		m_offsetVelR.assign(boneCount, DirectX::SimpleMath::Vector3::Zero);
		m_offsetS.assign(boneCount, DirectX::SimpleMath::Vector3::Zero);
		m_offsetVelS.assign(boneCount, DirectX::SimpleMath::Vector3::Zero);
		m_hasPrevPose = false;
		m_isActive = false;
		m_pendingTransition = false;
	}

	void Inertializer::Reset()
	{
		m_hasPrevPose = false;
		m_isActive = false;
		m_pendingTransition = false;
		const size_t count = m_lastOutputPose.BoneCount();
		if (count > 0)
		{
			m_lastOutputPose.ResetToIdentity();
			std::fill(m_lastVelT.begin(), m_lastVelT.end(), DirectX::SimpleMath::Vector3::Zero);
			std::fill(m_lastVelR.begin(), m_lastVelR.end(), DirectX::SimpleMath::Vector3::Zero);
			std::fill(m_offsetT.begin(), m_offsetT.end(), DirectX::SimpleMath::Vector3::Zero);
			std::fill(m_offsetVelT.begin(), m_offsetVelT.end(), DirectX::SimpleMath::Vector3::Zero);
			std::fill(m_offsetR.begin(), m_offsetR.end(), DirectX::SimpleMath::Quaternion::Identity);
			std::fill(m_offsetVelR.begin(), m_offsetVelR.end(), DirectX::SimpleMath::Vector3::Zero);
			std::fill(m_offsetS.begin(), m_offsetS.end(), DirectX::SimpleMath::Vector3::Zero);
			std::fill(m_offsetVelS.begin(), m_offsetVelS.end(), DirectX::SimpleMath::Vector3::Zero);
		}
	}

	void Inertializer::RequestTransition(float transitionDuration)
	{
		m_pendingTransition = true;
		m_halfLife = std::clamp(transitionDuration * 0.4f, 0.02f, 0.5f);
	}

	void Inertializer::Update(
		float deltaTime,
		const AnimationPose& targetPose,
		AnimationPose& outPose,
		int lockedRootBoneIndex,
		bool preserveRootY
	)
	{
		const size_t boneCount = targetPose.BoneCount();
		if (boneCount == 0)
		{
			outPose.Resize(0);
			return;
		}

		if (m_lastOutputPose.BoneCount() != boneCount)
		{
			Resize(boneCount);
		}
		if (outPose.BoneCount() != boneCount)
		{
			outPose.Resize(boneCount);
		}

		// Freeze springs during hitstop or zero-dt frames so bone velocities never divide by zero.
		if (deltaTime <= 1e-5f)
		{
			if (m_isActive)
			{
				for (size_t i = 0; i < boneCount; ++i)
				{
					const BoneTRS& tgt = targetPose.localBones[i];
					BoneTRS& dst = outPose.localBones[i];
					dst.translation = tgt.translation + m_offsetT[i];
					dst.scale.x = std::max(0.001f, tgt.scale.x + m_offsetS[i].x);
					dst.scale.y = std::max(0.001f, tgt.scale.y + m_offsetS[i].y);
					dst.scale.z = std::max(0.001f, tgt.scale.z + m_offsetS[i].z);
					const DirectX::XMVECTOR tgtR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&tgt.rotation));
					const DirectX::XMVECTOR offR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&m_offsetR[i]));
					DirectX::XMStoreFloat4(&dst.rotation, DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(tgtR, offR)));
				}
			}
			else
			{
				outPose.localBones = targetPose.localBones;
			}
			outPose.rootDeltaTranslation = targetPose.rootDeltaTranslation;
			outPose.rootDeltaRotation = targetPose.rootDeltaRotation;
			return;
		}

		if (m_pendingTransition)
		{
			m_pendingTransition = false;
			if (m_hasPrevPose)
			{
				for (size_t i = 0; i < boneCount; ++i)
				{
					const BoneTRS& prev = m_lastOutputPose.localBones[i];
					const BoneTRS& tgt = targetPose.localBones[i];

					m_offsetT[i] = prev.translation - tgt.translation;
					m_offsetVelT[i] = ClampVectorLength(m_lastVelT[i], 2000.0f);

					const DirectX::XMVECTOR prevR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&prev.rotation));
					const DirectX::XMVECTOR tgtR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&tgt.rotation));
					// Capture offset such that target * offset = previous along the shortest rotation path.
					DirectX::XMVECTOR diffR = DirectX::XMQuaternionNormalize(
						DirectX::XMQuaternionMultiply(DirectX::XMQuaternionConjugate(tgtR), prevR)
					);
					if (DirectX::XMVectorGetW(diffR) < 0.0f)
					{
						diffR = DirectX::XMVectorNegate(diffR);
					}
					DirectX::XMStoreFloat4(&m_offsetR[i], diffR);
					m_offsetVelR[i] = ClampVectorLength(m_lastVelR[i], 25.0f);

					m_offsetS[i] = prev.scale - tgt.scale;
					m_offsetVelS[i] = DirectX::SimpleMath::Vector3::Zero;

					// Zero locked root XZ translation offsets so inertialization never shifts hips off the capsule.
					if (static_cast<int>(i) == lockedRootBoneIndex)
					{
						m_offsetT[i].x = 0.0f;
						m_offsetT[i].z = 0.0f;
						m_offsetVelT[i].x = 0.0f;
						m_offsetVelT[i].z = 0.0f;
						if (!preserveRootY)
						{
							m_offsetT[i].y = 0.0f;
							m_offsetVelT[i].y = 0.0f;
						}
					}
				}
				m_isActive = true;
			}
		}

		if (m_isActive)
		{
			constexpr float LN2_X2 = 2.0f * 0.69314718056f;
			const float y = LN2_X2 / (m_halfLife + 1e-5f);
			const float eydt = std::exp(-y * deltaTime);
			float maxErrSq = 0.0f;

			for (size_t i = 0; i < boneCount; ++i)
			{
				DecaySpringVector3(m_offsetT[i], m_offsetVelT[i], y, deltaTime, eydt);
				DecaySpringVector3(m_offsetS[i], m_offsetVelS[i], y, deltaTime, eydt);

				DirectX::SimpleMath::Vector3 j0 = QuatToScaledAngleAxis(DirectX::XMLoadFloat4(&m_offsetR[i]));
				DecaySpringVector3(j0, m_offsetVelR[i], y, deltaTime, eydt);
				m_offsetR[i] = QuatFromScaledAngleAxis(j0);

				if (static_cast<int>(i) == lockedRootBoneIndex)
				{
					m_offsetT[i].x = 0.0f;
					m_offsetT[i].z = 0.0f;
					m_offsetVelT[i].x = 0.0f;
					m_offsetVelT[i].z = 0.0f;
					if (!preserveRootY)
					{
						m_offsetT[i].y = 0.0f;
						m_offsetVelT[i].y = 0.0f;
					}
				}

				const BoneTRS& tgt = targetPose.localBones[i];
				BoneTRS& dst = outPose.localBones[i];
				dst.translation = tgt.translation + m_offsetT[i];
				dst.scale.x = std::max(0.001f, tgt.scale.x + m_offsetS[i].x);
				dst.scale.y = std::max(0.001f, tgt.scale.y + m_offsetS[i].y);
				dst.scale.z = std::max(0.001f, tgt.scale.z + m_offsetS[i].z);

				const DirectX::XMVECTOR tgtR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&tgt.rotation));
				const DirectX::XMVECTOR offR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&m_offsetR[i]));
				DirectX::XMStoreFloat4(&dst.rotation, DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(tgtR, offR)));

				maxErrSq = std::max(maxErrSq, m_offsetT[i].LengthSquared());
				maxErrSq = std::max(maxErrSq, j0.LengthSquared());
				maxErrSq = std::max(maxErrSq, m_offsetS[i].LengthSquared());
			}

			if (maxErrSq < 1e-8f)
			{
				for (size_t i = 0; i < boneCount; ++i)
				{
					m_offsetT[i] = DirectX::SimpleMath::Vector3::Zero;
					m_offsetVelT[i] = DirectX::SimpleMath::Vector3::Zero;
					m_offsetR[i] = DirectX::SimpleMath::Quaternion::Identity;
					m_offsetVelR[i] = DirectX::SimpleMath::Vector3::Zero;
					m_offsetS[i] = DirectX::SimpleMath::Vector3::Zero;
					m_offsetVelS[i] = DirectX::SimpleMath::Vector3::Zero;
				}
				m_isActive = false;
			}
		}
		else
		{
			outPose.localBones = targetPose.localBones;
		}

		// Track per-bone velocities so any mid-motion interrupt blends cleanly without a velocity jump.
		const float invDt = 1.0f / std::max(deltaTime, 1.0f / 240.0f);
		if (m_hasPrevPose)
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				const BoneTRS& prev = m_lastOutputPose.localBones[i];
				const BoneTRS& curr = outPose.localBones[i];

				m_lastVelT[i] = (curr.translation - prev.translation) * invDt;

				const DirectX::XMVECTOR prevR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&prev.rotation));
				const DirectX::XMVECTOR currR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&curr.rotation));
				const DirectX::XMVECTOR deltaR = DirectX::XMQuaternionNormalize(
					DirectX::XMQuaternionMultiply(DirectX::XMQuaternionConjugate(prevR), currR)
				);
				m_lastVelR[i] = QuatToScaledAngleAxis(deltaR) * invDt;
			}
		}

		m_lastOutputPose.localBones = outPose.localBones;
		m_hasPrevPose = true;
		outPose.rootDeltaTranslation = targetPose.rootDeltaTranslation;
		outPose.rootDeltaRotation = targetPose.rootDeltaRotation;
	}
}
