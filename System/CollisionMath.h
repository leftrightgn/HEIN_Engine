#pragma once
#include "System/ColliderPrimitives.h"
#include <DirectXCollision.h>

namespace HEIN
{
	class CapsuleColliderComponent;
	class OBBColliderComponent;
	class AABBColliderComponent;
	class MeshColliderComponent;
	class TerrainColliderComponent;

	struct CollisionManifold
	{
		bool isColliding = false;
		DirectX::SimpleMath::Vector3 normal = DirectX::SimpleMath::Vector3::Zero; // The direction to push out
		float penetrationDepth = 0.0f;                                            // How far to push out
		DirectX::SimpleMath::Vector3 contactPoint = DirectX::SimpleMath::Vector3::Zero;
	};

	struct Triangle
	{
		DirectX::SimpleMath::Vector3 v0, v1, v2;
	};

	// Core mathematical geometry subsystem responsible for collision detection and intersection tests.
	// Utilizes the Separating Axis Theorem (SAT) evaluating up to 15 axes (3 face normals from A, 
	// 3 face normals from B, and 9 cross products) for OBB-OBB tests. Calculates the Minimum 
	// Translation Vector (MTV) to resolve penetration for solid pushboxes.
	class CollisionMath
	{
	public:
		// Pure primitive intersection tests decoupled from component hierarchy
		static CollisionManifold CheckCapsuleVsOBB(const CapsulePrimitive& capsule, const OBBPrimitive& obb);
		static CollisionManifold CheckOBBvsOBB(const OBBPrimitive& obbA, const OBBPrimitive& obbB);
		static CollisionManifold CheckCapsuleVsAABB(const CapsulePrimitive& capsule, const AABBPrimitive& aabb);
		static CollisionManifold CheckCapsuleVsCapsule(const CapsulePrimitive& capsuleA, const CapsulePrimitive& capsuleB);
		static CollisionManifold CheckSphereVsSphere(const SpherePrimitive& sphereA, const SpherePrimitive& sphereB);
		static CollisionManifold CheckSphereVsCapsule(const SpherePrimitive& sphere, const CapsulePrimitive& capsule);
		static CollisionManifold CheckSphereVsOBB(const SpherePrimitive& sphere, const OBBPrimitive& obb);
		static CollisionManifold CheckSphereVsAABB(const SpherePrimitive& sphere, const AABBPrimitive& aabb);
		static CollisionManifold CheckCapsuleVsMesh(const CapsulePrimitive& capsule, MeshColliderComponent* mesh);
		static CollisionManifold CheckCapsuleVsTerrain(const CapsulePrimitive& capsule, TerrainColliderComponent* terrain);

		static HEIN::CollisionManifold CheckCapsuleVsOBB(HEIN::CapsuleColliderComponent* capsule, HEIN::OBBColliderComponent* obb);

		static HEIN::CollisionManifold CheckOBBvsOBB(HEIN::OBBColliderComponent* obbA, HEIN::OBBColliderComponent* obbB);

		static HEIN::CollisionManifold CheckCapsuleVsAABB(HEIN::CapsuleColliderComponent* capsule, HEIN::AABBColliderComponent* aabb);

		static HEIN::CollisionManifold CheckCapsuleVsCapsule(HEIN::CapsuleColliderComponent* capsuleA, HEIN::CapsuleColliderComponent* capsuleB);

		static HEIN::CollisionManifold CheckCapsuleVsMesh(HEIN::CapsuleColliderComponent* capsule, HEIN::MeshColliderComponent* mesh);

		static HEIN::CollisionManifold CheckCapsuleVsTerrain(HEIN::CapsuleColliderComponent* capsule, HEIN::TerrainColliderComponent* terrain);

		static bool IntersectRayTriangle(
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			const Triangle& triangle,
			float& outDistance,
			DirectX::SimpleMath::Vector3& outNormal
		);

		static bool SweepSphereVSTriangle(
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			float sphereRadius,
			const Triangle& triangle,
			float& outDistance
		);

		static bool SweepSphereVsAABB(
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			float sphereRadius,
			const DirectX::BoundingBox& aabb,
			float& outHitDistance
		);

		static bool SweepSphereVSOBB(
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			float sphereRadius,
			const DirectX::BoundingOrientedBox& obb,
			float& outHitDistance
		);

		static bool RaySphereIntersect(
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			const DirectX::SimpleMath::Vector3& center,
			float radius,
			float& time
		);

		static bool RayCapsuleIntersect(
			const DirectX::SimpleMath::Vector3& rayOrigin,
			const DirectX::SimpleMath::Vector3& rayDir,
			const DirectX::SimpleMath::Vector3& pointA,
			const DirectX::SimpleMath::Vector3& pointB,
			float radius,
			float& time
		);
	};
}
