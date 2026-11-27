#include "pch.h"
#include "CollisionMath.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/CapsuleColliderComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/ColliderComponent/MeshColliderComponent.h"
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "Components/ColliderComponent/TerrainColliderComponent.h"


namespace HEIN
{
CollisionManifold CollisionMath::CheckCapsuleVsOBB(const CapsulePrimitive& capsule, const OBBPrimitive& obb)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    const DirectX::SimpleMath::Vector3 SegTop = capsule.top;
    const DirectX::SimpleMath::Vector3 SegBottom = capsule.bottom;
    const DirectX::BoundingOrientedBox& worldBox = obb.box;
    const DirectX::SimpleMath::Vector3 extents = worldBox.Extents;
    const DirectX::SimpleMath::Quaternion boxRotation(worldBox.Orientation);

    // Move the capsule segment into the OBB's local space so the box becomes an axis-aligned box centered at zero
    const DirectX::SimpleMath::Matrix cleanTransform =
        DirectX::SimpleMath::Matrix::CreateFromQuaternion(boxRotation) * DirectX::SimpleMath::Matrix::CreateTranslation(worldBox.Center);
    const DirectX::SimpleMath::Matrix inverseTransform = cleanTransform.Invert();

    const DirectX::SimpleMath::Vector3 localSegTop = DirectX::SimpleMath::Vector3::Transform(SegTop, inverseTransform);
    const DirectX::SimpleMath::Vector3 localSegBottom = DirectX::SimpleMath::Vector3::Transform(SegBottom, inverseTransform);

    const DirectX::SimpleMath::Vector3 d = localSegTop - localSegBottom;
    const float len = d.Length();

    auto clampToAABB =
        [&extents](const DirectX::SimpleMath::Vector3& p) -> DirectX::SimpleMath::Vector3
        {
            return DirectX::SimpleMath::Vector3(
                std::fmax(-extents.x, std::min(p.x, extents.x)),
                std::fmax(-extents.y, std::min(p.y, extents.y)),
                std::fmax(-extents.z, std::min(p.z, extents.z))
            );
        };

    DirectX::SimpleMath::Vector3 localClosestOnSeg = (localSegTop + localSegBottom) * 0.5f;
    DirectX::SimpleMath::Vector3 localClosestOnObb = clampToAABB(localClosestOnSeg);

    for (int i = 0; i < 3; ++i)
    {
        const DirectX::SimpleMath::Vector3 toObb = localClosestOnObb - localSegBottom;
        float t = (len > 0.0001f) ? toObb.Dot(d) / (len * len) : 0.5f;
        t = std::fmax(0.0f, std::fmin(1.0f, t));
        localClosestOnSeg = localSegBottom + d * t;
        localClosestOnObb = clampToAABB(localClosestOnSeg);
    }

    const DirectX::SimpleMath::Vector3 localDiff = localClosestOnSeg - localClosestOnObb;
    const float distanceSq = localDiff.LengthSquared();

    if (distanceSq > 0.000001f)
    {
        const float distance = std::sqrt(distanceSq);
        if (distance < capsule.radius)
        {
            manifold.isColliding = true;
            manifold.penetrationDepth = capsule.radius - distance;
            const DirectX::SimpleMath::Vector3 localNormal = localDiff / distance;
            manifold.normal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, cleanTransform);
            manifold.contactPoint = DirectX::SimpleMath::Vector3::Transform(localClosestOnObb, cleanTransform);
        }
    }
    else
    {
        const float distPosX = extents.x - localClosestOnSeg.x;
        const float distNegX = localClosestOnSeg.x - (-extents.x);
        const float distPosY = extents.y - localClosestOnSeg.y;
        const float distNegY = localClosestOnSeg.y - (-extents.y);
        const float distPosZ = extents.z - localClosestOnSeg.z;
        const float distNegZ = localClosestOnSeg.z - (-extents.z);

        float minDist = distPosX;
        DirectX::SimpleMath::Vector3 localNormal(1.0f, 0.0f, 0.0f);

        if (distNegX < minDist) { minDist = distNegX; localNormal = DirectX::SimpleMath::Vector3(-1.0f, 0.0f, 0.0f); }
        if (distPosY < minDist) { minDist = distPosY; localNormal = DirectX::SimpleMath::Vector3(0.0f, 1.0f, 0.0f); }
        if (distNegY < minDist) { minDist = distNegY; localNormal = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f); }
        if (distPosZ < minDist) { minDist = distPosZ; localNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f); }
        if (distNegZ < minDist) { minDist = distNegZ; localNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -1.0f); }

        manifold.isColliding = true;
        manifold.normal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, cleanTransform);
        manifold.penetrationDepth = (minDist > 0.0f ? minDist : 0.0f) + capsule.radius;
        manifold.contactPoint = DirectX::SimpleMath::Vector3::Transform(localClosestOnSeg, cleanTransform);
    }

    return manifold;
}

