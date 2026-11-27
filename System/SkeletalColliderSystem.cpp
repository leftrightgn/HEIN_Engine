#include "pch.h"
#include "System/SkeletalColliderSystem.h"
#include "Common/IBonePoseProvider.h"
#include "Components/SkeletalColliderComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <cmath>

namespace HEIN
{
static const IBonePoseProvider* FindActivePoseProvider(Actor* owner)
{
	if (!owner) return nullptr;
	const IBonePoseProvider* fallback = nullptr;
	const IBonePoseProvider* active = nullptr;
	owner->ForEachComponent<IBonePoseProvider>([&](IBonePoseProvider* provider)
	{
		if (!provider) return;
		if (!fallback) fallback = provider;
		if (!active && provider->IsPoseProviderActive())
		{
			active = provider;
		}
	});
	return active ? active : fallback;
}

static DirectX::SimpleMath::Matrix BuildOrthonormalBoneBasis(const DirectX::SimpleMath::Matrix& rawWorld)
{
	// Strip non-uniform scale or shear from bone world matrix so collider dimensions remain in world units
	DirectX::SimpleMath::Vector3 right(rawWorld._11, rawWorld._12, rawWorld._13);
	DirectX::SimpleMath::Vector3 up(rawWorld._21, rawWorld._22, rawWorld._23);
	if (right.LengthSquared() > 1e-6f) right.Normalize();
	else right = DirectX::SimpleMath::Vector3::Right;
	if (up.LengthSquared() > 1e-6f) up.Normalize();
	else up = DirectX::SimpleMath::Vector3::Up;

	DirectX::SimpleMath::Vector3 forward = right.Cross(up);
	if (forward.LengthSquared() > 1e-6f) forward.Normalize();
	else forward = DirectX::SimpleMath::Vector3::Backward;

	up = forward.Cross(right);
	if (up.LengthSquared() > 1e-6f) up.Normalize();
	else up = DirectX::SimpleMath::Vector3::Up;

	DirectX::SimpleMath::Matrix basis = DirectX::SimpleMath::Matrix::Identity;
	basis._11 = right.x;    basis._12 = right.y;    basis._13 = right.z;
	basis._21 = up.x;       basis._22 = up.y;       basis._23 = up.z;
	basis._31 = forward.x;  basis._32 = forward.y;  basis._33 = forward.z;
	basis._41 = rawWorld._41; basis._42 = rawWorld._42; basis._43 = rawWorld._43;
	return basis;
}

void SkeletalColliderSystem::SyncAll(ActorManager& actorManager)
{
	const auto& syncedComps = actorManager.GetActiveComponents<SkeletalColliderComponent>();
	for (SkeletalColliderComponent* comp : syncedComps)
	{
		if (comp)
		{
			SyncComponent(*comp);
		}
	}
}

void SkeletalColliderSystem::SyncComponent(SkeletalColliderComponent& component)
{
	Actor* owner = component.GetOwner();
	if (!owner) return;

	TransformComponent* ownerTransform = owner->GetComponent<TransformComponent>();
	const IBonePoseProvider* poseProvider = FindActivePoseProvider(owner);
	if (!ownerTransform || !poseProvider)
	{
		for (BoneColliderEntry& entry : component.GetEntries())
		{
			entry.worldValid = false;
		}
		return;
	}

	const uint32_t currentVersion = poseProvider->GetPoseModelVersion();
	if (component.IsBoneCacheDirty() ||
		component.GetCachedPoseProvider() != poseProvider ||
		component.GetCachedModelVersion() != currentVersion)
	{
		ResolveBoneIndices(component, *poseProvider);
		component.MarkBoneCacheSynced(poseProvider, currentVersion);
	}

	const DirectX::SimpleMath::Matrix actorWorld = ownerTransform->GetWorldMatrix();
	for (BoneColliderEntry& entry : component.GetEntries())
	{
		EvaluateEntryWorldGeometry(entry, *poseProvider, actorWorld);
	}
}

void SkeletalColliderSystem::ResolveBoneIndices(
	SkeletalColliderComponent& component,
	const IBonePoseProvider& poseProvider
)
{
	const SkeletonProfile& profile = poseProvider.GetPoseSkeletonProfile();
	for (BoneColliderEntry& entry : component.GetEntries())
	{
		const std::wstring& resolvedA = (entry.refMode == BoneReferenceMode::Humanoid)
			? profile.GetBone(entry.humanoidBoneA)
			: entry.boneAName;
		entry.cachedBoneAIndex = resolvedA.empty() ? -1 : poseProvider.FindPoseBoneIndex(resolvedA);

		if (entry.bindMode == BoneBindMode::TwoBoneSpan)
		{
			const std::wstring& resolvedB = (entry.refMode == BoneReferenceMode::Humanoid)
				? profile.GetBone(entry.humanoidBoneB)
				: entry.boneBName;
			entry.cachedBoneBIndex = resolvedB.empty() ? -1 : poseProvider.FindPoseBoneIndex(resolvedB);
		}
		else
		{
			entry.cachedBoneBIndex = -1;
		}
	}
}

void SkeletalColliderSystem::EvaluateEntryWorldGeometry(
	BoneColliderEntry& entry,
	const IBonePoseProvider& poseProvider,
	const DirectX::SimpleMath::Matrix& actorWorld
)
{
	if (entry.cachedBoneAIndex < 0)
	{
		entry.worldValid = false;
		return;
	}

	const float modHeightScale = entry.runtimeModifier.hasOverride ? entry.runtimeModifier.heightScale : 1.0f;
	const float modRadiusScale = entry.runtimeModifier.hasOverride ? entry.runtimeModifier.radiusScale : 1.0f;
	const DirectX::SimpleMath::Vector3 modOffset = entry.runtimeModifier.hasOverride
		? entry.runtimeModifier.offsetDelta
		: DirectX::SimpleMath::Vector3::Zero;

	float baseHeight = entry.height;
	if (entry.bindMode == BoneBindMode::SingleBone)
	{
		const DirectX::SimpleMath::Matrix rawBoneWorld =
			poseProvider.GetPoseBoneWorldMatrix(entry.cachedBoneAIndex, actorWorld);
		entry.boneBasisMatrix = BuildOrthonormalBoneBasis(rawBoneWorld);
	}
	else
	{
		if (entry.cachedBoneBIndex < 0)
		{
			entry.worldValid = false;
			return;
		}

		const DirectX::SimpleMath::Vector3 posA =
			poseProvider.GetPoseBoneWorldPosition(entry.cachedBoneAIndex, actorWorld);
		const DirectX::SimpleMath::Vector3 posB =
			poseProvider.GetPoseBoneWorldPosition(entry.cachedBoneBIndex, actorWorld);
		const DirectX::SimpleMath::Vector3 center = (posA + posB) * 0.5f;
		DirectX::SimpleMath::Vector3 upDir = posA - posB;
		const float worldDistance = upDir.Length();
		if (worldDistance < 0.0001f)
		{
			entry.worldValid = false;
			return;
		}
		upDir /= worldDistance;

		// Build a right-handed orthonormal frame aligned with the bone segment
		DirectX::SimpleMath::Vector3 refDir = DirectX::SimpleMath::Vector3::Up;
		if (std::abs(upDir.Dot(refDir)) > 0.99f)
		{
			refDir = DirectX::SimpleMath::Vector3::Forward;
		}
		DirectX::SimpleMath::Vector3 rightDir = refDir.Cross(upDir);
		if (rightDir.LengthSquared() > 1e-6f) rightDir.Normalize();
		else rightDir = DirectX::SimpleMath::Vector3::Right;
		DirectX::SimpleMath::Vector3 forwardDir = rightDir.Cross(upDir);
		if (forwardDir.LengthSquared() > 1e-6f) forwardDir.Normalize();
		else forwardDir = DirectX::SimpleMath::Vector3::Backward;

		entry.boneBasisMatrix = DirectX::SimpleMath::Matrix::Identity;
		entry.boneBasisMatrix._11 = rightDir.x;   entry.boneBasisMatrix._12 = rightDir.y;   entry.boneBasisMatrix._13 = rightDir.z;
		entry.boneBasisMatrix._21 = upDir.x;      entry.boneBasisMatrix._22 = upDir.y;      entry.boneBasisMatrix._23 = upDir.z;
		entry.boneBasisMatrix._31 = forwardDir.x; entry.boneBasisMatrix._32 = forwardDir.y; entry.boneBasisMatrix._33 = forwardDir.z;
		entry.boneBasisMatrix._41 = center.x;     entry.boneBasisMatrix._42 = center.y;     entry.boneBasisMatrix._43 = center.z;
		baseHeight = std::max(0.001f, worldDistance * entry.spanHeightScale);
	}

	const DirectX::SimpleMath::Matrix localTransform =
		DirectX::SimpleMath::Matrix::CreateFromQuaternion(entry.localRotation) *
		DirectX::SimpleMath::Matrix::CreateTranslation(entry.localOffset + modOffset);
	entry.worldMatrix = localTransform * entry.boneBasisMatrix;

	entry.worldRight = DirectX::SimpleMath::Vector3(entry.worldMatrix._11, entry.worldMatrix._12, entry.worldMatrix._13);
	entry.worldUp = DirectX::SimpleMath::Vector3(entry.worldMatrix._21, entry.worldMatrix._22, entry.worldMatrix._23);
	entry.worldForward = DirectX::SimpleMath::Vector3(entry.worldMatrix._31, entry.worldMatrix._32, entry.worldMatrix._33);
	if (entry.worldRight.LengthSquared() > 1e-6f) entry.worldRight.Normalize();
	if (entry.worldUp.LengthSquared() > 1e-6f) entry.worldUp.Normalize();
	if (entry.worldForward.LengthSquared() > 1e-6f) entry.worldForward.Normalize();

	entry.effectiveRadius = std::max(0.001f, entry.radius * modRadiusScale);
	entry.effectiveHeight = std::max(0.001f, baseHeight * modHeightScale);
	const DirectX::SimpleMath::Vector3 center = entry.worldMatrix.Translation();

	if (entry.shape == ColliderShape::Sphere)
	{
		entry.worldSphere.center = center;
		entry.worldSphere.radius = entry.effectiveRadius;
		const DirectX::BoundingSphere bs(center, entry.effectiveRadius);
		DirectX::BoundingBox::CreateFromSphere(entry.worldBounds, bs);
	}
	else if (entry.shape == ColliderShape::OBB)
	{
		DirectX::SimpleMath::Matrix rotOnly = DirectX::SimpleMath::Matrix::Identity;
		rotOnly._11 = entry.worldRight.x;   rotOnly._12 = entry.worldRight.y;   rotOnly._13 = entry.worldRight.z;
		rotOnly._21 = entry.worldUp.x;      rotOnly._22 = entry.worldUp.y;      rotOnly._23 = entry.worldUp.z;
		rotOnly._31 = entry.worldForward.x; rotOnly._32 = entry.worldForward.y; rotOnly._33 = entry.worldForward.z;
		DirectX::SimpleMath::Quaternion orient = DirectX::SimpleMath::Quaternion::CreateFromRotationMatrix(rotOnly);
		orient.Normalize();

		const DirectX::SimpleMath::Vector3 scaledExtents = entry.extents * modRadiusScale;
		entry.worldOBB.box = DirectX::BoundingOrientedBox(center, scaledExtents, orient);

		DirectX::SimpleMath::Vector3 corners[8];
		entry.worldOBB.box.GetCorners(corners);
		DirectX::BoundingBox::CreateFromPoints(entry.worldBounds, 8, corners, sizeof(DirectX::SimpleMath::Vector3));
	}
	else
	{
		entry.shape = ColliderShape::Capsule;
		entry.worldCapsule.top = center + (entry.worldUp * (entry.effectiveHeight * 0.5f));
		entry.worldCapsule.bottom = center - (entry.worldUp * (entry.effectiveHeight * 0.5f));
		entry.worldCapsule.radius = entry.effectiveRadius;

		const DirectX::SimpleMath::Vector3 radVec(entry.effectiveRadius, entry.effectiveRadius, entry.effectiveRadius);
		const DirectX::SimpleMath::Vector3 minPt =
			DirectX::SimpleMath::Vector3::Min(entry.worldCapsule.top, entry.worldCapsule.bottom) - radVec;
		const DirectX::SimpleMath::Vector3 maxPt =
			DirectX::SimpleMath::Vector3::Max(entry.worldCapsule.top, entry.worldCapsule.bottom) + radVec;
		DirectX::BoundingBox::CreateFromPoints(entry.worldBounds, minPt, maxPt);
	}

	entry.worldValid = true;
}
}
