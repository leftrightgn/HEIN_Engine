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
HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsOBB(HEIN::CapsuleColliderComponent* capsule, HEIN::OBBColliderComponent* obb)
{
    HEIN::CollisionManifold manifold;
    manifold.isColliding = false;

    if (capsule == nullptr || obb == nullptr) return manifold;
   
    // ==================================================================================
    // CAPSULE vs OBB NARROWPHASE COLLISION: ALTERNATING PROJECTION ALGORITHM
    // ==================================================================================
    // Determines the minimum Euclidean distance between a 3D line segment (capsule core)
    // and an Oriented Bounding Box (OBB).
    //
    // Pipeline:
    // - Space Reduction: Transform the capsule line segment into the OBB's local coordinate frame,
    //   simplifying the OBB to an origin-centered Axis-Aligned Box (AABB) with extents [-E, E].
    // - Alternating Projections: Converge to the global minimum distance pair between segment and AABB:
    //   * Clamp the current segment sample to the AABB boundary box.
    //   * Project the clamped box point back onto the segment line:
    //     t = clamp(((P_box - P_bottom) . d) / ||d||^2, 0.0, 1.0)
    //   * Iterate 3 times for numerical convergence.
    // - Penetration Evaluation: If minimum distance d < radius R, compute penetration depth delta = R - d.
    // ==================================================================================
    DirectX::SimpleMath::Vector3 SegTop = capsule->GetWorldTopCenter();
    DirectX::SimpleMath::Vector3 SegBottom = capsule->GetWorldBottomCenter();

    DirectX::BoundingOrientedBox worldBox = obb->GetWorldOBB();
    DirectX::SimpleMath::Vector3 extents = worldBox.Extents;

    DirectX::SimpleMath::Quaternion boxRotation(worldBox.Orientation);

    // Construct OBB local coordinate frame transform and compute its inverse
    DirectX::SimpleMath::Matrix cleanTransform =
        DirectX::SimpleMath::Matrix::CreateFromQuaternion(boxRotation) * DirectX::SimpleMath::Matrix::CreateTranslation(worldBox.Center);

    DirectX::SimpleMath::Matrix inverseTransform = cleanTransform.Invert();

    // Map capsule endpoints into OBB local frame
    DirectX::SimpleMath::Vector3 localSegTop = DirectX::SimpleMath::Vector3::Transform(SegTop, inverseTransform);
    DirectX::SimpleMath::Vector3 localSegBottom = DirectX::SimpleMath::Vector3::Transform(SegBottom, inverseTransform);

    DirectX::SimpleMath::Vector3 d = localSegTop - localSegBottom;
    float len = d.Length();

    // Projection lambda: clamps any 3D coordinate to the AABB boundary volume [-extents, extents]
    auto clampToAABB =
        [&extents](const DirectX::SimpleMath::Vector3& p) -> DirectX::SimpleMath::Vector3
        {
            return DirectX::SimpleMath::Vector3(
                std::fmax(-extents.x, std::min(p.x, extents.x)),
                std::fmax(-extents.y, std::min(p.y, extents.y)),
                std::fmax(-extents.z, std::min(p.z, extents.z))
            );
        };

    // Alternating projection iteration loop
    DirectX::SimpleMath::Vector3 localClosestOnSeg = (localSegTop + localSegBottom) * 0.5f;
    DirectX::SimpleMath::Vector3 localClosestOnObb = clampToAABB(localClosestOnSeg);

    for (int i = 0; i < 3; ++i)
    {
        DirectX::SimpleMath::Vector3 toObb = localClosestOnObb - localSegBottom;
        float t = (len > 0.0001f) ? toObb.Dot(d) / (len * len) : 0.5f;
        t = std::fmax(0.0f, std::fmin(1.0f, t));
        localClosestOnSeg = localSegBottom + d * t;

        localClosestOnObb = clampToAABB(localClosestOnSeg);
    }

    DirectX::SimpleMath::Vector3 localDiff = localClosestOnSeg - localClosestOnObb;
    float distanceSq = localDiff.LengthSquared();

    if (distanceSq > 0.000001f)
    {
        float distance = std::sqrt(distanceSq);
        if (distance < capsule->GetRadius())
        {
            manifold.isColliding = true;
            manifold.penetrationDepth = capsule->GetRadius() - distance;

            DirectX::SimpleMath::Vector3 localNormal = localDiff / distance;
            manifold.normal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, cleanTransform);
            manifold.contactPoint = DirectX::SimpleMath::Vector3::Transform(localClosestOnObb, cleanTransform);
        }
    }
    else
    {
        // Capsule segment is inside the OBB box.
        // Calculate distance to each of the 6 local faces and push out along the minimum penetration axis
        float distPosX = extents.x - localClosestOnSeg.x;
        float distNegX = localClosestOnSeg.x - (-extents.x);
        float distPosY = extents.y - localClosestOnSeg.y;
        float distNegY = localClosestOnSeg.y - (-extents.y);
        float distPosZ = extents.z - localClosestOnSeg.z;
        float distNegZ = localClosestOnSeg.z - (-extents.z);

        float minDist = distPosX;
        DirectX::SimpleMath::Vector3 localNormal(1.0f, 0.0f, 0.0f);

        if (distNegX < minDist) { minDist = distNegX; localNormal = DirectX::SimpleMath::Vector3(-1.0f, 0.0f, 0.0f); }
        if (distPosY < minDist) { minDist = distPosY; localNormal = DirectX::SimpleMath::Vector3(0.0f, 1.0f, 0.0f); }
        if (distNegY < minDist) { minDist = distNegY; localNormal = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f); }
        if (distPosZ < minDist) { minDist = distPosZ; localNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f); }
        if (distNegZ < minDist) { minDist = distNegZ; localNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -1.0f); }

        manifold.isColliding = true;
        manifold.normal = DirectX::SimpleMath::Vector3::TransformNormal(localNormal, cleanTransform);
        manifold.penetrationDepth = (minDist > 0.0f ? minDist : 0.0f) + capsule->GetRadius();
        manifold.contactPoint = DirectX::SimpleMath::Vector3::Transform(localClosestOnSeg, cleanTransform);
    }

    return manifold;
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckOBBvsOBB(HEIN::OBBColliderComponent* obbA, HEIN::OBBColliderComponent* obbB)
{
    HEIN::CollisionManifold manifold;
    manifold.isColliding = false;
    if (!obbA || !obbB) return manifold;

    const DirectX::BoundingOrientedBox boxA = obbA->GetWorldOBB();
    const DirectX::BoundingOrientedBox boxB = obbB->GetWorldOBB();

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
        if (lenSq <= 1e-6f) return true; // Near-parallel cross axis: cannot separate reliably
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

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsAABB(HEIN::CapsuleColliderComponent* capsule, HEIN::AABBColliderComponent* aabb)
{
    HEIN::CollisionManifold manifold;
    manifold.isColliding = false;   

    if (capsule == nullptr || aabb == nullptr) return manifold;

    // Use the actual synchronized world AABB
    DirectX::BoundingBox worldBox = aabb->GetWorldAABB();
    DirectX::SimpleMath::Vector3 aabbPos = worldBox.Center;
    DirectX::SimpleMath::Vector3 extents = worldBox.Extents;

    // Capsule segment
    DirectX::SimpleMath::Vector3 SegTop = capsule->GetWorldTopCenter();
    DirectX::SimpleMath::Vector3 SegBottom = capsule->GetWorldBottomCenter();
    DirectX::SimpleMath::Vector3 d = SegTop - SegBottom;
    float len = d.Length();
    
    // Clamp point to AABB
    auto clampToAABB =
        [&aabbPos, &extents](const DirectX::SimpleMath::Vector3& p) -> DirectX::SimpleMath::Vector3
        {
            return DirectX::SimpleMath::Vector3(
                std::fmax(aabbPos.x - extents.x, std::min(p.x, aabbPos.x + extents.x)),
                std::fmax(aabbPos.y - extents.y, std::min(p.y, aabbPos.y + extents.y)),
                std::fmax(aabbPos.z - extents.z, std::min(p.z, aabbPos.z + extents.z))
            );
        };

    // Find the closest point on the segment to the AABB
    DirectX::SimpleMath::Vector3 closestOnSeg = (SegTop + SegBottom) * 0.5f;
    DirectX::SimpleMath::Vector3 closestOnAABB = clampToAABB(closestOnSeg);
    
    // Perform a few iterations to find the closest points
    for (int i = 0; i < 3; ++i) {
        // Project closestOnAABB onto the segment
        DirectX::SimpleMath::Vector3 toAABB = closestOnAABB - SegBottom;
        float t = (len > 0.0001f) ? toAABB.Dot(d) / (len * len) : 0.5f;
        t = std::fmax(0.0f, std::fmin(1.0f, t));
        closestOnSeg = SegBottom + d * t;
        
        // Update closestOnAABB
        closestOnAABB = clampToAABB(closestOnSeg);
    }

    DirectX::SimpleMath::Vector3 diff = closestOnSeg - closestOnAABB;
    float distanceSq = diff.LengthSquared();

    if (distanceSq > 0.000001f)
    {
        float distance = std::sqrt(distanceSq);
        if (distance < capsule->GetRadius())
        {
            manifold.isColliding = true;
            manifold.penetrationDepth = capsule->GetRadius() - distance;
            manifold.normal = diff / distance; // Outward normal from AABB toward capsule
            manifold.contactPoint = closestOnAABB;
        }
    }
    else
    {
        // Closest segment point is inside the AABB box.
        // Calculate distance to all 6 faces and push out along the minimum penetration axis
        float distPosX = (aabbPos.x + extents.x) - closestOnSeg.x;
        float distNegX = closestOnSeg.x - (aabbPos.x - extents.x);
        float distPosY = (aabbPos.y + extents.y) - closestOnSeg.y;
        float distNegY = closestOnSeg.y - (aabbPos.y - extents.y);
        float distPosZ = (aabbPos.z + extents.z) - closestOnSeg.z;
        float distNegZ = closestOnSeg.z - (aabbPos.z - extents.z);

        float minDist = distPosX;
        DirectX::SimpleMath::Vector3 pushNormal(1.0f, 0.0f, 0.0f);

        if (distNegX < minDist) { minDist = distNegX; pushNormal = DirectX::SimpleMath::Vector3(-1.0f, 0.0f, 0.0f); }
        if (distPosY < minDist) { minDist = distPosY; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 1.0f, 0.0f); }
        if (distNegY < minDist) { minDist = distNegY; pushNormal = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f); }
        if (distPosZ < minDist) { minDist = distPosZ; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 1.0f); }
        if (distNegZ < minDist) { minDist = distNegZ; pushNormal = DirectX::SimpleMath::Vector3(0.0f, 0.0f, -1.0f); }

        manifold.isColliding = true;
        manifold.normal = pushNormal;
        manifold.penetrationDepth = (minDist > 0.0f ? minDist : 0.0f) + capsule->GetRadius();
        manifold.contactPoint = closestOnSeg;
    }

    return manifold;
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsCapsule(HEIN::CapsuleColliderComponent* capsuleA, HEIN::CapsuleColliderComponent* capsuleB)
{
    HEIN::CollisionManifold manifold;
    manifold.isColliding = false;

    if (capsuleA == nullptr || capsuleB == nullptr) return manifold;

    // Get the line Segement for the both Capusule
    DirectX::SimpleMath::Vector3 p1 = capsuleA->GetWorldBottomCenter();
    DirectX::SimpleMath::Vector3 q1 = capsuleA->GetWorldTopCenter();
    DirectX::SimpleMath::Vector3 p2 = capsuleB->GetWorldBottomCenter();
    DirectX::SimpleMath::Vector3 q2 = capsuleB->GetWorldTopCenter();

    // Calculate the segement direction Vector
    DirectX::SimpleMath::Vector3 d1 = q1 - p1; // Direction of segment A
    DirectX::SimpleMath::Vector3 d2 = q2 - p2; // Direction of segment B
    DirectX::SimpleMath::Vector3 r = p1 - p2;

    float a = d1.Dot(d1); // Squared length of segment A
    float e = d2.Dot(d2); // Squared length of segment B
    float f = d2.Dot(r);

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
        t = f / e;
        t = std::fmax(0.0f, std::fmin(1.0f, t));
    }
    else
    {
        float c = d1.Dot(r);
        if (e <= EPSILON)
        {
            t = 0.0f;
            s = std::fmax(0.0f, std::fmin(1.0f, -c / a));
        }
        else
        {
            // The general non-degenerate case
            float b = d1.Dot(d2);
            float denom = a * e - b * b; // Denominator to check for parallel lines

            // If segments are not parallel, compute closest point on L1 to L2 and clamp to segment 1.
            if (denom != 0.0f)
            {
                s = std::fmax(0.0f, std::fmin(1.0f, (b * f - c * e) / denom));
            }
            else
            {
                s = 0.0f; // Lines are parallel, pick an arbitrary point on segment 1
            }

            // Compute point on L2 closest to S1(s) using s, clamp to segment 2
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

    // Calculate the actual closest points in 3D space
    DirectX::SimpleMath::Vector3 closestPointA = p1 + d1 * s;
    DirectX::SimpleMath::Vector3 closestPointB = p2 + d2 * t;

    // Check the distance between the closest points
    DirectX::SimpleMath::Vector3 diff = closestPointA - closestPointB;
    float distanceSq = diff.LengthSquared();
    float radiusSum = capsuleA->GetRadius() + capsuleB->GetRadius();

    // Resolve Collision
    if (distanceSq <= (radiusSum * radiusSum))
    {
        manifold.isColliding = true;

        float distance = std::sqrt(distanceSq);

        // Generate Penetration depth
        manifold.penetrationDepth = radiusSum - distance;

        // Generate Collision Normal (pointing from B to A to push A out)
        if (distance > EPSILON)
        {
            manifold.normal = diff / distance; // Normalize the diff vector
        }
        else
        {
            // If perfectly overlapping, push up by default
            manifold.normal = DirectX::SimpleMath::Vector3::Up;
        }

        // The exact point of contact in world space
        manifold.contactPoint = closestPointB + (manifold.normal * capsuleB->GetRadius());
    }

    return manifold;

}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsMesh(HEIN::CapsuleColliderComponent* capsule, HEIN::MeshColliderComponent* mesh)
{
    HEIN::CollisionManifold manifold;
    manifold.isColliding = false;

    if (!capsule || !mesh) return manifold;

    DirectX::SimpleMath::Vector3 top = capsule->GetWorldTopCenter();
    DirectX::SimpleMath::Vector3 bottom = capsule->GetWorldBottomCenter();
    float radius = capsule->GetRadius();

    //  Calculate the exact total height of the player
    float capsuleHeight = DirectX::SimpleMath::Vector3::Distance(top, bottom) + (radius * 2.0f);

    // Define the Ray-Ring (1 Center, 4 Compass Points)
    // shrink the ring slightly (radius * 0.7f) so the rays don't accidentally catch on vertical walls.
    float ringOffset = radius * 0.7f;
    DirectX::SimpleMath::Vector3 rayOrigins[5] = {
        top,                                                              // Center
        top + DirectX::SimpleMath::Vector3(ringOffset, 0.0f, 0.0f),       // Right (+X)
        top + DirectX::SimpleMath::Vector3(-ringOffset, 0.0f, 0.0f),      // Left  (-X)
        top + DirectX::SimpleMath::Vector3(0.0f, 0.0f, ringOffset),       // Front (+Z)
        top + DirectX::SimpleMath::Vector3(0.0f, 0.0f, -ringOffset)       // Back  (-Z)
    };

    DirectX::SimpleMath::Vector3 rayDir(0.0f, -1.0f, 0.0f); // Pointing straight down
    float maxCheckDistance = capsuleHeight + 0.5f;

    // Variables to accumulate the smooth ring data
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

    // Fire all 5 Rays
    for (int i = 0; i < 5; ++i)
    {
        float closestHitDistance = FLT_MAX;
        DirectX::SimpleMath::Vector3 bestNormal;
        bool hitSomethingForThisRay = false;

        // Loop through triangles for this specific ray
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

        // If this specific ray hit the floor, add its data to the averages.
        if (hitSomethingForThisRay)
        {
            validHits++;
            accumulatedNormal += bestNormal;

            // Calculate the exact Y position of this hit
            float hitY = rayOrigins[i].y - closestHitDistance;

            // it is intended the HIGHEST hit point to prevent the player's toes from clipping into slopes
            if (hitY > highestHitY)
            {
                highestHitY = hitY;
            }
        }
    }

    // Final Resolution (If at least one ray hit the floor)
    if (validHits > 0)
    {
        // Compute average surface normal across contact samples to produce continuous slope gradient
        accumulatedNormal /= static_cast<float>(validHits);
        accumulatedNormal.Normalize();

        // Lowest vertical coordinate of the capsule's bottom hemispherical cap
        float playerFeetY = bottom.y - radius;

        // Ground penetration resolution: detect when highest floor contact exceeds bottom contact plane
        if (playerFeetY < highestHitY + 0.01f)
        {
            manifold.isColliding = true;
            manifold.normal = accumulatedNormal;
            manifold.penetrationDepth = highestHitY - playerFeetY;
        }
    }

    return manifold;
}

HEIN::CollisionManifold HEIN::CollisionMath::CheckCapsuleVsTerrain(HEIN::CapsuleColliderComponent* capsule, HEIN::TerrainColliderComponent* terrain)
{
    HEIN::CollisionManifold manifold;
    manifold.isColliding = false;

    if (!capsule || !terrain) return manifold;

    // Bottom center of the capsule segment
    DirectX::SimpleMath::Vector3 bottom = capsule->GetWorldBottomCenter();
    float radius = capsule->GetRadius();
    float playerFeetY = bottom.y - radius;

    // Heightfield surface elevation query at capsule vertical axis projection
    float terrainHeight = 0.0f;
    DirectX::SimpleMath::Vector3 terrainNormal;

    if (terrain->GetHeightAtPosition(bottom.x, bottom.z, terrainHeight, terrainNormal))
    {
        // Detect terrain elevation exceeding lower boundary with threshold epsilon (0.01f)
        if (playerFeetY < terrainHeight + 0.01f)
        {
            manifold.isColliding = true;
            manifold.normal = terrainNormal;
            manifold.penetrationDepth = terrainHeight - playerFeetY;
            
            // Contact coordinate projected onto terrain elevation plane
            manifold.contactPoint = DirectX::SimpleMath::Vector3(bottom.x, terrainHeight, bottom.z);
        }
    }

    return manifold;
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
