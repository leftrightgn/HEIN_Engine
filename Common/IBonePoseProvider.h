#pragma once
#include "Common/SkeletonProfile.h"
#include <SimpleMath.h>
#include <cstdint>
#include <string>

namespace HEIN
{
	// Read-only bone query interface so collider systems stay decoupled from model rendering classes
	class IBonePoseProvider
	{
	public:
		virtual ~IBonePoseProvider() = default;
		virtual bool IsPoseProviderActive() const noexcept = 0;
		virtual uint32_t GetPoseModelVersion() const noexcept = 0;
		virtual size_t GetPoseBoneCount() const = 0;
		virtual std::string GetPoseBoneName(int index) const = 0;
		virtual int FindPoseBoneIndex(const std::wstring& boneName) const = 0;
		virtual const SkeletonProfile& GetPoseSkeletonProfile() const noexcept = 0;
		virtual DirectX::SimpleMath::Vector3 GetPoseBoneWorldPosition(
			int boneIndex,
			const DirectX::SimpleMath::Matrix& actorWorld
		) const = 0;
		virtual DirectX::SimpleMath::Matrix GetPoseBoneWorldMatrix(
			int boneIndex,
			const DirectX::SimpleMath::Matrix& actorWorld
		) const = 0;
	};
}
