#pragma once
#include "SimpleMath.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace HEIN
{
	struct BoneTRS
	{
		DirectX::SimpleMath::Vector3 translation = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Quaternion rotation = DirectX::SimpleMath::Quaternion::Identity;
		DirectX::SimpleMath::Vector3 scale = DirectX::SimpleMath::Vector3::One;

		DirectX::XMMATRIX ToMatrix() const noexcept
		{
			const DirectX::XMVECTOR s = DirectX::XMLoadFloat3(&scale);
			const DirectX::XMVECTOR r = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&rotation));
			const DirectX::XMVECTOR t = DirectX::XMLoadFloat3(&translation);
			return DirectX::XMMatrixScalingFromVector(s) *
				   DirectX::XMMatrixRotationQuaternion(r) *
				   DirectX::XMMatrixTranslationFromVector(t);
		}

		static BoneTRS FromMatrix(DirectX::FXMMATRIX mat) noexcept;
	};

	struct AnimationPose
	{
		std::vector<BoneTRS> localBones;
		DirectX::SimpleMath::Vector3 rootDeltaTranslation = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Quaternion rootDeltaRotation = DirectX::SimpleMath::Quaternion::Identity;

		void Resize(size_t boneCount);
		void ResetToIdentity();
		size_t BoneCount() const noexcept { return localBones.size(); }
		bool IsEmpty() const noexcept { return localBones.empty(); }
	};

	struct ClipHandle
	{
		static constexpr uint16_t INVALID = 0xFFFF;
		uint16_t index = INVALID;
		uint32_t version = 0;

		bool IsValid() const noexcept { return index != INVALID; }
		bool operator==(const ClipHandle& other) const noexcept { return index == other.index && version == other.version; }
		bool operator!=(const ClipHandle& other) const noexcept { return !(*this == other); }
	};

	struct MaskHandle
	{
		static constexpr uint16_t INVALID = 0xFFFF;
		uint16_t index = INVALID;
		uint32_t version = 0;

		bool IsValid() const noexcept { return index != INVALID; }
		bool operator==(const MaskHandle& other) const noexcept { return index == other.index && version == other.version; }
		bool operator!=(const MaskHandle& other) const noexcept { return !(*this == other); }
	};

	// Two 64-bit words hold 128 data-driven animation tags for branchless O(1) filtering.
	struct TagBitset
	{
		static constexpr uint8_t MAX_TAGS = 128;
		static constexpr uint8_t INVALID_BIT = 0xFF;

		uint64_t lo = 0;
		uint64_t hi = 0;

		void SetBit(uint8_t bitIndex) noexcept
		{
			if (bitIndex < 64)
			{
				lo |= (1ULL << bitIndex);
			}
			else if (bitIndex < MAX_TAGS)
			{
				hi |= (1ULL << (bitIndex - 64));
			}
		}

		void ClearBit(uint8_t bitIndex) noexcept
		{
			if (bitIndex < 64)
			{
				lo &= ~(1ULL << bitIndex);
			}
			else if (bitIndex < MAX_TAGS)
			{
				hi &= ~(1ULL << (bitIndex - 64));
			}
		}

		bool HasBit(uint8_t bitIndex) const noexcept
		{
			if (bitIndex < 64) return (lo & (1ULL << bitIndex)) != 0;
			if (bitIndex < MAX_TAGS) return (hi & (1ULL << (bitIndex - 64))) != 0;
			return false;
		}

		void Clear() noexcept
		{
			lo = 0;
			hi = 0;
		}

		bool IsEmpty() const noexcept { return lo == 0 && hi == 0; }

		// Returns true only if every required bit is active and no forbidden bit is set.
		bool Matches(const TagBitset& required, const TagBitset& forbidden) const noexcept
		{
			const bool hasReq = ((lo & required.lo) == required.lo) && ((hi & required.hi) == required.hi);
			const bool noForb = ((lo & forbidden.lo) == 0) && ((hi & forbidden.hi) == 0);
			return hasReq && noForb;
		}

		TagBitset operator|(const TagBitset& other) const noexcept
		{
			return TagBitset{ lo | other.lo, hi | other.hi };
		}

		TagBitset operator&(const TagBitset& other) const noexcept
		{
			return TagBitset{ lo & other.lo, hi & other.hi };
		}

		bool operator==(const TagBitset& other) const noexcept { return lo == other.lo && hi == other.hi; }
		bool operator!=(const TagBitset& other) const noexcept { return !(*this == other); }
	};

	class TagRegistry
	{
	private:
		std::unordered_map<std::string, uint8_t> m_nameToBit;
		uint8_t m_nextBit = 0;
#if HEIN_WITH_EDITOR
		std::string m_bitToName[TagBitset::MAX_TAGS];
#endif

	private:
		TagRegistry() = default;

	public:
		static TagRegistry& Instance();

		uint8_t GetOrRegisterBit(const std::string& tagName);
		uint8_t TryGetBit(const std::string& tagName) const;
		TagBitset MakeMask(const std::vector<std::string>& tagNames);
		size_t GetRegisteredCount() const noexcept { return m_nextBit; }

#if HEIN_WITH_EDITOR
		const std::string& GetTagName(uint8_t bitIndex) const;
		std::string FormatMask(const TagBitset& mask) const;
#endif
	};

	struct TrajectorySample
	{
		float timeOffset = 0.0f;
		DirectX::SimpleMath::Vector3 position = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 facing = DirectX::SimpleMath::Vector3::Forward;
	};

	// Fixed-size movement contract with zero heap allocations so any genre can drive locomotion.
	struct LocomotionIntent
	{
		static constexpr uint32_t MAX_TRAJECTORY_SAMPLES = 4;
		static constexpr uint32_t MAX_PAST_TRAJECTORY_SAMPLES = 2;

		DirectX::SimpleMath::Vector3 desiredVelocity = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 currentVelocity = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 desiredFacing = DirectX::SimpleMath::Vector3::Forward;
		TagBitset requiredTags;
		TagBitset forbiddenTags;
		TrajectorySample pastTrajectory[MAX_PAST_TRAJECTORY_SAMPLES];
		TrajectorySample futureTrajectory[MAX_TRAJECTORY_SAMPLES];
		uint8_t pastTrajectoryCount = 0;
		uint8_t trajectoryCount = 0;
		bool isGrounded = true;
		bool orientToMovement = true;
	};

	struct BoneMaskAsset
	{
		std::string name;
		std::vector<float> boneWeights;

		static BoneMaskAsset BuildFromSubtreeIndices(
			const std::string& maskName,
			size_t boneCount,
			const int* parentIndices,
			int rootBoneIndex,
			float weight = 1.0f
		);
	};

	enum class PoseLayerBlendMode
	{
		Override,
		Additive
	};

	struct PoseLayerRequest
	{
		ClipHandle clip;
		MaskHandle mask;
		PoseLayerBlendMode mode = PoseLayerBlendMode::Override;
		float weight = 0.0f;
		float time = 0.0f;
		bool looping = false;
	};
}
