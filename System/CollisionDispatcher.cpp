#include "pch.h"
#include "CollisionDispatcher.h"
#include "CollisionMath.h"
#include "Components/ColliderComponent/ColliderComponent.h"

namespace HEIN
{
static CollisionManifold InvertNormal(CollisionManifold manifold)
{
    manifold.normal = manifold.normal * -1.0f;
    return manifold;
}

CollisionManifold CollisionDispatcher::CheckCollision(const CollisionShapeView& shapeA, const CollisionShapeView& shapeB)
{
    const ColliderShape typeA = shapeA.shape;
    const ColliderShape typeB = shapeB.shape;

    if (typeA == ColliderShape::Capsule && typeB == ColliderShape::AABB)
    {
        return CollisionMath::CheckCapsuleVsAABB(shapeA.capsule, shapeB.aabb);
    }
    if (typeA == ColliderShape::AABB && typeB == ColliderShape::Capsule)
    {
        return InvertNormal(CollisionMath::CheckCapsuleVsAABB(shapeB.capsule, shapeA.aabb));
    }
    if (typeA == ColliderShape::Capsule && typeB == ColliderShape::OBB)
    {
        return CollisionMath::CheckCapsuleVsOBB(shapeA.capsule, shapeB.obb);
    }
    if (typeA == ColliderShape::OBB && typeB == ColliderShape::Capsule)
    {
        return InvertNormal(CollisionMath::CheckCapsuleVsOBB(shapeB.capsule, shapeA.obb));
    }
    if (typeA == ColliderShape::Capsule && typeB == ColliderShape::Capsule)
    {
        return CollisionMath::CheckCapsuleVsCapsule(shapeA.capsule, shapeB.capsule);
    }
    if (typeA == ColliderShape::Sphere && typeB == ColliderShape::Sphere)
    {
        return CollisionMath::CheckSphereVsSphere(shapeA.sphere, shapeB.sphere);
    }
    if (typeA == ColliderShape::Sphere && typeB == ColliderShape::Capsule)
    {
        return CollisionMath::CheckSphereVsCapsule(shapeA.sphere, shapeB.capsule);
    }
    if (typeA == ColliderShape::Capsule && typeB == ColliderShape::Sphere)
    {
        return InvertNormal(CollisionMath::CheckSphereVsCapsule(shapeB.sphere, shapeA.capsule));
    }
    if (typeA == ColliderShape::Sphere && typeB == ColliderShape::OBB)
    {
        return CollisionMath::CheckSphereVsOBB(shapeA.sphere, shapeB.obb);
    }
    if (typeA == ColliderShape::OBB && typeB == ColliderShape::Sphere)
    {
        return InvertNormal(CollisionMath::CheckSphereVsOBB(shapeB.sphere, shapeA.obb));
    }
    if (typeA == ColliderShape::Sphere && typeB == ColliderShape::AABB)
    {
        return CollisionMath::CheckSphereVsAABB(shapeA.sphere, shapeB.aabb);
    }
    if (typeA == ColliderShape::AABB && typeB == ColliderShape::Sphere)
    {
        return InvertNormal(CollisionMath::CheckSphereVsAABB(shapeB.sphere, shapeA.aabb));
    }
    if (typeA == ColliderShape::OBB && typeB == ColliderShape::OBB)
    {
        return CollisionMath::CheckOBBvsOBB(shapeA.obb, shapeB.obb);
    }
    if (typeA == ColliderShape::Capsule && typeB == ColliderShape::Mesh)
    {
        return CollisionMath::CheckCapsuleVsMesh(shapeA.capsule, shapeB.meshCollider);
    }
    if (typeA == ColliderShape::Mesh && typeB == ColliderShape::Capsule)
    {
        return InvertNormal(CollisionMath::CheckCapsuleVsMesh(shapeB.capsule, shapeA.meshCollider));
    }
    if (typeA == ColliderShape::Capsule && typeB == ColliderShape::Terrain)
    {
        return CollisionMath::CheckCapsuleVsTerrain(shapeA.capsule, shapeB.terrainCollider);
    }
    if (typeA == ColliderShape::Terrain && typeB == ColliderShape::Capsule)
    {
        return InvertNormal(CollisionMath::CheckCapsuleVsTerrain(shapeB.capsule, shapeA.terrainCollider));
    }

    return CollisionManifold{};
}

HEIN::CollisionManifold HEIN::CollisionDispatcher::CheckCollision(HEIN::ColliderComponent* colA, HEIN::ColliderComponent* colB)
{
    if (colA == nullptr || colB == nullptr) return CollisionManifold{};
    CollisionShapeView viewA;
    CollisionShapeView viewB;
    colA->FillCollisionShapeView(viewA);
    colB->FillCollisionShapeView(viewB);
    return CheckCollision(viewA, viewB);
}
} // namespace HEIN
