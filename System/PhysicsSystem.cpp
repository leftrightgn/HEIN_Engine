#include "pch.h"
#include "PhysicsSystem.h"
#include "Camera/CameraController.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/ColliderComponent/MeshColliderComponent.h"
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "Components/ColliderComponent/TerrainColliderComponent.h"
#include "System/CollisionMath.h"
#include "Components/RigidBodyComponent.h"
#include "Components/SoundComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <cfloat>

namespace HEIN
{
void HEIN::PhysicsSystem::UpdateMovement(GameContext& gameContext, HEIN::ActorManager& actorManager, float deltaTime)
{
    // Dynamic terrain collider lookup for ground alignment
    HEIN::TerrainColliderComponent* activeTerrain = nullptr;
    const auto& activeTerrains = actorManager.GetActiveComponents<HEIN::TerrainColliderComponent>();
    if (!activeTerrains.empty())
    {
        activeTerrain = activeTerrains.front();
    }

    // Active camera position query for distance-based simulation culling
    DirectX::SimpleMath::Vector3 focusPos = DirectX::SimpleMath::Vector3::Zero;
    bool hasFocusPos = false;
    if (gameContext.mainCamera != nullptr)
    {
        focusPos = gameContext.mainCamera->GetPosition();
        hasFocusPos = true;
    }
    const float SIMULATION_RADIUS_SQ = 200.0f * 200.0f;

    // Traverse all active actors in the registry
    for (auto& pair : actorManager.GetAllActors())
    {
        HEIN::Actor* actor = pair.second.get();
        if (!actor || !actor->IsActive()) continue;

        HEIN::RigidBodyComponent* rb = actor->GetComponent<HEIN::RigidBodyComponent>();
        HEIN::TransformComponent* transform = actor->GetComponent<HEIN::TransformComponent>();

        const bool wasGrounded = rb ? rb->m_isGrounded : false;
        if (rb) rb->m_isGrounded = false;

        actor->ForEachComponent<HEIN::ICollisionShapeProvider>([](HEIN::ICollisionShapeProvider* provider)
        {
            provider->ResetFrameCollisionFlags();
        });

        if (!rb || !transform) continue;

        // Initial Ground Snapping & Spawn Anchor Persistence
        if (rb->NeedsInitialSnap())
        {
            DirectX::SimpleMath::Vector3 pos = transform->GetPosition();
            float highestGround = -FLT_MAX;
            bool foundGround = false;

            if (activeTerrain != nullptr)
            {
                float terrainHeight = 0.0f;
                DirectX::SimpleMath::Vector3 normal;
                if (activeTerrain->GetHeightAtPosition(pos.x, pos.z, terrainHeight, normal))
                {
                    highestGround = terrainHeight;
                    foundGround = true;
                }
            }

            // Query active static environment AABB colliders (e.g. stage floor)
            for (HEIN::AABBColliderComponent* aabbComp : actorManager.GetActiveComponents<HEIN::AABBColliderComponent>())
            {
                if (!aabbComp || aabbComp->IsTrigger()) continue;
                if (aabbComp->IsWall()) continue;
                if (!aabbComp->IsGround() && (aabbComp->GetCollisionLayer() & (HEIN::CollisionLayer::Layer_Environment | HEIN::CollisionLayer::Layer_Default)) == 0) continue;

                const auto& aabb = aabbComp->GetWorldAABB();
                float minX = aabb.Center.x - aabb.Extents.x;
                float maxX = aabb.Center.x + aabb.Extents.x;
                float minZ = aabb.Center.z - aabb.Extents.z;
                float maxZ = aabb.Center.z + aabb.Extents.z;
                float topY = aabb.Center.y + aabb.Extents.y;
                float botY = aabb.Center.y - aabb.Extents.y;

                if (pos.x >= minX && pos.x <= maxX && pos.z >= minZ && pos.z <= maxZ && pos.y >= (botY - 5.0f))
                {
                    if (!foundGround || topY > highestGround)
                    {
                        highestGround = topY;
                        foundGround = true;
                    }
                }
            }

            if (foundGround)
            {
                // Align vertical elevation to contact surface using component-configured offset
                float snapOffset = (rb->GetGroundHoverOffset() > 0.0f) ? rb->GetGroundHoverOffset() : rb->GetGroundSnapOffset();
                pos.y = highestGround + snapOffset;
                transform->SetPosition(pos);
            }

            // Deactivate initial snap flag after first successful alignment
            rb->SetNeedsInitialSnap(false);
        }

        // Distance-Based Simulation Culling (Hibernation)
        // Only cull dormant bodies that explicitly opt into distance culling and have no active velocity/acceleration
        if (hasFocusPos &&
            rb->AllowsDistanceCulling() &&
            rb->m_velocity.LengthSquared() <= 0.0001f &&
            rb->m_acceleration.LengthSquared() <= 0.0001f)
        {
            float distSq = DirectX::SimpleMath::Vector3::DistanceSquared(focusPos, transform->GetPosition());

            if (distSq > SIMULATION_RADIUS_SQ)
            {
                // Bypass remaining dynamics calculations for dormant actor
                continue;
            }
        }

        // Hitstop (Hit Freeze): Pause velocity and position delta integration for X fixed frames on hit
        if (actor->IsHitstopped())
        {
            rb->m_acceleration = DirectX::SimpleMath::Vector3::Zero;
            continue;
        }

        // Numerical Integration (Semi-Implicit Euler: Acceleration -> Velocity -> Position)
        if (!rb->isKinematic())
        {
            // Keep applying gravity when not on a heightfield terrain so static floor colliders maintain steady contact.
            if (rb->UsesGravity() && (!wasGrounded || activeTerrain == nullptr))
            {
                DirectX::SimpleMath::Vector3 gravityForce(0.0f, rb->GRAVITY_FORCE * rb->GetGravityScale(), 0.0f);
                rb->m_acceleration += gravityForce;
            }

            rb->m_velocity += (rb->m_acceleration * deltaTime);

            const DirectX::SimpleMath::Vector3 prevPosition = transform->GetPosition();
            DirectX::SimpleMath::Vector3 currentPosition = prevPosition + (rb->m_velocity * deltaTime);

            // Walkable Floor Constraint: clamp to terrain or static walkable ground AABBs when falling/level so
            // animated capsule height modifiers (e.g. Jump tuck) never sink into or pop off flat arena floors.
            float bestGroundHeight = -FLT_MAX;
            DirectX::SimpleMath::Vector3 bestGroundNormal = DirectX::SimpleMath::Vector3::Up;
            bool hasWalkableFloor = false;

            if (activeTerrain != nullptr)
            {
                float terrainHeight = 0.0f;
                DirectX::SimpleMath::Vector3 terrainNormal;
                if (activeTerrain->GetHeightAtPosition(currentPosition.x, currentPosition.z, terrainHeight, terrainNormal))
                {
                    bestGroundHeight = terrainHeight;
                    bestGroundNormal = terrainNormal;
                    hasWalkableFloor = true;
                }
            }

            const float maxStepUpHeight = std::max(0.5f, rb->GetMaxStepDownHeight());
            for (HEIN::AABBColliderComponent* aabbComp : actorManager.GetActiveComponents<HEIN::AABBColliderComponent>())
            {
                if (!aabbComp || aabbComp->IsTrigger() || aabbComp->IsWall()) continue;
                if (aabbComp->GetOwner() == actor) continue;
                if (!aabbComp->IsGround() && (aabbComp->GetCollisionLayer() & (HEIN::CollisionLayer::Layer_Environment | HEIN::CollisionLayer::Layer_Ground)) == 0u) continue;

                const auto& aabb = aabbComp->GetWorldAABB();
                const float minX = aabb.Center.x - aabb.Extents.x;
                const float maxX = aabb.Center.x + aabb.Extents.x;
                const float minZ = aabb.Center.z - aabb.Extents.z;
                const float maxZ = aabb.Center.z + aabb.Extents.z;
                const float topY = aabb.Center.y + aabb.Extents.y;
                const float botY = aabb.Center.y - aabb.Extents.y;

                if (currentPosition.x >= minX && currentPosition.x <= maxX &&
                    currentPosition.z >= minZ && currentPosition.z <= maxZ &&
                    prevPosition.y >= (botY - 2.0f) &&
                    topY <= (prevPosition.y + maxStepUpHeight))
                {
                    if (!hasWalkableFloor || topY > bestGroundHeight)
                    {
                        bestGroundHeight = topY;
                        bestGroundNormal = DirectX::SimpleMath::Vector3::Up;
                        hasWalkableFloor = true;
                    }
                }
            }

            if (hasWalkableFloor && rb->m_velocity.y <= 0.01f)
            {
                const float minHeight = bestGroundHeight + rb->GetGroundHoverOffset();
                float stickTolerance = 0.0f;
                if (wasGrounded && bestGroundNormal.y >= rb->GetMinWalkableSlopeNormalY())
                {
                    // Scale downhill stick distance with horizontal travel and slope so actors stay glued to slopes.
                    const float dx = currentPosition.x - prevPosition.x;
                    const float dz = currentPosition.z - prevPosition.z;
                    const float horizStep = std::sqrt(dx * dx + dz * dz);
                    const float ny = std::max(bestGroundNormal.y, 0.25f);
                    const float slopeTan = std::min(std::sqrt(std::max(0.0f, 1.0f - ny * ny)) / ny, 1.75f);
                    stickTolerance = std::min(rb->GetMaxStepDownHeight(), 0.25f + horizStep * slopeTan);
                }
                if (currentPosition.y <= minHeight + stickTolerance)
                {
                    currentPosition.y = minHeight;
                    rb->m_velocity.y = 0.0f;
                    rb->m_isGrounded = true;
                }
            }
            transform->SetPosition(currentPosition);

            rb->m_acceleration = DirectX::SimpleMath::Vector3::Zero;
        }
    }
}
void HEIN::PhysicsSystem::UpdateCollisions(GameContext& gameContext, HEIN::ActorManager& actorManager, float deltaTime)
{
    m_broadphaseShapes.clear();

    // Gather active collision shapes across all shape providers on active actors
    for (auto& pair : actorManager.GetAllActors())
    {
        HEIN::Actor* actor = pair.second.get();
        if (!actor || !actor->IsActive()) continue;

        const HEIN::RigidBodyComponent* rb = actor->GetComponent<HEIN::RigidBodyComponent>();
        const bool isStaticActorNonTriggerBase = (rb == nullptr || rb->isKinematic());
        actor->ForEachComponent<HEIN::ICollisionShapeProvider>([&](HEIN::ICollisionShapeProvider* provider)
        {
            provider->CollectCollisionShapes(isStaticActorNonTriggerBase, deltaTime, m_broadphaseShapes);
        });
    }

    // Sort shapes by world minX so Sweep-and-Prune can exit early once boxes separate on X
    std::sort(m_broadphaseShapes.begin(), m_broadphaseShapes.end(),
        [](const CollisionShapeView& a, const CollisionShapeView& b)
        {
            return a.minX < b.minX;
        });

    std::vector<std::pair<const void*, const void*>> currentContactSoundPairs;

    // Broadphase AABB rejection + narrowphase collision pair detection
    for (size_t i = 0; i < m_broadphaseShapes.size(); ++i)
    {
        const CollisionShapeView& shapeA = m_broadphaseShapes[i];
        for (size_t j = i + 1; j < m_broadphaseShapes.size(); ++j)
        {
            const CollisionShapeView& shapeB = m_broadphaseShapes[j];
            if (shapeA.hasFiniteBounds && shapeB.hasFiniteBounds && shapeB.minX > shapeA.maxX)
            {
                break;
            }

            if (shapeA.owner == shapeB.owner) continue;

            const bool aCanHitB = (shapeA.mask & shapeB.layer) != 0;
            const bool bCanHitA = (shapeB.mask & shapeA.layer) != 0;
            const bool physicalOrTriggerPair = (aCanHitB && bCanHitA);

            const bool aWantsContactSoundWithB = (shapeA.contactAudio != nullptr) &&
                                                 !shapeA.contactAudio->cue.empty() &&
                                                 ((shapeA.contactAudio->layerMask & shapeB.layer) != 0);
            const bool bWantsContactSoundWithA = (shapeB.contactAudio != nullptr) &&
                                                 !shapeB.contactAudio->cue.empty() &&
                                                 ((shapeB.contactAudio->layerMask & shapeA.layer) != 0);
            const bool wantsContactSound = (aWantsContactSoundWithB || bWantsContactSoundWithA);

            if (!physicalOrTriggerPair && !wantsContactSound) continue;
            if (shapeA.isStaticNonTrigger && shapeB.isStaticNonTrigger && !wantsContactSound) continue;

            if (shapeA.hasFiniteBounds && shapeB.hasFiniteBounds &&
                !shapeA.worldBounds.Intersects(shapeB.worldBounds))
            {
                continue;
            }

            HEIN::CollisionManifold manifold = HEIN::CollisionDispatcher::CheckCollision(shapeA, shapeB);
            if (manifold.isColliding)
            {
                if (wantsContactSound)
                {
                    const void* keyA = shapeA.collidingFlag
                        ? static_cast<const void*>(shapeA.collidingFlag)
                        : static_cast<const void*>(shapeA.contactAudio);
                    const void* keyB = shapeB.collidingFlag
                        ? static_cast<const void*>(shapeB.collidingFlag)
                        : static_cast<const void*>(shapeB.contactAudio);
                    auto pairKey = std::make_pair(std::min(keyA, keyB), std::max(keyA, keyB));
                    currentContactSoundPairs.push_back(pairKey);

                    const bool wasCollidingLastFrame = (std::find(
                        m_previousContactSoundPairs.begin(),
                        m_previousContactSoundPairs.end(),
                        pairKey
                    ) != m_previousContactSoundPairs.end());

                    if (!wasCollidingLastFrame)
                    {
                        if (aWantsContactSoundWithB) TryTriggerContactSound(actorManager, shapeA.owner, shapeA.contactAudio, shapeB.layer);
                        if (bWantsContactSoundWithA) TryTriggerContactSound(actorManager, shapeB.owner, shapeB.contactAudio, shapeA.layer);
                    }
                }

                if (physicalOrTriggerPair)
                {
                    if (shapeA.collidingFlag) *shapeA.collidingFlag = true;
                    if (shapeB.collidingFlag) *shapeB.collidingFlag = true;

                    // Separation of Solid Pushboxes from Trigger Hitboxes.
                    // Solid pushboxes block movement and resolve penetration via MTV.
                    // Trigger hitboxes pass through and dispatch damage events.
                    if (!shapeA.isTrigger && !shapeB.isTrigger)
                    {
                        ResolvePhysicalOverlap(shapeA.owner, shapeB.owner, manifold);
                    }
                    else
                    {
                        HEIN::TriggerEventPayLoad payload;
                        payload.actorA = shapeA.owner;
                        payload.actorB = shapeB.owner;
                        payload.colliderTagA = shapeA.colliderTag ? *shapeA.colliderTag : std::wstring();
                        payload.colliderTagB = shapeB.colliderTag ? *shapeB.colliderTag : std::wstring();
                        payload.triggerA = shapeA.sourceComponent;
                        payload.triggerB = shapeB.sourceComponent;
                        payload.contactPoint = manifold.contactPoint;
                        payload.contactNormal = manifold.normal;
                        gameContext.eventManager->DispatchTriggerEvent(payload);
                    }
                }
            }
        }
    }

    m_previousContactSoundPairs = std::move(currentContactSoundPairs);
}

void HEIN::PhysicsSystem::TryTriggerContactSound(
    HEIN::ActorManager& actorManager,
    HEIN::Actor* owner,
    HEIN::ContactAudioState* contactAudio,
    uint32_t otherLayer)
{
    if (!owner || !contactAudio) return;
    if (contactAudio->cue.empty()) return;
    if ((contactAudio->layerMask & otherLayer) == 0) return;
    if (!contactAudio->IsReady()) return;

    HEIN::Actor* parentActor = (owner->GetParentID() != HEIN::INVALID_ACTOR_ID)
        ? actorManager.GetActor(owner->GetParentID())
        : nullptr;

    if (contactAudio->requireOwnerMovement)
    {
        HEIN::RigidBodyComponent* rb = owner->GetComponent<HEIN::RigidBodyComponent>();
        if (!rb && parentActor)
        {
            rb = parentActor->GetComponent<HEIN::RigidBodyComponent>();
        }
        if (rb)
        {
            const DirectX::SimpleMath::Vector3 vel = rb->GetVelocity();
            if (vel.LengthSquared() < 0.25f) return;
        }
    }

    HEIN::SoundComponent* soundComp = owner->GetComponent<HEIN::SoundComponent>();
    if (!soundComp && parentActor)
    {
        soundComp = parentActor->GetComponent<HEIN::SoundComponent>();
    }
    if (soundComp)
    {
        soundComp->PlayCue(contactAudio->cue);
        contactAudio->ResetTimer();
    }
}

void HEIN::PhysicsSystem::ResolvePhysicalOverlap(Actor* actorA, Actor* actorB, const HEIN::CollisionManifold& manifold)
{
    if (!actorA || !actorB) return;
    HEIN::RigidBodyComponent* rbA = actorA->GetComponent<HEIN::RigidBodyComponent>();
    HEIN::TransformComponent* transformA = actorA->GetComponent<HEIN::TransformComponent>();

    HEIN::RigidBodyComponent* rbB = actorB->GetComponent<HEIN::RigidBodyComponent>();
    HEIN::TransformComponent* transformB = actorB->GetComponent<HEIN::TransformComponent>();

    bool aIsDynamic = (rbA != nullptr && !rbA->isKinematic() && transformA != nullptr);
    bool bIsDynamic = (rbB != nullptr && !rbB->isKinematic() && transformB != nullptr);

    // Both Bodies Dynamic (Dynamic Actor vs Dynamic Actor)
    if (aIsDynamic && bIsDynamic)
    {
        // Character vs Character pushbox separation acts horizontally on the ground plane
        // to prevent downward attack impacts or landing leaps from driving characters into the floor
        DirectX::SimpleMath::Vector3 sepNormal = manifold.normal;
        sepNormal.y = 0.0f;
        if (sepNormal.LengthSquared() > 0.0001f)
        {
            sepNormal.Normalize();
        }
        else
        {
            sepNormal = manifold.normal;
        }

        // Distribute displacement based on inverse mass ratios
        float massA = rbA->GetMass();
        float massB = rbB->GetMass();
        if (massA <= 0.0001f) massA = 1.0f;
        if (massB <= 0.0001f) massB = 1.0f;

        float invMassA = 1.0f / massA;
        float invMassB = 1.0f / massB;
        float totalInvMass = invMassA + invMassB;

        float ratioA = (totalInvMass > 0.0001f) ? (invMassA / totalInvMass) : 0.5f;
        float ratioB = (totalInvMass > 0.0001f) ? (invMassB / totalInvMass) : 0.5f;

        // Push lighter actor away by inverse mass ratio
        DirectX::SimpleMath::Vector3 posA = transformA->GetPosition();
        posA += (sepNormal * (manifold.penetrationDepth * ratioA));
        transformA->SetPosition(posA);

        DirectX::SimpleMath::Vector3 posB = transformB->GetPosition();
        posB -= (sepNormal * (manifold.penetrationDepth * ratioB));
        transformB->SetPosition(posB);
    }
    // Only Body A Dynamic (Dynamic Actor vs Static Collider)
    else if (aIsDynamic)
    {
        DirectX::SimpleMath::Vector3 currentPos = transformA->GetPosition();
        currentPos += (manifold.normal * manifold.penetrationDepth);
        transformA->SetPosition(currentPos);

        DirectX::SimpleMath::Vector3 currentVelocity = rbA->GetVelocity();
        float velocityIntoWall = currentVelocity.Dot(manifold.normal);

        if (velocityIntoWall < 0.0f)
        {
            DirectX::SimpleMath::Vector3 fixedVelocity = currentVelocity - (manifold.normal * velocityIntoWall);
            rbA->SetVelocity(fixedVelocity);
        }
        // Keep actor grounded on walkable static surfaces even at rest (velocity == 0), but never while launching upward.
        if (manifold.normal.y > 0.5f && velocityIntoWall <= 0.1f)
        {
            rbA->m_isGrounded = true;
        }
    }
    // Only Body B Dynamic (Static Collider vs Dynamic Actor)
    else if (bIsDynamic)
    {
        DirectX::SimpleMath::Vector3 flippedNormal = manifold.normal * -1.0f;

        DirectX::SimpleMath::Vector3 currentPos = transformB->GetPosition();
        currentPos += (flippedNormal * manifold.penetrationDepth);
        transformB->SetPosition(currentPos);

        DirectX::SimpleMath::Vector3 currentVelocity = rbB->GetVelocity();
        float velocityIntoWall = currentVelocity.Dot(flippedNormal);

        if (velocityIntoWall < 0.0f)
        {
            DirectX::SimpleMath::Vector3 fixedVelocity = currentVelocity - (flippedNormal * velocityIntoWall);
            rbB->SetVelocity(fixedVelocity);
        }
        if (flippedNormal.y > 0.5f && velocityIntoWall <= 0.1f)
        {
            rbB->m_isGrounded = true;
        }
    }
}

bool HEIN::PhysicsSystem::Raycast(
    HEIN::ActorManager& actorManager,
    const DirectX::SimpleMath::Vector3& origin,
    const DirectX::SimpleMath::Vector3& dir,
    float maxDistance,
    uint32_t layerMask,
    RaycastHit& outHit,
    ActorID ignoredActorID,
    float sphereRadius,
    float minDistance)
{
    if (maxDistance <= 0.0001f) return false;

    DirectX::SimpleMath::Vector3 unitDir = dir;
    if (unitDir.LengthSquared() <= 1e-8f) return false;
    unitDir.Normalize();

    bool hitAny = false;
    float closestDist = maxDistance;
    DirectX::SimpleMath::Vector3 bestNormal = DirectX::SimpleMath::Vector3::Up;
    ActorID bestActorID = INVALID_ACTOR_ID;

    // Pull hit distance back by sphereRadius when sweeping a camera or padded probe so geometry never clips.
    auto RecordHit = [&](float rawHitDist, const DirectX::SimpleMath::Vector3& hitNormal, ActorID actorID)
    {
        if (rawHitDist < minDistance || rawHitDist > maxDistance) return;
        const float effectiveDist = (sphereRadius > 0.0f) ? std::max(minDistance, rawHitDist - sphereRadius) : rawHitDist;
        if (effectiveDist < closestDist)
        {
            closestDist = effectiveDist;
            bestNormal = hitNormal;
            bestActorID = actorID;
            hitAny = true;
        }
    };

    // Active mesh colliders (coarse AABB test first, then per-triangle intersection)
    for (MeshColliderComponent* mesh : actorManager.GetActiveComponents<MeshColliderComponent>())
    {
        if (!mesh || mesh->IsTrigger()) continue;
        Actor* owner = mesh->GetOwner();
        if (!owner || owner->GetID() == ignoredActorID) continue;
        if ((mesh->GetCollisionLayer() & layerMask) == 0u) continue;

        mesh->SyncColliderState();
        const auto& triangles = mesh->GetWorldTriangles();
        if (triangles.empty()) continue;

        float boxHitDist = 0.0f;
        if (!mesh->GetWorldAABB().Intersects(origin, unitDir, boxHitDist) || boxHitDist >= closestDist + sphereRadius)
        {
            continue;
        }

        for (const auto& tri : triangles)
        {
            float hitDist = 0.0f;
            DirectX::SimpleMath::Vector3 triNormal;
            if (CollisionMath::IntersectRayTriangle(origin, unitDir, tri, hitDist, triNormal))
            {
                RecordHit(hitDist, triNormal, owner->GetID());
            }
        }
    }

    // Active AABB colliders
    for (AABBColliderComponent* aabb : actorManager.GetActiveComponents<AABBColliderComponent>())
    {
        if (!aabb || aabb->IsTrigger()) continue;
        Actor* owner = aabb->GetOwner();
        if (!owner || owner->GetID() == ignoredActorID) continue;
        if ((aabb->GetCollisionLayer() & layerMask) == 0u) continue;

        aabb->SyncColliderState();
        float hitDist = 0.0f;
        const bool intersected = (sphereRadius > 0.0f)
            ? CollisionMath::SweepSphereVsAABB(origin, unitDir, sphereRadius, aabb->GetWorldAABB(), hitDist)
            : aabb->GetWorldAABB().Intersects(origin, unitDir, hitDist);
        if (intersected)
        {
            RecordHit(hitDist, -unitDir, owner->GetID());
        }
    }

    // Active OBB colliders
    for (OBBColliderComponent* obb : actorManager.GetActiveComponents<OBBColliderComponent>())
    {
        if (!obb || obb->IsTrigger()) continue;
        Actor* owner = obb->GetOwner();
        if (!owner || owner->GetID() == ignoredActorID) continue;
        if ((obb->GetCollisionLayer() & layerMask) == 0u) continue;

        obb->SyncColliderState();
        float hitDist = 0.0f;
        const bool intersected = (sphereRadius > 0.0f)
            ? CollisionMath::SweepSphereVSOBB(origin, unitDir, sphereRadius, obb->GetWorldOBB(), hitDist)
            : obb->GetWorldOBB().Intersects(origin, unitDir, hitDist);
        if (intersected)
        {
            RecordHit(hitDist, -unitDir, owner->GetID());
        }
    }

    // Active terrain heightmaps (ray march along the ray segment)
    for (TerrainColliderComponent* terrain : actorManager.GetActiveComponents<TerrainColliderComponent>())
    {
        if (!terrain || terrain->IsTrigger()) continue;
        Actor* owner = terrain->GetOwner();
        if (!owner || owner->GetID() == ignoredActorID) continue;
        if ((terrain->GetCollisionLayer() & layerMask) == 0u) continue;

        constexpr float stepSize = 0.5f;
        float t = minDistance;
        while (t <= maxDistance && t < closestDist + sphereRadius)
        {
            const DirectX::SimpleMath::Vector3 p = origin + unitDir * t;
            float terrainHeight = 0.0f;
            DirectX::SimpleMath::Vector3 terrainNormal = DirectX::SimpleMath::Vector3::Up;
            if (terrain->GetHeightAtPosition(p.x, p.z, terrainHeight, terrainNormal))
            {
                if (p.y - sphereRadius < terrainHeight)
                {
                    RecordHit(t, terrainNormal, owner->GetID());
                    break;
                }
            }
            t += stepSize;
        }
    }

    if (!hitAny) return false;

    outHit.distance = closestDist;
    outHit.point = origin + unitDir * closestDist;
    outHit.normal = bestNormal;
    outHit.hitActorID = bestActorID;
    return true;
}

bool HEIN::PhysicsSystem::QueryGroundHeight(
    HEIN::ActorManager& actorManager,
    const DirectX::SimpleMath::Vector3& pos,
    float& outHeight,
    DirectX::SimpleMath::Vector3* outNormal,
    ActorID ignoredActorID,
    uint32_t groundLayerMask)
{
    bool hitAny = false;
    float bestHeight = -FLT_MAX;
    DirectX::SimpleMath::Vector3 bestNorm = DirectX::SimpleMath::Vector3::Up;

    // Sample active terrain heightmaps directly
    for (TerrainColliderComponent* terrain : actorManager.GetActiveComponents<TerrainColliderComponent>())
    {
        if (!terrain || terrain->IsTrigger()) continue;
        if (terrain->GetOwner() && terrain->GetOwner()->GetID() == ignoredActorID) continue;

        DirectX::SimpleMath::Vector3 n;
        float h = 0.0f;
        if (terrain->GetHeightAtPosition(pos.x, pos.z, h, n))
        {
            if (!hitAny || h > bestHeight)
            {
                bestHeight = h;
                bestNorm = n;
                hitAny = true;
            }
        }
    }

    // Sample static walkable ground/environment AABBs
    for (AABBColliderComponent* aabbComp : actorManager.GetActiveComponents<AABBColliderComponent>())
    {
        if (!aabbComp || aabbComp->IsTrigger() || aabbComp->IsWall()) continue;
        if (aabbComp->GetOwner() && aabbComp->GetOwner()->GetID() == ignoredActorID) continue;
        if (!aabbComp->IsGround() && (aabbComp->GetCollisionLayer() & groundLayerMask) == 0u) continue;

        const auto& aabb = aabbComp->GetWorldAABB();
        const float minX = aabb.Center.x - aabb.Extents.x;
        const float maxX = aabb.Center.x + aabb.Extents.x;
        const float minZ = aabb.Center.z - aabb.Extents.z;
        const float maxZ = aabb.Center.z + aabb.Extents.z;
        const float topY = aabb.Center.y + aabb.Extents.y;
        const float botY = aabb.Center.y - aabb.Extents.y;

        if (pos.x >= minX && pos.x <= maxX && pos.z >= minZ && pos.z <= maxZ && pos.y >= (botY - 2.0f) && (pos.y <= (topY + 5.0f) || !hitAny))
        {
            if (!hitAny || topY > bestHeight)
            {
                bestHeight = topY;
                bestNorm = DirectX::SimpleMath::Vector3::Up;
                hitAny = true;
            }
        }
    }

    // Cast downward ray against walkable mesh collider triangles
    const auto& meshColliders = actorManager.GetActiveComponents<MeshColliderComponent>();
    if (!meshColliders.empty())
    {
        const DirectX::SimpleMath::Vector3 rayOrigin(pos.x, pos.y + 10.0f, pos.z);
        const DirectX::SimpleMath::Vector3 rayDir = DirectX::SimpleMath::Vector3::Down;
        float closestDist = FLT_MAX;
        bool hitMesh = false;
        DirectX::SimpleMath::Vector3 meshNormal = DirectX::SimpleMath::Vector3::Up;

        for (MeshColliderComponent* mc : meshColliders)
        {
            if (!mc || mc->IsTrigger() || mc->GetWorldTriangles().empty()) continue;
            if (mc->GetOwner() && mc->GetOwner()->GetID() == ignoredActorID) continue;

            float boxDist = 0.0f;
            if (!mc->GetWorldAABB().Intersects(rayOrigin, rayDir, boxDist) || boxDist >= closestDist)
            {
                continue;
            }
            for (const auto& tri : mc->GetWorldTriangles())
            {
                float dist = 0.0f;
                DirectX::SimpleMath::Vector3 n;
                if (CollisionMath::IntersectRayTriangle(rayOrigin, rayDir, tri, dist, n))
                {
                    if (dist >= 0.0f && dist < closestDist && n.y > 0.3f)
                    {
                        closestDist = dist;
                        meshNormal = n;
                        hitMesh = true;
                    }
                }
            }
        }
        if (hitMesh)
        {
            const float h = rayOrigin.y - closestDist;
            if (!hitAny || h > bestHeight)
            {
                bestHeight = h;
                bestNorm = meshNormal;
                hitAny = true;
            }
        }
    }

    if (!hitAny) return false;

    outHeight = bestHeight;
    if (outNormal) *outNormal = bestNorm;
    return true;
}

} // namespace HEIN
