#pragma once
#include "SimpleMath.h"
#include "System/PhysicsSystem.h"
#include "Entities/ActorManager.h"

namespace HEIN
{
	class CameraCollisionHelper
	{
	public:
		static float ResolveOcclusionDistance(
			ActorManager* manager,
			ActorID ignoredActorID,
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			float maxDistance,
			float cameraRadius = 1.0f,
			float minDistance = 2.0f,
			uint32_t occlusionLayerMask = (CollisionLayer::Layer_Default | CollisionLayer::Layer_Environment | CollisionLayer::Layer_Ground | CollisionLayer::Layer_Wall)
		)
		{
			if (manager == nullptr || maxDistance < 0.001f) return maxDistance;

			RaycastHit hit;
			if (PhysicsSystem::Raycast(*manager, rayOrigin, rayDir, maxDistance, occlusionLayerMask, hit, ignoredActorID, cameraRadius, minDistance))
			{
				return hit.distance;
			}
			return maxDistance;
		}

		static DirectX::SimpleMath::Vector3 ResolveOcclusion(
			ActorManager* manager,
			ActorID ignoredActorID,
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& desiredCamPos,
			float cameraRadius = 1.0f,
			float minDistance = 2.0f,
			uint32_t occlusionLayerMask = (CollisionLayer::Layer_Default | CollisionLayer::Layer_Environment | CollisionLayer::Layer_Ground | CollisionLayer::Layer_Wall)
		)
		{
			if (manager == nullptr) return desiredCamPos;

			DirectX::SimpleMath::Vector3 toCamera = desiredCamPos - rayOrigin;
			float maxDist = toCamera.Length();
			if (maxDist < 0.001f) return desiredCamPos;

			DirectX::SimpleMath::Vector3 rayDir = toCamera / maxDist;
			float safeDist = ResolveOcclusionDistance(manager, ignoredActorID, rayOrigin, rayDir, maxDist, cameraRadius, minDistance, occlusionLayerMask);

			return rayOrigin + rayDir * safeDist;
		}
	};
}
