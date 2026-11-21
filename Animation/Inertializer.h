#pragma once
#include "AnimationTypes.h"
#include <vector>

namespace HEIN
{
	// Smooths animation cuts via critically damped spring decay on bone offsets.
	class Inertializer
	{
	private:
		AnimationPose m_lastOutputPose;
		std::vector<DirectX::SimpleMath::Vector3> m_lastVelT;
		std::vector<DirectX::SimpleMath::Vector3> m_lastVelR;
		std::vector<DirectX::SimpleMath::Vector3> m_offsetT;
		std::vector<DirectX::SimpleMath::Vector3> m_offsetVelT;
		std::vector<DirectX::SimpleMath::Quaternion> m_offsetR;
		std::vector<DirectX::SimpleMath::Vector3> m_offsetVelR;
		std::vector<DirectX::SimpleMath::Vector3> m_offsetS;
		std::vector<DirectX::SimpleMath::Vector3> m_offsetVelS;

		bool m_hasPrevPose = false;
		bool m_isActive = false;
		bool m_pendingTransition = false;
		float m_halfLife = 0.08f;

	public:
		void Resize(size_t boneCount);
		void Reset();
		void RequestTransition(float transitionDuration);
		bool IsActive() const noexcept { return m_isActive || m_pendingTransition; }

		void Update(
			float deltaTime,
			const AnimationPose& targetPose,
			AnimationPose& outPose,
			int lockedRootBoneIndex = -1,
			bool preserveRootY = true
		);
	};
}