CollisionManifold CollisionMath::CheckOBBvsOBB(const OBBPrimitive& obbA, const OBBPrimitive& obbB)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    const DirectX::BoundingOrientedBox& boxA = obbA.box;
    const DirectX::BoundingOrientedBox& boxB = obbB.box;

    const DirectX::SimpleMath::Vector3 centerA(boxA.Center);
    const DirectX::SimpleMath::Vector3 centerB(boxB.Center);
    const DirectX::SimpleMath::Quaternion orientA(boxA.Orientation);
    const DirectX::SimpleMath::Quaternion orientB(boxB.Orientation);
    const float extA[3] = { boxA.Extents.x, boxA.Extents.y, boxA.Extents.z };
    const float extB[3] = { boxB.Extents.x, boxB.Extents.y, boxB.Extents.z };

    const DirectX::SimpleMath::Matrix rotA = DirectX::SimpleMath::Matrix::CreateFromQuaternion(orientA);
    const DirectX::SimpleMath::Matrix rotB = DirectX::SimpleMath::Matrix::CreateFromQuaternion(orientB);

    const DirectX::SimpleMath::Vector3 axesA[3] = { rotA.Right(), rotA.Up(), rotA.Backward() };
    const DirectX::SimpleMath::Vector3 axesB[3] = { rotB.Right(), rotB.Up(), rotB.Backward() };

    const DirectX::SimpleMath::Vector3 deltaBToA = centerA - centerB;

    float minPenetration = FLT_MAX;
    DirectX::SimpleMath::Vector3 bestAxis = DirectX::SimpleMath::Vector3::UnitY;

    auto testAxis = [&](DirectX::SimpleMath::Vector3 axis) -> bool
    {
        const float lenSq = axis.LengthSquared();
        if (lenSq <= 1e-6f) return true;
        axis /= std::sqrt(lenSq);

        const float rA =
            extA[0] * std::abs(axis.Dot(axesA[0])) +
            extA[1] * std::abs(axis.Dot(axesA[1])) +
            extA[2] * std::abs(axis.Dot(axesA[2]));
        const float rB =
            extB[0] * std::abs(axis.Dot(axesB[0])) +
            extB[1] * std::abs(axis.Dot(axesB[1])) +
            extB[2] * std::abs(axis.Dot(axesB[2]));

        const float centerDist = std::abs(deltaBToA.Dot(axis));
        const float overlap = (rA + rB) - centerDist;
        if (overlap <= 0.0f) return false;

        if (overlap < minPenetration)
        {
            minPenetration = overlap;
            bestAxis = axis;
        }
        return true;
    };

    for (int i = 0; i < 3; ++i)
    {
        if (!testAxis(axesA[i])) return manifold;
    }
    for (int j = 0; j < 3; ++j)
    {
        if (!testAxis(axesB[j])) return manifold;
    }
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
        {
            if (!testAxis(axesA[i].Cross(axesB[j]))) return manifold;
        }
    }

    if (deltaBToA.Dot(bestAxis) < 0.0f)
    {
        bestAxis = -bestAxis;
    }

    auto supportPoint = [](
        const DirectX::SimpleMath::Vector3& center,
        const DirectX::SimpleMath::Vector3 axes[3],
        const float ext[3],
        const DirectX::SimpleMath::Vector3& dir) -> DirectX::SimpleMath::Vector3
    {
        DirectX::SimpleMath::Vector3 pt = center;
        for (int k = 0; k < 3; ++k)
        {
            pt += axes[k] * (dir.Dot(axes[k]) >= 0.0f ? ext[k] : -ext[k]);
        }
        return pt;
    };

    const DirectX::SimpleMath::Vector3 supportA = supportPoint(centerA, axesA, extA, -bestAxis);
    const DirectX::SimpleMath::Vector3 supportB = supportPoint(centerB, axesB, extB, bestAxis);

    manifold.isColliding = true;
    manifold.penetrationDepth = minPenetration;
    manifold.normal = bestAxis;
    manifold.contactPoint = (supportA + supportB) * 0.5f;
    return manifold;
}

