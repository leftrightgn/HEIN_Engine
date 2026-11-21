#include "pch.h"
#include "AnimationTypes.h"
#include <algorithm>

namespace HEIN
{
	static std::string NormalizeTagKey(const std::string& name)
	{
		std::string key;
		key.reserve(name.size());
		for (char ch : name)
		{
			if (ch >= 'A' && ch <= 'Z')
			{
				key.push_back(static_cast<char>(ch + ('a' - 'A')));
			}
			else
			{
				key.push_back(ch);
			}
		}
		return key;
	}

	BoneTRS BoneTRS::FromMatrix(DirectX::FXMMATRIX mat) noexcept
	{
		BoneTRS result;
		DirectX::XMVECTOR s = DirectX::XMVectorSet(1.0f, 1.0f, 1.0f, 0.0f);
		DirectX::XMVECTOR r = DirectX::XMQuaternionIdentity();
		DirectX::XMVECTOR t = DirectX::XMVectorZero();
		if (DirectX::XMMatrixDecompose(&s, &r, &t, mat))
		{
			r = DirectX::XMQuaternionNormalize(r);
			DirectX::XMStoreFloat3(&result.scale, s);
			DirectX::XMStoreFloat4(&result.rotation, r);
			DirectX::XMStoreFloat3(&result.translation, t);
		}
		return result;
	}

	void AnimationPose::Resize(size_t boneCount)
	{
		localBones.assign(boneCount, BoneTRS{});
		rootDeltaTranslation = DirectX::SimpleMath::Vector3::Zero;
		rootDeltaRotation = DirectX::SimpleMath::Quaternion::Identity;
	}

	void AnimationPose::ResetToIdentity()
	{
		for (BoneTRS& bone : localBones)
		{
			bone = BoneTRS{};
		}
		rootDeltaTranslation = DirectX::SimpleMath::Vector3::Zero;
		rootDeltaRotation = DirectX::SimpleMath::Quaternion::Identity;
	}

	TagRegistry& TagRegistry::Instance()
	{
		static TagRegistry s_instance;
		return s_instance;
	}

	uint8_t TagRegistry::GetOrRegisterBit(const std::string& tagName)
	{
		if (tagName.empty()) return TagBitset::INVALID_BIT;

		const std::string key = NormalizeTagKey(tagName);
		const auto it = m_nameToBit.find(key);
		if (it != m_nameToBit.end())
		{
			return it->second;
		}

		if (m_nextBit >= TagBitset::MAX_TAGS)
		{
			return TagBitset::INVALID_BIT;
		}

		const uint8_t bit = m_nextBit++;
		m_nameToBit[key] = bit;
#if HEIN_WITH_EDITOR
		m_bitToName[bit] = tagName;
#endif
		return bit;
	}

	uint8_t TagRegistry::TryGetBit(const std::string& tagName) const
	{
		if (tagName.empty()) return TagBitset::INVALID_BIT;
		const std::string key = NormalizeTagKey(tagName);
		const auto it = m_nameToBit.find(key);
		return (it != m_nameToBit.end()) ? it->second : TagBitset::INVALID_BIT;
	}

	TagBitset TagRegistry::MakeMask(const std::vector<std::string>& tagNames)
	{
		TagBitset mask;
		for (const std::string& name : tagNames)
		{
			const uint8_t bit = GetOrRegisterBit(name);
			if (bit != TagBitset::INVALID_BIT)
			{
				mask.SetBit(bit);
			}
		}
		return mask;
	}

#if HEIN_WITH_EDITOR
	const std::string& TagRegistry::GetTagName(uint8_t bitIndex) const
	{
		static const std::string s_empty;
		if (bitIndex >= TagBitset::MAX_TAGS) return s_empty;
		return m_bitToName[bitIndex];
	}

	std::string TagRegistry::FormatMask(const TagBitset& mask) const
	{
		std::string formatted;
		for (uint8_t bit = 0; bit < m_nextBit; ++bit)
		{
			if (!mask.HasBit(bit)) continue;
			if (!formatted.empty()) formatted += " | ";
			formatted += m_bitToName[bit].empty() ? std::to_string(bit) : m_bitToName[bit];
		}
		return formatted.empty() ? std::string("None") : formatted;
	}
#endif

	BoneMaskAsset BoneMaskAsset::BuildFromSubtreeIndices(
		const std::string& maskName,
		size_t boneCount,
		const int* parentIndices,
		int rootBoneIndex,
		float weight
	)
	{
		BoneMaskAsset mask;
		mask.name = maskName;
		mask.boneWeights.assign(boneCount, 0.0f);

		if (boneCount == 0 || !parentIndices || rootBoneIndex < 0 || rootBoneIndex >= static_cast<int>(boneCount))
		{
			return mask;
		}

		const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
		mask.boneWeights[static_cast<size_t>(rootBoneIndex)] = clampedWeight;

		for (size_t i = 0; i < boneCount; ++i)
		{
			if (static_cast<int>(i) == rootBoneIndex) continue;

			// Walk ancestor chain with a bounded hop count to stay safe on cyclic rig inputs.
			int parentIdx = parentIndices[i];
			size_t hops = 0;
			while (parentIdx >= 0 && parentIdx < static_cast<int>(boneCount) && hops < boneCount)
			{
				if (parentIdx == rootBoneIndex)
				{
					mask.boneWeights[i] = clampedWeight;
					break;
				}
				parentIdx = parentIndices[static_cast<size_t>(parentIdx)];
				++hops;
			}
		}
		return mask;
	}
}
