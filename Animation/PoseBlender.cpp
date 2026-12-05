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

	static DirectX::XMVECTOR ResolvePoseModelRotation(
		size_t idx,
		const AnimationPose& pose,
		const int* parentIndices,
		size_t count,
		DirectX::XMVECTOR* modelRotations,
		uint8_t* visitState
	) noexcept;

	void PoseBlender::BlendMaskedOverride(
		AnimationPose& inOutBase,
		const AnimationPose& overlay,
		const BoneMaskAsset& mask,
		float layerWeight,
		const int* parentBoneIndices,
		int stabilizeNeckBoneIdx,
		int stabilizeHeadBoneIdx
	)
	{
		const float clampedLayerWeight = std::clamp(layerWeight, 0.0f, 1.0f);
		if (clampedLayerWeight <= 0.0001f) return;

		const size_t count = std::min(inOutBase.BoneCount(), overlay.BoneCount());
		if (count == 0) return;

		// Collect the neck-to-head chain (from neck through head, including intermediate neck bones) for model-space gaze stabilization.
		int headChain[8] = {};
		size_t headChainCount = 0;
		const bool wantHeadStabilize = (parentBoneIndices != nullptr) &&
			(stabilizeHeadBoneIdx >= 0 && static_cast<size_t>(stabilizeHeadBoneIdx) < count);
		if (wantHeadStabilize)
		{
			int revChain[8] = {};
			size_t revCount = 0;
			int curr = stabilizeHeadBoneIdx;
			while (curr >= 0 && static_cast<size_t>(curr) < count && revCount < 8)
			{
				revChain[revCount++] = curr;
				if (curr == stabilizeNeckBoneIdx || stabilizeNeckBoneIdx < 0)
				{
					break;
				}
				const int parent = parentBoneIndices[static_cast<size_t>(curr)];
				if (parent == curr) break;
				curr = parent;
			}
			// Reverse into top-down order (Neck -> ... -> Head) so each bone resolves against its stabilized parent.
			for (size_t k = 0; k < revCount; ++k)
			{
				headChain[k] = revChain[revCount - 1 - k];
			}
			headChainCount = revCount;
		}

		// Snapshot pre-blend model-space orientations for the neck/head chain so feathered spine damping never injects uncancelled counter-twist into the head.
		DirectX::XMVECTOR preBaseModelR[8] = {};
		DirectX::XMVECTOR preOverlayModelR[8] = {};
		if (headChainCount > 0)
		{
			static constexpr size_t STACK_BONES = 256;
			DirectX::XMVECTOR stackBaseModel[STACK_BONES];
			DirectX::XMVECTOR stackOverlayModel[STACK_BONES];
			uint8_t stackBaseState[STACK_BONES];
			uint8_t stackOverlayState[STACK_BONES];
			std::vector<DirectX::XMVECTOR> heapBaseModel;
			std::vector<DirectX::XMVECTOR> heapOverlayModel;
			std::vector<uint8_t> heapBaseState;
			std::vector<uint8_t> heapOverlayState;
			DirectX::XMVECTOR* baseModelPtr = stackBaseModel;
			DirectX::XMVECTOR* overlayModelPtr = stackOverlayModel;
			uint8_t* baseStatePtr = stackBaseState;
			uint8_t* overlayStatePtr = stackOverlayState;
			if (count > STACK_BONES)
			{
				heapBaseModel.resize(count);
				heapOverlayModel.resize(count);
				heapBaseState.assign(count, 0);
				heapOverlayState.assign(count, 0);
				baseModelPtr = heapBaseModel.data();
				overlayModelPtr = heapOverlayModel.data();
				baseStatePtr = heapBaseState.data();
				overlayStatePtr = heapOverlayState.data();
			}
			else
			{
				std::fill(baseStatePtr, baseStatePtr + count, static_cast<uint8_t>(0));
				std::fill(overlayStatePtr, overlayStatePtr + count, static_cast<uint8_t>(0));
			}
			for (size_t k = 0; k < headChainCount; ++k)
			{
				const size_t bi = static_cast<size_t>(headChain[k]);
				preBaseModelR[k] = ResolvePoseModelRotation(bi, inOutBase, parentBoneIndices, count, baseModelPtr, baseStatePtr);
				preOverlayModelR[k] = ResolvePoseModelRotation(bi, overlay, parentBoneIndices, count, overlayModelPtr, overlayStatePtr);
			}
		}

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

		// Re-express Neck..Head in model space against the post-blend spine so the head preserves its steady forward gaze without counter-twist shake.
		if (headChainCount > 0)
		{
			static constexpr size_t STACK_BONES = 256;
			DirectX::XMVECTOR stackFinalModel[STACK_BONES];
			uint8_t stackFinalState[STACK_BONES];
			std::vector<DirectX::XMVECTOR> heapFinalModel;
			std::vector<uint8_t> heapFinalState;
			DirectX::XMVECTOR* finalModelPtr = stackFinalModel;
			uint8_t* finalStatePtr = stackFinalState;
			if (count > STACK_BONES)
			{
				heapFinalModel.resize(count);
				heapFinalState.assign(count, 0);
				finalModelPtr = heapFinalModel.data();
				finalStatePtr = heapFinalState.data();
			}
			else
			{
				std::fill(finalStatePtr, finalStatePtr + count, static_cast<uint8_t>(0));
			}
			for (size_t k = 0; k < headChainCount; ++k)
			{
				const size_t bi = static_cast<size_t>(headChain[k]);
				const float maskW = (bi < mask.boneWeights.size()) ? mask.boneWeights[bi] : 0.0f;
				const float w = std::clamp(clampedLayerWeight * maskW, 0.0f, 1.0f);
				const int parentIdx = parentBoneIndices[bi];
				const DirectX::XMVECTOR parentModelR = (parentIdx >= 0 && static_cast<size_t>(parentIdx) < count && static_cast<size_t>(parentIdx) != bi)
					? ResolvePoseModelRotation(static_cast<size_t>(parentIdx), inOutBase, parentBoneIndices, count, finalModelPtr, finalStatePtr)
					: DirectX::XMQuaternionIdentity();

				DirectX::XMVECTOR oModel = preOverlayModelR[k];
				if (DirectX::XMVectorGetX(DirectX::XMVector4Dot(preBaseModelR[k], oModel)) < 0.0f)
				{
					oModel = DirectX::XMVectorNegate(oModel);
				}
				const DirectX::XMVECTOR desiredModelR = (w <= 0.0001f)
					? preBaseModelR[k]
					: ((w >= 0.9999f)
						? oModel
						: DirectX::XMQuaternionNormalize(DirectX::XMQuaternionSlerp(preBaseModelR[k], oModel, w)));

				const DirectX::XMVECTOR stabilizedLocalR = DirectX::XMQuaternionNormalize(
					DirectX::XMQuaternionMultiply(desiredModelR, DirectX::XMQuaternionConjugate(parentModelR))
				);
				DirectX::XMStoreFloat4(&inOutBase.localBones[bi].rotation, stabilizedLocalR);
				finalModelPtr[bi] = desiredModelR;
				finalStatePtr[bi] = 2;
			}
		}
	}

	static DirectX::XMVECTOR ResolvePoseModelRotation(
		size_t idx,
		const AnimationPose& pose,
		const int* parentIndices,
		size_t count,
		DirectX::XMVECTOR* modelRotations,
		uint8_t* visitState
	) noexcept
	{
		if (visitState[idx] == 2) return modelRotations[idx];
		if (visitState[idx] == 1) return DirectX::XMQuaternionIdentity();

		visitState[idx] = 1;
		const DirectX::XMVECTOR localR = DirectX::XMQuaternionNormalize(
			DirectX::XMLoadFloat4(&pose.localBones[idx].rotation)
		);
		const int parentIdx = parentIndices[idx];
		DirectX::XMVECTOR result = localR;
		if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < count && static_cast<size_t>(parentIdx) != idx)
		{
			const DirectX::XMVECTOR parentModelR = ResolvePoseModelRotation(
				static_cast<size_t>(parentIdx),
				pose,
				parentIndices,
				count,
				modelRotations,
				visitState
			);
			result = DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(localR, parentModelR));
		}
		modelRotations[idx] = result;
		visitState[idx] = 2;
		return result;
	}

	static DirectX::XMVECTOR ResolveMeshSpaceBlendedBone(
		size_t idx,
		AnimationPose& inOutBase,
		const AnimationPose& overlay,
		const BoneMaskAsset& mask,
		const int* parentIndices,
		size_t count,
		float clampedLayerWeight,
		float clampedMeshSpaceWeight,
		float autoReleaseStartDeg,
		float autoReleaseEndDeg,
		const DirectX::XMVECTOR* baseModelR,
		const DirectX::XMVECTOR* overlayModelR,
		DirectX::XMVECTOR* finalModelR,
		uint8_t* finalState
	) noexcept
	{
		if (finalState[idx] == 2) return finalModelR[idx];
		if (finalState[idx] == 1) return DirectX::XMQuaternionIdentity();

		finalState[idx] = 1;
		const int parentIdx = parentIndices[idx];
		const bool hasParent = (parentIdx >= 0 && static_cast<size_t>(parentIdx) < count && static_cast<size_t>(parentIdx) != idx);
		const DirectX::XMVECTOR parentModelR = hasParent
			? ResolveMeshSpaceBlendedBone(
				static_cast<size_t>(parentIdx),
				inOutBase,
				overlay,
				mask,
				parentIndices,
				count,
				clampedLayerWeight,
				clampedMeshSpaceWeight,
				autoReleaseStartDeg,
				autoReleaseEndDeg,
				baseModelR,
				overlayModelR,
				finalModelR,
				finalState
			)
			: DirectX::XMQuaternionIdentity();

		const float maskW = (idx < mask.boneWeights.size()) ? mask.boneWeights[idx] : 0.0f;
		const float w = std::clamp(clampedLayerWeight * maskW, 0.0f, 1.0f);
		if (w <= 0.0001f)
		{
			const DirectX::XMVECTOR baseLocalR = DirectX::XMQuaternionNormalize(
				DirectX::XMLoadFloat4(&inOutBase.localBones[idx].rotation)
			);
			const DirectX::XMVECTOR solvedModelR = hasParent
				? DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(baseLocalR, parentModelR))
				: baseLocalR;
			finalModelR[idx] = solvedModelR;
			finalState[idx] = 2;
			return solvedModelR;
		}

		BoneTRS& baseBone = inOutBase.localBones[idx];
		const BoneTRS& overlayBone = overlay.localBones[idx];
		if (w >= 0.9999f)
		{
			baseBone.translation = overlayBone.translation;
			baseBone.scale = overlayBone.scale;
		}
		else
		{
			const DirectX::XMVECTOR ta = DirectX::XMLoadFloat3(&baseBone.translation);
			const DirectX::XMVECTOR tb = DirectX::XMLoadFloat3(&overlayBone.translation);
			const DirectX::XMVECTOR sa = DirectX::XMLoadFloat3(&baseBone.scale);
			const DirectX::XMVECTOR sb = DirectX::XMLoadFloat3(&overlayBone.scale);
			DirectX::XMStoreFloat3(&baseBone.translation, DirectX::XMVectorLerp(ta, tb, w));
			DirectX::XMStoreFloat3(&baseBone.scale, DirectX::XMVectorLerp(sa, sb, w));
		}

		// Local-space SLERP fallback when meshSpaceWeight < 1.0 or when auto-released on large torso twists.
		const DirectX::XMVECTOR baseLocalR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&baseBone.rotation));
		DirectX::XMVECTOR overlayLocalR = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&overlayBone.rotation));
		if (DirectX::XMVectorGetX(DirectX::XMVector4Dot(baseLocalR, overlayLocalR)) < 0.0f)
		{
			overlayLocalR = DirectX::XMVectorNegate(overlayLocalR);
		}
		const DirectX::XMVECTOR localBlendR = (w >= 0.9999f)
			? overlayLocalR
			: DirectX::XMQuaternionNormalize(DirectX::XMQuaternionSlerp(baseLocalR, overlayLocalR, w));

		// Blend target rotation in character space, then express relative to live animated parent so parent twist cancels out.
		const DirectX::XMVECTOR bModel = baseModelR[idx];
		DirectX::XMVECTOR oModel = overlayModelR[idx];
		if (DirectX::XMVectorGetX(DirectX::XMVector4Dot(bModel, oModel)) < 0.0f)
		{
			oModel = DirectX::XMVectorNegate(oModel);
		}
		const DirectX::XMVECTOR desiredModelR = (w >= 0.9999f)
			? oModel
			: DirectX::XMQuaternionNormalize(DirectX::XMQuaternionSlerp(bModel, oModel, w));

		DirectX::XMVECTOR meshLocalR = hasParent
			? DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(desiredModelR, DirectX::XMQuaternionConjugate(parentModelR)))
			: desiredModelR;

		// Smoothly relax anti-swing during heavy torso/hip pivots so the shoulder never twists backward unnaturally.
		float effectiveMeshWeight = clampedMeshSpaceWeight;
		if (hasParent && autoReleaseEndDeg > autoReleaseStartDeg + 0.01f)
		{
			const float absDot = std::clamp(
				std::abs(DirectX::XMVectorGetX(DirectX::XMVector4Dot(parentModelR, overlayModelR[static_cast<size_t>(parentIdx)]))),
				0.0f,
				1.0f
			);
			const float parentAngleDeg = DirectX::XMConvertToDegrees(2.0f * std::acos(absDot));
			if (parentAngleDeg >= autoReleaseEndDeg)
			{
				effectiveMeshWeight = 0.0f;
			}
			else if (parentAngleDeg > autoReleaseStartDeg)
			{
				const float t = (parentAngleDeg - autoReleaseStartDeg) / (autoReleaseEndDeg - autoReleaseStartDeg);
				const float release = 1.0f - t * t * (3.0f - 2.0f * t);
				effectiveMeshWeight *= release;
			}
		}

		DirectX::XMVECTOR finalLocalR = localBlendR;
		if (effectiveMeshWeight >= 0.999f)
		{
			finalLocalR = meshLocalR;
		}
		else if (effectiveMeshWeight > 0.001f)
		{
			if (DirectX::XMVectorGetX(DirectX::XMVector4Dot(localBlendR, meshLocalR)) < 0.0f)
			{
				meshLocalR = DirectX::XMVectorNegate(meshLocalR);
			}
			finalLocalR = DirectX::XMQuaternionNormalize(
				DirectX::XMQuaternionSlerp(localBlendR, meshLocalR, effectiveMeshWeight)
			);
		}

		DirectX::XMStoreFloat4(&baseBone.rotation, finalLocalR);
		const DirectX::XMVECTOR solvedModelR = hasParent
			? DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(finalLocalR, parentModelR))
			: finalLocalR;
		finalModelR[idx] = solvedModelR;
		finalState[idx] = 2;
		return solvedModelR;
	}

	void PoseBlender::BlendMaskedMeshSpaceOverride(
		AnimationPose& inOutBase,
		const AnimationPose& overlay,
		const BoneMaskAsset& mask,
		const int* parentBoneIndices,
		float layerWeight,
		float meshSpaceWeight,
		float autoReleaseStartDeg,
		float autoReleaseEndDeg
	)
	{
		const float clampedLayerWeight = std::clamp(layerWeight, 0.0f, 1.0f);
		if (clampedLayerWeight <= 0.0001f) return;

		const float clampedMeshWeight = std::clamp(meshSpaceWeight, 0.0f, 1.0f);
		if (!parentBoneIndices || clampedMeshWeight <= 0.001f)
		{
			BlendMaskedOverride(inOutBase, overlay, mask, clampedLayerWeight);
			return;
		}

		const size_t count = std::min(inOutBase.BoneCount(), overlay.BoneCount());
		if (count == 0) return;

		static constexpr size_t STACK_BONES = 256;
		DirectX::XMVECTOR stackBaseModel[STACK_BONES];
		DirectX::XMVECTOR stackOverlayModel[STACK_BONES];
		DirectX::XMVECTOR stackFinalModel[STACK_BONES];
		uint8_t stackBaseState[STACK_BONES];
		uint8_t stackOverlayState[STACK_BONES];
		uint8_t stackFinalState[STACK_BONES];

		std::vector<DirectX::XMVECTOR> heapBaseModel;
		std::vector<DirectX::XMVECTOR> heapOverlayModel;
		std::vector<DirectX::XMVECTOR> heapFinalModel;
		std::vector<uint8_t> heapBaseState;
		std::vector<uint8_t> heapOverlayState;
		std::vector<uint8_t> heapFinalState;

		DirectX::XMVECTOR* baseModelR = stackBaseModel;
		DirectX::XMVECTOR* overlayModelR = stackOverlayModel;
		DirectX::XMVECTOR* finalModelR = stackFinalModel;
		uint8_t* baseState = stackBaseState;
		uint8_t* overlayState = stackOverlayState;
		uint8_t* finalState = stackFinalState;

		if (count > STACK_BONES)
		{
			heapBaseModel.resize(count);
			heapOverlayModel.resize(count);
			heapFinalModel.resize(count);
			heapBaseState.assign(count, 0);
			heapOverlayState.assign(count, 0);
			heapFinalState.assign(count, 0);
			baseModelR = heapBaseModel.data();
			overlayModelR = heapOverlayModel.data();
			finalModelR = heapFinalModel.data();
			baseState = heapBaseState.data();
			overlayState = heapOverlayState.data();
			finalState = heapFinalState.data();
		}
		else
		{
			std::fill(baseState, baseState + count, static_cast<uint8_t>(0));
			std::fill(overlayState, overlayState + count, static_cast<uint8_t>(0));
			std::fill(finalState, finalState + count, static_cast<uint8_t>(0));
		}

		for (size_t i = 0; i < count; ++i)
		{
			ResolvePoseModelRotation(i, inOutBase, parentBoneIndices, count, baseModelR, baseState);
			ResolvePoseModelRotation(i, overlay, parentBoneIndices, count, overlayModelR, overlayState);
		}
		for (size_t i = 0; i < count; ++i)
		{
			ResolveMeshSpaceBlendedBone(
				i,
				inOutBase,
				overlay,
				mask,
				parentBoneIndices,
				count,
				clampedLayerWeight,
				clampedMeshWeight,
				autoReleaseStartDeg,
				autoReleaseEndDeg,
				baseModelR,
				overlayModelR,
				finalModelR,
				finalState
			);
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