CollisionManifold CollisionMath::CheckCapsuleVsAABB(const CapsulePrimitive& capsule, const AABBPrimitive& aabb)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    const DirectX::BoundingBox& worldBox = aabb.box;
    const DirectX::SimpleMath::Vector3 aabbPos = worldBox.Center;
    const DirectX::SimpleMath::Vector3 extents = worldBox.Extents;
    const DirectX::SimpleMath::Vector3 SegTop = capsule.top;
    const DirectX::SimpleMath::Vector3 SegBottom = capsule.bottom;
    const DirectX::SimpleMath::Vector3 d = SegTop - SegBottom;
    const float len = d.Length();

    auto clampToAABB =
        [&aabbPos, &extents](const DirectX::SimpleMath::Vector3& p) -> DirectX::SimpleMath::Vector3
        {
            return DirectX::SimpleMath::Vector3(
                std::fmax(aabbPos.x - extents.x, std::min(p.x, aabbPos.x + extents.x)),
                std::fmax(aabbPos.y - extents.y, std::min(p.y, aabbPos.y + extents.y)),
                std::fmax(aabbPos.z - extents.z, std::min(p.z, aabbPos.z + extents.z))
            );
        };

    DirectX::SimpleMath::Vector3 closestOnSeg = (SegTop + SegBottom) * 0.5f;
    DirectX::SimpleMath::Vector3 closestOnAABB = clampToAABB(closestOnSeg);

    for (int i = 0; i < 3; ++i)
    {
        const DirectX::SimpleMath::Vector3 toAABB = closestOnAABB - SegBottom;
        float t = (len > 0.0001f) ? toAABB.Dot(d) / (len * len) : 0.5f;
        t = std::fmax(0.0f, std::fmin(1.0f, t));
        closestOnSeg = SegBottom + d * t;
        closestOnAABB = clampToAABB(closestOnSeg);
    }

    const DirectX::SimpleMath::Vector3 diff = closestOnSeg - closestOnAABB;
    const float distanceSq = diff.LengthSquared();

    if (distanceSq > 0.000001f)
    {
        const float distance = std::sqrt(distanceSq);
        if (distance < capsule.radius)
        {
            manifold.isColliding = true;
            manifold.penetrationDepth = capsule.radius - distance;
            manifold.normal = diff / distance;
            manifold.contactPoint = closestOnAABB;
        }
    }
    else
    {
        const float distPosX = (aabbPos.x + extents.x) - closestOnSeg.x;
        const float distNegX = closestOnSeg.x - (aabbPos.x - extents.x);
        const float distPosY = (aabbPos.y + extents.y) - closestOnSeg.y;
        const float distNegY = closestOnSeg.y - (aabbPos.y - extents.y);
        const float distPosZ = (aabbPos.z + extents.z) - closestOnSeg.z;
        const float distNegZ = closestOnSeg.z - (aabbPos.z - extents.z);

        float minDist = distPosX;
        DirectX::SimpleMath::Vector3 pushNormal(1.0f, 0.0f, 0.0f);

        if (distNegX < minDist) { minDist = distNegX; pushNormal = DirectX::SimpleMath::Vector3(-1.0f, 0.0f, 0.0f); }
        if (distPosY < minDist) { minDist = distPosY; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 1.0f, 0.0f); }
        if (distNegY < minDist) { minDist = distNegY; pushNormal = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f); }
        if (distPosZ < minDist) { minDist = distPosZ; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f); }
        if (distNegZ < minDist) { minDist = distNegZ; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -1.0f); }

        manifold.isColliding = true;
        manifold.normal = pushNormal;
        manifold.penetrationDepth = (minDist > 0.0f ? minDist : 0.0f) + capsule.radius;
        manifold.contactPoint = closestOnSeg;
    }

    return manifold;
}

CollisionManifold CollisionMath::CheckCapsuleVsCapsule(const CapsulePrimitive& capsuleA, const CapsulePrimitive& capsuleB)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    const DirectX::SimpleMath::Vector3& p1 = capsuleA.bottom;
    const DirectX::SimpleMath::Vector3& q1 = capsuleA.top;
    const DirectX::SimpleMath::Vector3& p2 = capsuleB.bottom;
    const DirectX::SimpleMath::Vector3& q2 = capsuleB.top;

    const DirectX::SimpleMath::Vector3 d1 = q1 - p1;
    const DirectX::SimpleMath::Vector3 d2 = q2 - p2;
    const DirectX::SimpleMath::Vector3 r = p1 - p2;

    const float a = d1.Dot(d1);
    const float e = d2.Dot(d2);
    const float f = d2.Dot(r);

    float s = 0.0f;
    float t = 0.0f;

    const float EPSILON = 0.0001f;
    if (a <= EPSILON && e <= EPSILON)
    {
        s = 0.0f;
        t = 0.0f;
    }
    else if (a <= EPSILON)
    {
        s = 0.0f;
        t = std::fmax(0.0f, std::fmin(1.0f, f / e));
    }
    else
    {
        const float c = d1.Dot(r);
        if (e <= EPSILON)
        {
            t = 0.0f;
            s = std::fmax(0.0f, std::fmin(1.0f, -c / a));
        }
        else
        {
            const float b = d1.Dot(d2);
            const float denom = a * e - b * b;

            if (denom != 0.0f)
            {
                s = std::fmax(0.0f, std::fmin(1.0f, (b * f - c * e) / denom));
            }
            else
            {
                s = 0.0f;
            }

            t = (b * s + f) / e;
            if (t < 0.0f)
            {
                t = 0.0f;
                s = std::fmax(0.0f, std::fmin(1.0f, -c / a));
            }
            else if (t > 1.0f)
            {
                t = 1.0f;
                s = std::fmax(0.0f, std::fmin(1.0f, (b - c) / a));
            }
        }
    }

    const DirectX::SimpleMath::Vector3 closestPointA = p1 + d1 * s;
    const DirectX::SimpleMath::Vector3 closestPointB = p2 + d2 * t;
    const DirectX::SimpleMath::Vector3 diff = closestPointA - closestPointB;
    const float distanceSq = diff.LengthSquared();
    const float radiusSum = capsuleA.radius + capsuleB.radius;

    if (distanceSq <= (radiusSum * radiusSum))
    {
        manifold.isColliding = true;
        const float distance = std::sqrt(distanceSq);
        manifold.penetrationDepth = radiusSum - distance;
        manifold.normal = (distance > EPSILON) ? (diff / distance) : DirectX::SimpleMath::Vector3::Up;
        manifold.contactPoint = closestPointB + (manifold.normal * capsuleB.radius);
    }

    return manifold;
}

