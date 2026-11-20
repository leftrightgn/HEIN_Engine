#pragma once
#include "SimpleMath.h"
#include "System/CollisionMath.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/MeshColliderComponent.h"
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "Components/ColliderComponent/TerrainColliderComponent.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <vector>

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

			float closestHit = maxDistance;
			DirectX::SimpleMath::Vector3 unitRayDir = rayDir;
			if (unitRayDir.LengthSquared() > 1e-8f)
			{
				unitRayDir.Normalize();
			}

			for (const auto& pair : manager->GetAllActors())
			{
				Actor* actor = pair.second.get();
				if (actor == nullptr || actor->GetID() == ignoredActorID) continue;

				// Mesh Colliders
				actor->ForEachComponent<MeshColliderComponent>([&](MeshColliderComponent* mesh)
				{
					if (mesh == nullptr || mesh->IsTrigger()) return;
					if ((mesh->GetCollisionLayer() & occlusionLayerMask) == 0) return;
					mesh->SyncColliderState();

					const auto& triangles = mesh->GetWorldTriangles();
					if (triangles.empty()) return;

					float boxHitDist = 0.0f;
					if (!mesh->GetWorldAABB().Intersects(rayOrigin, unitRayDir, boxHitDist) || boxHitDist >= closestHit)
					{
						return;
					}

					for (const auto& tri : triangles)
					{
						float hitDist = 0.0f;
						DirectX::SimpleMath::Vector3 hitNormal;
						if (CollisionMath::IntersectRayTriangle(rayOrigin, rayDir, tri, hitDist, hitNormal))
						{
							if (hitDist >= minDistance)
							{
								float safeDist = std::max(minDistance, hitDist - cameraRadius);
								if (safeDist < closestHit)
								{
									closestHit = safeDist;
								}
							}
						}
					}
				});

				// AABB Colliders
				actor->ForEachComponent<AABBColliderComponent>([&](AABBColliderComponent* aabb)
				{
					if (aabb == nullptr || aabb->IsTrigger()) return;
					if ((aabb->GetCollisionLayer() & occlusionLayerMask) == 0) return;
					aabb->SyncColliderState();
					float hitDist = 0.0f;
					if (CollisionMath::SweepSphereVsAABB(rayOrigin, rayDir, cameraRadius, aabb->GetWorldAABB(), hitDist))
					{
						if (hitDist >= minDistance)
						{
							float safeDist = std::max(minDistance, hitDist - cameraRadius);
							if (safeDist < closestHit)
							{
								closestHit = safeDist;
							}
						}
					}
				});

				// OBB Colliders
				actor->ForEachComponent<OBBColliderComponent>([&](OBBColliderComponent* obb)
				{
					if (obb == nullptr || obb->IsTrigger()) return;
					if ((obb->GetCollisionLayer() & occlusionLayerMask) == 0) return;
					obb->SyncColliderState();
					float hitDist = 0.0f;
					if (CollisionMath::SweepSphereVSOBB(rayOrigin, rayDir, cameraRadius, obb->GetWorldOBB(), hitDist))
					{
						if (hitDist >= minDistance)
						{
							float safeDist = std::max(minDistance, hitDist - cameraRadius);
							if (safeDist < closestHit)
							{
								closestHit = safeDist;
							}
						}
					}
				});

				// Terrain Colliders (Ray Marching approximation)
				actor->ForEachComponent<TerrainColliderComponent>([&](TerrainColliderComponent* terrain)
				{
					if (terrain == nullptr || terrain->IsTrigger()) return;
					if ((terrain->GetCollisionLayer() & occlusionLayerMask) == 0) return;
					
					float stepSize = 0.5f; // half meter steps
					float t = minDistance; // Start test at minDistance to avoid false self-occlusion at feet/ground
					while (t <= maxDistance)
					{
						DirectX::SimpleMath::Vector3 p = rayOrigin + rayDir * t;
						float terrainHeight = 0.0f;
						DirectX::SimpleMath::Vector3 terrainNormal;
						if (terrain->GetHeightAtPosition(p.x, p.z, terrainHeight, terrainNormal))
						{
							if (p.y - cameraRadius < terrainHeight)
							{
								float safeDist = std::max(minDistance, t - cameraRadius);
								if (safeDist < closestHit)
								{
									closestHit = safeDist;
								}
								break;
							}
						}
						t += stepSize;
					}
				});
			}

			return closestHit;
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
