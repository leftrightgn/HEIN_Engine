#pragma once
#include "AnimationTypes.h"
#include "../Common/SkeletonProfile.h"
#include "Model.h"
#include "SimpleMath.h"
#include <DirectXMath.h>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace HEIN
{
	struct SkeletonBindPose
	{
		std::vector<std::wstring> boneNames;
		std::vector<int> parentIndices;
		std::vector<DirectX::SimpleMath::Vector3> bindTranslations;
		std::vector<DirectX::SimpleMath::Quaternion> bindRotations;
		std::vector<DirectX::SimpleMath::Vector3> bindScales;
		std::vector<DirectX::SimpleMath::Vector3> bindModelPositions;
		std::vector<DirectX::SimpleMath::Quaternion> bindModelRotations;
		int rootBoneIndex = -1;
		int pelvisBoneIndex = -1;

		void ComputeModelSpaceBindPose();
	};

	struct RetargetBoneMapping
	{
		int targetBoneIndex = -1;
		int sourceBoneIndex = -1;
		// Maps source model-space rotation into target model-space orientation with A/T-pose alignment.
		DirectX::SimpleMath::Quaternion modelRotOffset = DirectX::SimpleMath::Quaternion::Identity;
		bool isPelvis = false;
	};

	// Generic model-space cross-skeleton retargeter supporting differing bone hierarchies and rest poses.
	class SkeletonRetargeter
	{
	private:
		SkeletonBindPose m_sourceBind;
		SkeletonBindPose m_targetBind;
		std::vector<int> m_sourceTopoOrder;
		std::vector<int> m_targetTopoOrder;
		std::vector<RetargetBoneMapping> m_mappings;
		std::vector<int> m_targetToMappingIndex;
		float m_hipHeightScale = 1.0f;
		int m_sourceRootIndex = -1;
		int m_sourcePelvisIndex = -1;
		int m_targetRootIndex = -1;
		int m_targetPelvisIndex = -1;
		bool m_stripSourceGroundRoot = false;

	public:
		static std::shared_ptr<const SkeletonBindPose> LoadBindPoseFromSDKMESH(const std::wstring& modelPath);
		static SkeletonBindPose BuildBindPoseFromModel(const DirectX::Model& model);

		bool Build(
			const SkeletonBindPose& sourceBind,
			const SkeletonBindPose& targetBind,
			const SkeletonProfile& sourceProfile,
			const SkeletonProfile& targetProfile
		);

		void RetargetPose(
			const DirectX::SimpleMath::Vector3* srcLocalPos,
			const DirectX::SimpleMath::Quaternion* srcLocalRot,
			size_t srcBoneCount,
			size_t targetBoneCount,
			BoneTRS* outTargetLocalPose
		) const;

		float GetHipHeightScale() const noexcept { return m_hipHeightScale; }
		int GetSourceRootBoneIndex() const noexcept { return m_sourceRootIndex; }
		int GetSourcePelvisBoneIndex() const noexcept { return m_sourcePelvisIndex; }
		size_t GetSourceBoneCount() const noexcept { return m_sourceBind.boneNames.size(); }
		const SkeletonBindPose& GetSourceBindPose() const noexcept { return m_sourceBind; }
		bool HasSeparateSourceGroundRoot() const noexcept
		{
			return m_sourcePelvisIndex >= 0 && m_sourcePelvisIndex != m_sourceRootIndex;
		}
		bool StripsSourceGroundRoot() const noexcept { return m_stripSourceGroundRoot; }
	};
}