CollisionManifold CollisionMath::CheckSphereVsSphere(const SpherePrimitive& sphereA, const SpherePrimitive& sphereB)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    const DirectX::SimpleMath::Vector3 diff = sphereA.center - sphereB.center;
    const float distSq = diff.LengthSquared();
    const float radiusSum = sphereA.radius + sphereB.radius;
    if (distSq > (radiusSum * radiusSum)) return manifold;

    const float dist = std::sqrt(distSq);
    manifold.isColliding = true;
    manifold.penetrationDepth = radiusSum - dist;
    manifold.normal = (dist > 0.0001f) ? (diff / dist) : DirectX::SimpleMath::Vector3::Up;
    manifold.contactPoint = sphereB.center + (manifold.normal * sphereB.radius);
    return manifold;
}

CollisionManifold CollisionMath::CheckSphereVsCapsule(const SpherePrimitive& sphere, const CapsulePrimitive& capsule)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    // Project the sphere center onto the capsule line segment and clamp to endpoints
    const DirectX::SimpleMath::Vector3 seg = capsule.top - capsule.bottom;
    const float segLenSq = seg.LengthSquared();
    float t = 0.0f;
    if (segLenSq > 0.0001f)
    {
        t = std::fmax(0.0f, std::fmin(1.0f, (sphere.center - capsule.bottom).Dot(seg) / segLenSq));
    }
    const DirectX::SimpleMath::Vector3 closestOnCapsule = capsule.bottom + (seg * t);

    const DirectX::SimpleMath::Vector3 diff = sphere.center - closestOnCapsule;
    const float distSq = diff.LengthSquared();
    const float radiusSum = sphere.radius + capsule.radius;
    if (distSq > (radiusSum * radiusSum)) return manifold;

    const float dist = std::sqrt(distSq);
    manifold.isColliding = true;
    manifold.penetrationDepth = radiusSum - dist;
    manifold.normal = (dist > 0.0001f) ? (diff / dist) : DirectX::SimpleMath::Vector3::Up;
    manifold.contactPoint = closestOnCapsule + (manifold.normal * capsule.radius);
    return manifold;
}

CollisionManifold CollisionMath::CheckSphereVsOBB(const SpherePrimitive& sphere, const OBBPrimitive& obb)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    const DirectX::BoundingOrientedBox& worldBox = obb.box;
    const DirectX::SimpleMath::Vector3 extents = worldBox.Extents;
    const DirectX::SimpleMath::Quaternion boxRotation(worldBox.Orientation);
    const DirectX::SimpleMath::Matrix cleanTransform =
        DirectX::SimpleMath::Matrix::CreateFromQuaternion(boxRotation) * DirectX::SimpleMath::Matrix::CreateTranslation(worldBox.Center);
    const DirectX::SimpleMath::Matrix inverseTransform = cleanTransform.Invert();

    // Transform the sphere center into OBB local space and clamp to box bounds
    const DirectX::SimpleMath::Vector3 localCenter = DirectX::SimpleMath::Vector3::Transform(sphere.center, inverseTransform);
    const DirectX::SimpleMath::Vector3 localClosest(
        std::fmax(-extents.x, std::min(localCenter.x, extents.x)),
        std::fmax(-extents.y, std::min(localCenter.y, extents.y)),
        std::fmax(-extents.z, std::min(localCenter.z, extents.z))
    );

    const DirectX::SimpleMath::Vector3 localDiff = localCenter - localClosest;
    const float distSq = localDiff.LengthSquared();
    if (distSq > 0.000001f)
    {
        const float dist = std::sqrt(distSq);
        if (dist <= sphere.radius)
        {
            manifold.isColliding = true;
            manifold.penetrationDepth = sphere.radius - dist;
            const DirectX::SimpleMath::Vector3 localNormal = localDiff / dist;
            manifold.normal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, cleanTransform);
            manifold.contactPoint = DirectX::SimpleMath::Vector3::Transform(localClosest, cleanTransform);
        }
    }
    else
    {
        const float distPosX = extents.x - localCenter.x;
        const float distNegX = localCenter.x - (-extents.x);
        const float distPosY = extents.y - localCenter.y;
        const float distNegY = localCenter.y - (-extents.y);
        const float distPosZ = extents.z - localCenter.z;
        const float distNegZ = localCenter.z - (-extents.z);

        float minDist = distPosX;
        DirectX::SimpleMath::Vector3 localNormal(1.0f, 0.0f, 0.0f);

        if (distNegX < minDist) { minDist = distNegX; localNormal = DirectX::SimpleMath::Vector3(-1.0f, 0.0f, 0.0f); }
        if (distPosY < minDist) { minDist = distPosY; localNormal = DirectX::SimpleMath::Vector3(0.0f, 1.0f, 0.0f); }
        if (distNegY < minDist) { minDist = distNegY; localNormal = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f); }
        if (distPosZ < minDist) { minDist = distPosZ; localNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f); }
        if (distNegZ < minDist) { minDist = distNegZ; localNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -1.0f); }

        manifold.isColliding = true;
        manifold.normal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, cleanTransform);
        manifold.penetrationDepth = (minDist > 0.0f ? minDist : 0.0f) + sphere.radius;
        manifold.contactPoint = sphere.center;
    }

    return manifold;
}

