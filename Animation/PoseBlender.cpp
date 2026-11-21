#include "pch.h"
#include "PoseBlender.h"
#include <algorithm>

namespace HEIN
{
	static BoneTRS BlendBoneTRS(const BoneTRS& a, const BoneTRS& b, float alpha) noexcept
	{
		BoneTRS out;
		const DirectX::XMVECTOR ta = DirectX::XMLoadFloat3(&a.translation);
		const DirectX::XMVECTOR tb = DirectX::XMLoadFloat3(&b.translation);
		const DirectX::XMVECTOR sa = DirectX::XMLoadFloat3(&a.scale);
		const DirectX::XMVECTOR sb = DirectX::XMLoadFloat3(&b.scale);
		const DirectX::XMVECTOR ra = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&a.rotation));
		DirectX::XMVECTOR rb = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&b.rotation));

		// Flip target quaternion if dot is negative so SLERP takes the shortest rotation arc.
		if (DirectX::XMVectorGetX(DirectX::XMVector4Dot(ra, rb)) < 0.0f)
		{
			rb = DirectX::XMVectorNegate(rb);
		}

		const DirectX::XMVECTOR outT = DirectX::XMVectorLerp(ta, tb, alpha);
		const DirectX::XMVECTOR outR = DirectX::XMQuaternionNormalize(DirectX::XMQuaternionSlerp(ra, rb, alpha));
		const DirectX::XMVECTOR outS = DirectX::XMVectorLerp(sa, sb, alpha);

		DirectX::XMStoreFloat3(&out.translation, outT);
		DirectX::XMStoreFloat4(&out.rotation, outR);
		DirectX::XMStoreFloat3(&out.scale, outS);
		return out;
	}

	void PoseBlender::BlendPose(
		const AnimationPose& poseA,
		const AnimationPose& poseB,
		float alpha,
		AnimationPose& outPose
	)
	{
		const size_t count = std::min(poseA.BoneCount(), poseB.BoneCount());
		if (count == 0) return;

		if (outPose.BoneCount() != count)
		{
			outPose.Resize(count);
		}

		const float t = std::clamp(alpha, 0.0f, 1.0f);
		for (size_t i = 0; i < count; ++i)
		{
			outPose.localBones[i] = BlendBoneTRS(poseA.localBones[i], poseB.localBones[i], t);
		}
	}

	void PoseBlender::BlendMaskedOverride(
		AnimationPose& inOutBase,
		const AnimationPose& overlay,
		const BoneMaskAsset& mask,
		float layerWeight
	)
	{
		const float clampedLayerWeight = std::clamp(layerWeight, 0.0f, 1.0f);
		if (clampedLayerWeight <= 0.0001f) return;

		const size_t count = std::min(inOutBase.BoneCount(), overlay.BoneCount());
		for (size_t i = 0; i < count; ++i)
		{
			const float maskW = (i < mask.boneWeights.size()) ? mask.boneWeights[i] : 0.0f;
			const float w = std::clamp(clampedLayerWeight * maskW, 0.0f, 1.0f);
			if (w <= 0.0001f) continue;

			if (w >= 0.9999f)
			{
				inOutBase.localBones[i] = overlay.localBones[i];
				continue;
			}

			inOutBase.localBones[i] = BlendBoneTRS(inOutBase.localBones[i], overlay.localBones[i], w);
		}
	}

	void PoseBlender::ComputeAdditiveDelta(
		const AnimationPose& sourcePose,
		const AnimationPose& referencePose,
		int rootBoneIndex,
		bool rotationOnlyChildren,
		AnimationPose& outDelta
	)
	{
		const size_t count = std::min(sourcePose.BoneCount(), referencePose.BoneCount());
		if (count == 0) return;

		if (outDelta.BoneCount() != count)
		{
			outDelta.Resize(count);
		}

		for (size_t i = 0; i < count; ++i)
		{
			const BoneTRS& src = sourcePose.localBones[i];
			const BoneTRS& ref = referencePose.localBones[i];

			const DirectX::XMVECTOR srcR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&src.rotation));
			const DirectX::XMVECTOR refR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&ref.rotation));

			// Compute delta such that reference * delta = source in DirectXMath row-vector order.
			DirectX::XMVECTOR deltaR = DirectX::XMQuaternionNormalize(
				DirectX::XMQuaternionMultiply(DirectX::XMQuaternionConjugate(refR), srcR)
			);
			if (DirectX::XMVectorGetW(deltaR) < 0.0f)
			{
				deltaR = DirectX::XMVectorNegate(deltaR);
			}
			DirectX::XMStoreFloat4(&outDelta.localBones[i].rotation, deltaR);

			if (rotationOnlyChildren && static_cast<int>(i) != rootBoneIndex)
			{
				outDelta.localBones[i].translation = DirectX::SimpleMath::Vector3::Zero;
				outDelta.localBones[i].scale = DirectX::SimpleMath::Vector3::Zero;
			}
			else
			{
				outDelta.localBones[i].translation = src.translation - ref.translation;
				outDelta.localBones[i].scale = src.scale - ref.scale;
			}
		}
	}

	void PoseBlender::ApplyAdditive(
		AnimationPose& inOutBase,
		const AnimationPose& additiveDelta,
		const BoneMaskAsset* optionalMask,
		float layerWeight
	)
	{
		const float clampedLayerWeight = std::clamp(layerWeight, 0.0f, 1.0f);
		if (clampedLayerWeight <= 0.0001f) return;

		const size_t count = std::min(inOutBase.BoneCount(), additiveDelta.BoneCount());
		const DirectX::XMVECTOR identityQ = DirectX::XMQuaternionIdentity();

		for (size_t i = 0; i < count; ++i)
		{
			const float maskW = (optionalMask && i < optionalMask->boneWeights.size())
				? optionalMask->boneWeights[i]
				: 1.0f;
			const float w = std::clamp(clampedLayerWeight * maskW, 0.0f, 1.0f);
			if (w <= 0.0001f) continue;

			BoneTRS& base = inOutBase.localBones[i];
			const BoneTRS& delta = additiveDelta.localBones[i];

			base.translation += delta.translation * w;
			base.scale.x = std::max(0.001f, base.scale.x + delta.scale.x * w);
			base.scale.y = std::max(0.001f, base.scale.y + delta.scale.y * w);
			base.scale.z = std::max(0.001f, base.scale.z + delta.scale.z * w);

			// Scale the additive delta from identity so w=0 leaves base untouched and w=1 applies full offset.
			DirectX::XMVECTOR deltaR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&delta.rotation));
			if (DirectX::XMVectorGetW(deltaR) < 0.0f)
			{
				deltaR = DirectX::XMVectorNegate(deltaR);
			}
			const DirectX::XMVECTOR scaledDeltaR = DirectX::XMQuaternionSlerp(identityQ, deltaR, w);
			const DirectX::XMVECTOR baseR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&base.rotation));
			const DirectX::XMVECTOR outR = DirectX::XMQuaternionNormalize(
				DirectX::XMQuaternionMultiply(baseR, scaledDeltaR)
			);
			DirectX::XMStoreFloat4(&base.rotation, outR);
		}
	}

	void PoseBlender::ConvertTRSToMatrices(
		const AnimationPose& pose,
		DirectX::XMMATRIX* outMatrices,
		size_t maxCount
	)
	{
		if (!outMatrices) return;
		const size_t count = std::min(pose.BoneCount(), maxCount);
		for (size_t i = 0; i < count; ++i)
		{
			outMatrices[i] = pose.localBones[i].ToMatrix();
		}
	}

	void PoseBlender::ConvertMatricesToTRS(
		const DirectX::XMMATRIX* inMatrices,
		size_t boneCount,
		AnimationPose& outPose
	)
	{
		if (!inMatrices || boneCount == 0) return;
		if (outPose.BoneCount() != boneCount)
		{
			outPose.Resize(boneCount);
		}
		for (size_t i = 0; i < boneCount; ++i)
		{
			outPose.localBones[i] = BoneTRS::FromMatrix(inMatrices[i]);
		}
	}
}
