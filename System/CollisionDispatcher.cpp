#include "pch.h"
#include "CollisionDispatcher.h"
#include "CollisionMath.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/CapsuleColliderComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/ColliderComponent/MeshColliderComponent.h"
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "Components/ColliderComponent/TerrainColliderComponent.h"


namespace HEIN
{
// Dispatches appropriate SAT geometry tests based on collider shapes.
// Ensures consistent Minimum Translation Vector (MTV) direction by inverting the normal 
// if the argument order is swapped (e.g., AABB vs Capsule -> Capsule vs AABB).

HEIN::CollisionManifold HEIN::CollisionDispatcher::CheckCollision(HEIN::ColliderComponent* colA, HEIN::ColliderComponent* colB)
{
    HEIN::CollisionManifold resultManifold;
    resultManifold.isColliding = false;

    if (colA == nullptr || colB == nullptr) return resultManifold;

    HEIN::ColliderShape shapeA = colA->GetShape();
    HEIN::ColliderShape shapeB = colB->GetShape();

    // Capsule vs AABB
    if (shapeA == HEIN::ColliderShape::Capsule && shapeB == HEIN::ColliderShape::AABB)
    {
        HEIN::CapsuleColliderComponent* capsule = static_cast<HEIN::CapsuleColliderComponent*>(colA);
        HEIN::AABBColliderComponent* aabb = static_cast<HEIN::AABBColliderComponent*>(colB);
        return HEIN::CollisionMath::CheckCapsuleVsAABB(capsule, aabb);
    }
    else if (shapeA == HEIN::ColliderShape::AABB && shapeB == HEIN::ColliderShape::Capsule)
    {
        HEIN::CapsuleColliderComponent* capsule = static_cast<HEIN::CapsuleColliderComponent*>(colB);
        HEIN::AABBColliderComponent* aabb = static_cast<HEIN::AABBColliderComponent*>(colA);

        resultManifold = HEIN::CollisionMath::CheckCapsuleVsAABB(capsule, aabb);
        resultManifold.normal = resultManifold.normal * -1.0f;
        return resultManifold;
    }
    else if (shapeA == HEIN::ColliderShape::Capsule && shapeB == HEIN::ColliderShape::OBB)
    {
        HEIN::CapsuleColliderComponent* capsule = static_cast<HEIN::CapsuleColliderComponent*>(colA);
        HEIN::OBBColliderComponent* obb = static_cast<HEIN::OBBColliderComponent*>(colB);
        return HEIN::CollisionMath::CheckCapsuleVsOBB(capsule, obb);
    }
    else if (shapeA == HEIN::ColliderShape::OBB && shapeB == HEIN::ColliderShape::Capsule)
    {
        HEIN::CapsuleColliderComponent* capsule = static_cast<HEIN::CapsuleColliderComponent*>(colB);
        HEIN::OBBColliderComponent* obb = static_cast<HEIN::OBBColliderComponent*>(colA);

        resultManifold = HEIN::CollisionMath::CheckCapsuleVsOBB(capsule, obb);
        resultManifold.normal = resultManifold.normal * -1.0f;
        return resultManifold;
    }
    else if (shapeA == HEIN::ColliderShape::Capsule && shapeB == HEIN::ColliderShape::Capsule)
    {
        HEIN::CapsuleColliderComponent* capsuleA = static_cast<HEIN::CapsuleColliderComponent*>(colA);
        HEIN::CapsuleColliderComponent* capsuleB = static_cast<HEIN::CapsuleColliderComponent*>(colB);
        return HEIN::CollisionMath::CheckCapsuleVsCapsule(capsuleA, capsuleB);
    }
    else if (shapeA == HEIN::ColliderShape::OBB && shapeB == HEIN::ColliderShape::OBB)
    {
        HEIN::OBBColliderComponent* obbA = static_cast<HEIN::OBBColliderComponent*>(colA);
        HEIN::OBBColliderComponent* obbB = static_cast<HEIN::OBBColliderComponent*>(colB);
        return HEIN::CollisionMath::CheckOBBvsOBB(obbA, obbB);
    }
    else if (shapeA == HEIN::ColliderShape::Capsule && shapeB == HEIN::ColliderShape::Mesh)
    {
        HEIN::CapsuleColliderComponent* capsuleA = static_cast<HEIN::CapsuleColliderComponent*>(colA);
        HEIN::MeshColliderComponent* meshB = static_cast<HEIN::MeshColliderComponent*>(colB);

        return HEIN::CollisionMath::CheckCapsuleVsMesh(capsuleA, meshB);
    }
    else if (shapeA == HEIN::ColliderShape::Mesh && shapeB == HEIN::ColliderShape::Capsule)
    {
        HEIN::CapsuleColliderComponent* capsuleB = static_cast<HEIN::CapsuleColliderComponent*>(colB);
        HEIN::MeshColliderComponent* meshA = static_cast<HEIN::MeshColliderComponent*>(colA);

        resultManifold = HEIN::CollisionMath::CheckCapsuleVsMesh(capsuleB, meshA);
        resultManifold.normal = resultManifold.normal * -1.0f;
        return resultManifold;
    }
    else if (shapeA == HEIN::ColliderShape::Capsule && shapeB == HEIN::ColliderShape::Terrain)
    {
        HEIN::CapsuleColliderComponent* capsuleA = static_cast<HEIN::CapsuleColliderComponent*>(colA);
        HEIN::TerrainColliderComponent* terrainB = static_cast<HEIN::TerrainColliderComponent*>(colB);
        return HEIN::CollisionMath::CheckCapsuleVsTerrain(capsuleA, terrainB);
    }
    else if (shapeA == HEIN::ColliderShape::Terrain && shapeB == HEIN::ColliderShape::Capsule)
    {
        HEIN::CapsuleColliderComponent* capsuleB = static_cast<HEIN::CapsuleColliderComponent*>(colB);
        HEIN::TerrainColliderComponent* terrainA = static_cast<HEIN::TerrainColliderComponent*>(colA);
        resultManifold = HEIN::CollisionMath::CheckCapsuleVsTerrain(capsuleB, terrainA);
        resultManifold.normal = resultManifold.normal * -1.0f;
        return resultManifold;
    }

    return resultManifold;

}




} // namespace HEIN