CollisionManifold CollisionMath::CheckSphereVsAABB(const SpherePrimitive& sphere, const AABBPrimitive& aabb)
{
    CollisionManifold manifold;
    manifold.isColliding = false;

    const DirectX::SimpleMath::Vector3 boxCenter = aabb.box.Center;
    const DirectX::SimpleMath::Vector3 extents = aabb.box.Extents;
    const DirectX::SimpleMath::Vector3 closest(
        std::fmax(boxCenter.x - extents.x, std::min(sphere.center.x, boxCenter.x + extents.x)),
        std::fmax(boxCenter.y - extents.y, std::min(sphere.center.y, boxCenter.y + extents.y)),
        std::fmax(boxCenter.z - extents.z, std::min(sphere.center.z, boxCenter.z + extents.z))
    );

    const DirectX::SimpleMath::Vector3 diff = sphere.center - closest;
    const float distSq = diff.LengthSquared();
    if (distSq > 0.000001f)
    {
        const float dist = std::sqrt(distSq);
        if (dist <= sphere.radius)
        {
            manifold.isColliding = true;
            manifold.penetrationDepth = sphere.radius - dist;
            manifold.normal = diff / dist;
            manifold.contactPoint = closest;
        }
    }
    else
    {
        const float distPosX = (boxCenter.x + extents.x) - sphere.center.x;
        const float distNegX = sphere.center.x - (boxCenter.x - extents.x);
        const float distPosY = (boxCenter.y + extents.y) - sphere.center.y;
        const float distNegY = sphere.center.y - (boxCenter.y - extents.y);
        const float distPosZ = (boxCenter.z + extents.z) - sphere.center.z;
        const float distNegZ = sphere.center.z - (boxCenter.z - extents.z);

        float minDist = distPosX;
        DirectX::SimpleMath::Vector3 pushNormal(1.0f, 0.0f, 0.0f);

        if (distNegX < minDist) { minDist = distNegX; pushNormal = DirectX::SimpleMath::Vector3(-1.0f, 0.0f, 0.0f); }
        if (distPosY < minDist) { minDist = distPosY; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 1.0f, 0.0f); }
        if (distNegY < minDist) { minDist = distNegY; pushNormal = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f); }
        if (distPosZ < minDist) { minDist = distPosZ; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f); }
        if (distNegZ < minDist) { minDist = distNegZ; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -1.0f); }

        manifold.isColliding = true;
        manifold.normal = pushNormal;
        manifold.penetrationDepth = (minDist > 0.0f ? minDist : 0.0f) + sphere.radius;
        manifold.contactPoint = sphere.center;
    }

    return manifold;
}

CollisionManifold CollisionMath::CheckCapsuleVsMesh(const CapsulePrimitive& capsule, MeshColliderComponent* mesh)
{
    CollisionManifold manifold;
    manifold.isColliding = false;
    if (!mesh) return manifold;

    const DirectX::SimpleMath::Vector3 top = capsule.top;
    const DirectX::SimpleMath::Vector3 bottom = capsule.bottom;
    const float radius = capsule.radius;
    const float capsuleHeight = DirectX::SimpleMath::Vector3::Distance(top, bottom) + (radius * 2.0f);

    const float ringOffset = radius * 0.7f;
    const DirectX::SimpleMath::Vector3 rayOrigins[5] = {
        top,
        top + DirectX::SimpleMath::Vector3(ringOffset, 0.0f, 0.0f),
        top + DirectX::SimpleMath::Vector3(-ringOffset, 0.0f, 0.0f),
        top + DirectX::SimpleMath::Vector3(0.0f, 0.0f, ringOffset),
        top + DirectX::SimpleMath::Vector3(0.0f, 0.0f, -ringOffset)
    };

    const DirectX::SimpleMath::Vector3 rayDir(0.0f, -1.0f, 0.0f);
    const float maxCheckDistance = capsuleHeight + 0.5f;

    int validHits = 0;
    DirectX::SimpleMath::Vector3 accumulatedNormal = DirectX::SimpleMath::Vector3::Zero;
    float highestHitY = -FLT_MAX;

    const std::vector<Triangle>& triangles = mesh->GetWorldTriangles();
    if (triangles.empty()) return manifold;

    DirectX::BoundingBox queryBox;
    const DirectX::SimpleMath::Vector3 capMin(
        std::min(top.x, bottom.x) - radius,
        top.y - maxCheckDistance,
        std::min(top.z, bottom.z) - radius
    );
    const DirectX::SimpleMath::Vector3 capMax(
        std::max(top.x, bottom.x) + radius,
        std::max(top.y, bottom.y) + radius,
        std::max(top.z, bottom.z) + radius
    );
    DirectX::BoundingBox::CreateFromPoints(queryBox, capMin, capMax);
    if (!queryBox.Intersects(mesh->GetWorldAABB())) return manifold;

    for (int i = 0; i < 5; ++i)
    {
        float closestHitDistance = FLT_MAX;
        DirectX::SimpleMath::Vector3 bestNormal;
        bool hitSomethingForThisRay = false;

        for (const Triangle& tri : triangles)
        {
            float hitDistance = 0.0f;
            DirectX::SimpleMath::Vector3 hitNormal;
            if (IntersectRayTriangle(rayOrigins[i], rayDir, tri, hitDistance, hitNormal))
            {
                if (hitDistance <= maxCheckDistance && hitDistance < closestHitDistance)
                {
                    closestHitDistance = hitDistance;
                    bestNormal = hitNormal;
                    hitSomethingForThisRay = true;
                }
            }
        }

        if (hitSomethingForThisRay)
        {
            validHits++;
            accumulatedNormal += bestNormal;
            const float hitY = rayOrigins[i].y - closestHitDistance;
            if (hitY > highestHitY)
            {
                highestHitY = hitY;
            }
        }
    }

    if (validHits > 0)
    {
        accumulatedNormal /= static_cast<float>(validHits);
        accumulatedNormal.Normalize();
        const float playerFeetY = bottom.y - radius;
        if (playerFeetY < highestHitY + 0.01f)
        {
            manifold.isColliding = true;
            manifold.normal = accumulatedNormal;
            manifold.penetrationDepth = highestHitY - playerFeetY;
        }
    }

    return manifold;
}

CollisionManifold CollisionMath::CheckCapsuleVsTerrain(const CapsulePrimitive& capsule, TerrainColliderComponent* terrain)
{
    CollisionManifold manifold;
    manifold.isColliding = false;
    if (!terrain) return manifold;

    const DirectX::SimpleMath::Vector3 bottom = capsule.bottom;
    const float radius = capsule.radius;
    const float playerFeetY = bottom.y - radius;

    float terrainHeight = 0.0f;
    DirectX::SimpleMath::Vector3 terrainNormal;
    if (terrain->GetHeightAtPosition(bottom.x, bottom.z, terrainHeight, terrainNormal))
    {
        if (playerFeetY < terrainHeight + 0.01f)
        {
            manifold.isColliding = true;
            manifold.normal = terrainNormal;
            manifold.penetrationDepth = terrainHeight - playerFeetY;
            manifold.contactPoint = DirectX::SimpleMath::Vector3(bottom.x, terrainHeight, bottom.z);
        }
    }

    return manifold;
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsOBB(HEIN::CapsuleColliderComponent* capsule, HEIN::OBBColliderComponent* obb)
{
    if (capsule == nullptr || obb == nullptr) return CollisionManifold{};
    CapsulePrimitive capPrim{ capsule->GetWorldTopCenter(), capsule->GetWorldBottomCenter(), capsule->GetRadius() };
    OBBPrimitive obbPrim{ obb->GetWorldOBB() };
    return CheckCapsuleVsOBB(capPrim, obbPrim);
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckOBBvsOBB(HEIN::OBBColliderComponent* obbA, HEIN::OBBColliderComponent* obbB)
{
    if (!obbA || !obbB) return CollisionManifold{};
    OBBPrimitive primA{ obbA->GetWorldOBB() };
    OBBPrimitive primB{ obbB->GetWorldOBB() };
    return CheckOBBvsOBB(primA, primB);
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsAABB(HEIN::CapsuleColliderComponent* capsule, HEIN::AABBColliderComponent* aabb)
{
    if (capsule == nullptr || aabb == nullptr) return CollisionManifold{};
    CapsulePrimitive capPrim{ capsule->GetWorldTopCenter(), capsule->GetWorldBottomCenter(), capsule->GetRadius() };
    AABBPrimitive aabbPrim{ aabb->GetWorldAABB() };
    return CheckCapsuleVsAABB(capPrim, aabbPrim);
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsCapsule(HEIN::CapsuleColliderComponent* capsuleA, HEIN::CapsuleColliderComponent* capsuleB)
{
    if (capsuleA == nullptr || capsuleB == nullptr) return CollisionManifold{};
    CapsulePrimitive primA{ capsuleA->GetWorldTopCenter(), capsuleA->GetWorldBottomCenter(), capsuleA->GetRadius() };
    CapsulePrimitive primB{ capsuleB->GetWorldTopCenter(), capsuleB->GetWorldBottomCenter(), capsuleB->GetRadius() };
    return CheckCapsuleVsCapsule(primA, primB);
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsMesh(HEIN::CapsuleColliderComponent* capsule, HEIN::MeshColliderComponent* mesh)
{
    if (!capsule || !mesh) return CollisionManifold{};
    CapsulePrimitive capPrim{ capsule->GetWorldTopCenter(), capsule->GetWorldBottomCenter(), capsule->GetRadius() };
    return CheckCapsuleVsMesh(capPrim, mesh);
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsTerrain(HEIN::CapsuleColliderComponent* capsule, HEIN::TerrainColliderComponent* terrain)
{
    if (!capsule || !terrain) return CollisionManifold{};
    CapsulePrimitive capPrim{ capsule->GetWorldTopCenter(), capsule->GetWorldBottomCenter(), capsule->GetRadius() };
    return CheckCapsuleVsTerrain(capPrim, terrain);
}

// ==================================================================================
// MÖLLER–TRUMBORE FAST RAY-TRIANGLE INTERSECTION ALGORITHM
// ==================================================================================
// Computes intersection point without precomputing the triangle's plane equation.
//
// Mathematical Formulation:
// A point P on the triangle is parameterized by barycentric coordinates (u, v):
//   T(u, v) = (1 - u - v)*V0 + u*V1 + v*V2 = V0 + u*E1 + v*E2
// A point on the ray is parameterized by distance t >= 0:
//   R(t) = O + t*D
//
// Equating R(t) = T(u, v) yields the linear system:
//   [-D, E1, E2] * [t, u, v]^T = O - V0
//
// Solved using Cramer's rule:
//   det = (D x E2) . E1 = h . E1
//   u = (s . h) / det
//   q = s x E1
//   v = (D . q) / det
//   t = (E2 . q) / det
//
// Valid intersection occurs when: det != 0, u in [0, 1], v in [0, 1], u + v <= 1, t > 0.
// ==================================================================================
bool HEIN::CollisionMath::IntersectRayTriangle(
    const DirectX::SimpleMath::Vector3& rayOrigin, 
    const DirectX::SimpleMath::Vector3& rayDir, 
    const Triangle& triangle, 
    float& outDistance, 
    DirectX::SimpleMath::Vector3& outNormal
)
{
    DirectX::SimpleMath::Vector3 edge1 = triangle.v1 - triangle.v0;
    DirectX::SimpleMath::Vector3 edge2 = triangle.v2 - triangle.v0;
    DirectX::SimpleMath::Vector3 h = rayDir.Cross(edge2);

    float a = edge1.Dot(h); // Matrix determinant: det = edge1 . (rayDir x edge2)
    if (a > -0.0001f && a < 0.0001f) return false; // Ray is parallel to triangle plane (det ~= 0)

    float f = 1.0f / a;
    DirectX::SimpleMath::Vector3 s = rayOrigin - triangle.v0;
    float u = f * s.Dot(h);
    if (u < 0.0f || u > 1.0f) return false; // Barycentric coordinate u outside [0, 1]

    DirectX::SimpleMath::Vector3 q = s.Cross(edge1);
    float v = f * rayDir.Dot(q); 
    if (v < 0.0f || u + v > 1.0f) return false; // Barycentric coordinate v outside [0, 1] or u + v > 1

    // Ray parameter distance along rayDir
    float t = f * edge2.Dot(q);
    if (t > 0.0001f)
    {
        outDistance = t;
        outNormal = edge1.Cross(edge2); // Geometric surface normal via cross product
        outNormal.Normalize();

        return true;
    }
    return false;
}

bool HEIN::CollisionMath::SweepSphereVSTriangle(
    const DirectX::SimpleMath::Vector3& rayOrigin, 
    const DirectX::SimpleMath::Vector3& rayDir, 
    float sphereRadius, 
    const Triangle& triangle,
    float& outDistance
)
{
    // Test the multiple part of the expended triangle
    // Start with maximum possible distance and shrink it everytime when a closer hit
    float closeHit = FLT_MAX;
    bool hasHit = false;
    float time = 0.0f;

    // Calculate the triangle Normal
    DirectX::SimpleMath::Vector3 edge1 = triangle.v1 - triangle.v0;
    DirectX::SimpleMath::Vector3 edge2 = triangle.v2 - triangle.v0;
    DirectX::SimpleMath::Vector3 normal = edge1.Cross(edge2);
    normal.Normalize();

    // Test the face
    // Shift the entire triangle outward along with its normal by the camera radius
    DirectX::SimpleMath::Vector3 offset = normal * sphereRadius;
    Triangle shiftedTriangle = { triangle.v0 + offset, triangle.v1 + offset, triangle.v2 + offset };

    DirectX::SimpleMath::Vector3 dummyNormal;
    if (IntersectRayTriangle(rayOrigin, rayDir, shiftedTriangle, time, dummyNormal))
    {
        closeHit = std::min(closeHit, time); // save the closet one yet
        hasHit = true;
    }

    // Test the edges(cylinder)
    // treat all the three edges as thick pipe with the camera radius

    // Edge 1 (vertex 0 to 1)
    if (RayCapsuleIntersect(rayOrigin, rayDir, triangle.v0, triangle.v1, sphereRadius, time))
    {
        closeHit = std::min(closeHit, time);
        hasHit = true;
    }

    // Edge2 (vertex 1 to 2)
    if (RayCapsuleIntersect(rayOrigin, rayDir, triangle.v1, triangle.v2, sphereRadius, time))
    {
        closeHit = std::min(closeHit, time);
        hasHit = true;
    }

    // Edge3 (vertex 2 to 0)
    if (RayCapsuleIntersect(rayOrigin, rayDir, triangle.v2, triangle.v0, sphereRadius, time))
    {
        closeHit = std::min(closeHit, time);
        hasHit = true;
    }

    // Test the vertices 

    // Corner 1 (vertex 0)
    if (RaySphereIntersect(rayOrigin, rayDir, triangle.v0, sphereRadius, time))
    {
        closeHit = std::min(closeHit, time);
        hasHit = true;
    }
    // Corner 2 (vertex 1)
    if (RaySphereIntersect(rayOrigin, rayDir, triangle.v1, sphereRadius, time))
    {
        closeHit = std::min(closeHit, time);
        hasHit = true;
    }
    // Corner 3 (vertex 2)
    if (RaySphereIntersect(rayOrigin, rayDir, triangle.v2, sphereRadius, time))
    {
        closeHit = std::min(closeHit, time);
        hasHit = true;
    }

    if (hasHit)
    {
        outDistance = closeHit;
    }

    return hasHit;
}

bool HEIN::CollisionMath::SweepSphereVsAABB(
    const DirectX::SimpleMath::Vector3& rayOrigin, 
    const DirectX::SimpleMath::Vector3& rayDir,
    float sphereRadius,
    const DirectX::BoundingBox& aabb,
    float& outHitDistance
)
{
    DirectX::BoundingBox expendedAABB = aabb;
    expendedAABB.Extents.x += sphereRadius;
    expendedAABB.Extents.y += sphereRadius;
    expendedAABB.Extents.z += sphereRadius;

    return expendedAABB.Intersects(rayOrigin, rayDir, outHitDistance);
}

bool HEIN::CollisionMath::SweepSphereVSOBB(
    const DirectX::SimpleMath::Vector3& rayOrigin, 
    const DirectX::SimpleMath::Vector3& rayDir,
    float sphereRadius, 
    const DirectX::BoundingOrientedBox& obb,
    float& outHitDistance
)
{
    DirectX::BoundingOrientedBox expendedOBB = obb;
    expendedOBB.Extents.x += sphereRadius;
    expendedOBB.Extents.y += sphereRadius;
    expendedOBB.Extents.z += sphereRadius;

    return expendedOBB.Intersects(rayOrigin, rayDir, outHitDistance);
}

bool HEIN::CollisionMath::RaySphereIntersect(
    const DirectX::SimpleMath::Vector3& rayOrigin,
    const DirectX::SimpleMath::Vector3& rayDir, 
    const DirectX::SimpleMath::Vector3& center,
    float radius, 
    float& time
)
{
    DirectX::SimpleMath::Vector3 oc = rayOrigin - center;
    // b(the Projection)
    // this calculates the distance along the ray from its starting point (rayOrigin) to the exact point on the ray that is closest to the center of the sphere
    float b = oc.Dot(rayDir);

    // c(inside out Test)
    // If c is positive, the camera is outside the sphere
    // If c is exactly 0, the camera is resting perfectly on the sphere's surface
    // If c is negative, the camera is inside the sphere
    float c = oc.Dot(oc) - radius * radius;

    // h (Discriminant)
    //  represented as △ or b^2 - 4ac;
    // If h < 0 (Negative): The ray completely missed the sphere
    // If h == 0 (Zero): The ray grazed the absolute edge of the sphere, touching it at exactly one point
    // If h > 0 (Positive): The ray pierced straight through the sphere, hitting it in two places (the entry hole and the exit hole)
    float h = b * b - c;

    if (h < 0.0f) return false;

    time = -b - sqrt(h); // Calculate the exact entry distance

    return time >= 0.0f;
}

bool HEIN::CollisionMath::RayCapsuleIntersect(
    const DirectX::SimpleMath::Vector3& rayOrigin,
    const DirectX::SimpleMath::Vector3& rayDir, 
    const DirectX::SimpleMath::Vector3& pointA,
    const DirectX::SimpleMath::Vector3& pointB,
    float radius,
    float& time
)
{
    // vector(B - A)
    DirectX::SimpleMath::Vector3 ba = pointB - pointA;

    // vector(A - rayOrigin)
    DirectX::SimpleMath::Vector3 oa = rayOrigin - pointA;

    float baba = ba.Dot(ba); // the squared length of the cylinder spine
    float bard = ba.Dot(rayDir); // how much ray point along the spine
    float baoa = ba.Dot(oa); // how far along the spine the ray origin is 
    float rdoa = rayDir.Dot(oa);
    float oaoa = oa.Dot(oa); // the squared distance form point a to origin point

    // Quadratic Equation Coefficients (ax^2 + bx + c = 0)
    // 'a', 'b', and 'c' are formulated specifically for an infinite cylinder
    float a = baba - bard * bard;
    float b = baba * rdoa - baoa * bard;
    float c = baba * oaoa - baba * baba - radius * radius * baba;

    // h (Discriminant)
    //  represented as △ or b^2 - 4ac;
    float h = b * b - a * c;
    if (h >= 0.0f)
    {
        float t_hit = (-b - sqrt(h)) / a;

        // y(Height Check)
        float y = baoa + t_hit * bard;

        if (y > 0.0f && y < baba)
        {
            time = t_hit;
            return time >= 0.0f;
        }
    }

    return false;
}




} // namespace HEIN
