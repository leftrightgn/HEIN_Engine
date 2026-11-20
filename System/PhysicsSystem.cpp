#include "pch.h"
#include "PhysicsSystem.h"
#include "Camera/CameraController.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/ColliderComponent/TerrainColliderComponent.h"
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

        actor->ForEachComponent<HEIN::ColliderComponent>([](HEIN::ColliderComponent* col)
        {
            col->SetCollidingThisFrame(false);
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
            if (rb->UsesGravity() && !wasGrounded)
            {
                DirectX::SimpleMath::Vector3 gravityForce(0.0f, rb->GRAVITY_FORCE * rb->GetGravityScale(), 0.0f);
                rb->m_acceleration += gravityForce;
            }

            rb->m_velocity += (rb->m_acceleration * deltaTime);

            DirectX::SimpleMath::Vector3 currentPosition = transform->GetPosition();
            currentPosition += (rb->m_velocity * deltaTime);

            // Terrain Surface Floor Constraint: Prevent actors from sinking below terrain plus hover offset
            if (activeTerrain != nullptr)
            {
                float groundHeight = 0.0f;
                DirectX::SimpleMath::Vector3 groundNormal;
                if (activeTerrain->GetHeightAtPosition(currentPosition.x, currentPosition.z, groundHeight, groundNormal))
                {
                    float minHeight = groundHeight + rb->GetGroundHoverOffset();
                    float stickTolerance = (wasGrounded && rb->m_velocity.y <= 0.0f) ? 0.15f : 0.0f;
                    if (currentPosition.y <= minHeight + stickTolerance)
                    {
                        currentPosition.y = minHeight;
                        rb->m_velocity.y = std::max(rb->m_velocity.y, 0.0f);
                        rb->m_isGrounded = true;
                    }
                }
            }
            transform->SetPosition(currentPosition);

            rb->m_acceleration = DirectX::SimpleMath::Vector3::Zero;
        }
    }
}
void HEIN::PhysicsSystem::UpdateCollisions(GameContext& gameContext, HEIN::ActorManager& actorManager, float deltaTime)
{
    m_broadphaseColliders.clear();

    // Gather active collider components across all actors and cache world bounds for broadphase
    for (auto& pair : actorManager.GetAllActors())
    {
        HEIN::Actor* actor = pair.second.get();
        if (!actor || !actor->IsActive()) continue;

        const HEIN::RigidBodyComponent* rb = actor->GetComponent<HEIN::RigidBodyComponent>();
        const bool isStaticActorNonTriggerBase = (rb == nullptr || rb->isKinematic());
        actor->ForEachComponent<HEIN::ColliderComponent>([&](HEIN::ColliderComponent* col)
        {
            if (!col->IsEnabled()) return;
            col->TickContactSoundTimer(deltaTime);
            col->SyncColliderState();

            BroadphaseColliderEntry entry;
            entry.collider = col;
            entry.hasFiniteBounds = col->TryGetWorldBounds(entry.worldBounds);
            if (entry.hasFiniteBounds)
            {
                entry.minX = entry.worldBounds.Center.x - entry.worldBounds.Extents.x;
                entry.maxX = entry.worldBounds.Center.x + entry.worldBounds.Extents.x;
            }
            entry.isStaticNonTrigger = !col->IsTrigger() && isStaticActorNonTriggerBase;
            m_broadphaseColliders.push_back(entry);
        });
    }

    // Sort colliders by world minX so Sweep-and-Prune can exit early once boxes separate on X
    std::sort(m_broadphaseColliders.begin(), m_broadphaseColliders.end(),
        [](const BroadphaseColliderEntry& a, const BroadphaseColliderEntry& b)
        {
            return a.minX < b.minX;
        });

    std::vector<std::pair<const HEIN::ColliderComponent*, const HEIN::ColliderComponent*>> currentContactSoundPairs;

    // Broadphase AABB rejection + narrowphase collision pair detection
    for (size_t i = 0; i < m_broadphaseColliders.size(); ++i)
    {
        const BroadphaseColliderEntry& entryA = m_broadphaseColliders[i];
        HEIN::ColliderComponent* colA = entryA.collider;
        for (size_t j = i + 1; j < m_broadphaseColliders.size(); ++j)
        {
            const BroadphaseColliderEntry& entryB = m_broadphaseColliders[j];
            if (entryA.hasFiniteBounds && entryB.hasFiniteBounds && entryB.minX > entryA.maxX)
            {
                break;
            }

            HEIN::ColliderComponent* colB = entryB.collider;
            if (colA->GetOwner() == colB->GetOwner()) continue;

            bool aCanHitB = (colA->GetCollisionMask() & colB->GetCollisionLayer()) != 0;
            bool bCanHitA = (colB->GetCollisionMask() & colA->GetCollisionLayer()) != 0;
            bool physicalOrTriggerPair = (aCanHitB && bCanHitA);

            bool aWantsContactSoundWithB = !colA->GetContactSoundCue().empty() &&
                                           ((colA->GetContactSoundLayerMask() & colB->GetCollisionLayer()) != 0);
            bool bWantsContactSoundWithA = !colB->GetContactSoundCue().empty() &&
                                           ((colB->GetContactSoundLayerMask() & colA->GetCollisionLayer()) != 0);
            bool wantsContactSound = (aWantsContactSoundWithB || bWantsContactSoundWithA);

            if (!physicalOrTriggerPair && !wantsContactSound) continue;
            if (entryA.isStaticNonTrigger && entryB.isStaticNonTrigger && !wantsContactSound) continue;

            if (entryA.hasFiniteBounds && entryB.hasFiniteBounds &&
                !entryA.worldBounds.Intersects(entryB.worldBounds))
            {
                continue;
            }

            HEIN::CollisionManifold mainfold = HEIN::CollisionDispatcher::CheckCollision(colA, colB);
            if (mainfold.isColliding)
            {
                if (wantsContactSound)
                {
                    auto pairKey = std::make_pair(
                        std::min<const HEIN::ColliderComponent*>(colA, colB),
                        std::max<const HEIN::ColliderComponent*>(colA, colB)
                    );
                    currentContactSoundPairs.push_back(pairKey);

                    bool wasCollidingLastFrame = (std::find(
                        m_previousContactSoundPairs.begin(),
                        m_previousContactSoundPairs.end(),
                        pairKey
                    ) != m_previousContactSoundPairs.end());

                    if (!wasCollidingLastFrame)
                    {
                        if (aWantsContactSoundWithB) TryTriggerContactSound(actorManager, colA, colB);
                        if (bWantsContactSoundWithA) TryTriggerContactSound(actorManager, colB, colA);
                    }
                }

                if (physicalOrTriggerPair)
                {
                    bool isATrigger = colA->IsTrigger();
                    bool isBTrigger = colB->IsTrigger();

                    colA->SetCollidingThisFrame(true);
                    colB->SetCollidingThisFrame(true);

                    // Separation of Solid Pushboxes from Trigger Hitboxes.
                    // Solid pushboxes block movement and resolve penetration via MTV.
                    // Trigger hitboxes pass through and dispatch damage events.
                    if (isATrigger == false && isBTrigger == false)
                    {
                        ResolvePhysicalOverlap(colA, colB, mainfold);
                    }
                    else
                    {
                        HEIN::TriggerEventPayLoad payload;
                        payload.triggerA = colA;
                        payload.triggerB = colB;
                        payload.contactPoint = mainfold.contactPoint;
                        payload.contactNormal = mainfold.normal;
                        gameContext.eventManager->DispatchTriggerEvent(payload);
                    }
                }
            }
        }
    }

    m_previousContactSoundPairs = std::move(currentContactSoundPairs);
}

void HEIN::PhysicsSystem::TryTriggerContactSound(HEIN::ActorManager& actorManager, HEIN::ColliderComponent* sourceCol, HEIN::ColliderComponent* otherCol)
{
    if (!sourceCol || !otherCol) return;
    if (sourceCol->GetContactSoundCue().empty()) return;
    if ((sourceCol->GetContactSoundLayerMask() & otherCol->GetCollisionLayer()) == 0) return;
    if (!sourceCol->IsContactSoundReady()) return;

    HEIN::Actor* owner = sourceCol->GetOwner();
    if (!owner) return;

    HEIN::Actor* parentActor = (owner->GetParentID() != HEIN::INVALID_ACTOR_ID)
        ? actorManager.GetActor(owner->GetParentID())
        : nullptr;

    if (sourceCol->RequiresOwnerMovementForContactSound())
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
        soundComp->PlayCue(sourceCol->GetContactSoundCue());
        sourceCol->ResetContactSoundTimer();
    }
}

void HEIN::PhysicsSystem::ResolvePhysicalOverlap(HEIN::ColliderComponent* colA, HEIN::ColliderComponent* colB, const HEIN::CollisionManifold& manifold)
{
    HEIN::Actor* actorA = colA->GetOwner();
    HEIN::RigidBodyComponent* rbA = actorA->GetComponent<HEIN::RigidBodyComponent>();
    HEIN::TransformComponent* transformA = actorA->GetComponent<HEIN::TransformComponent>();

    HEIN::Actor* actorB = colB->GetOwner();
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
            if (manifold.normal.y > 0.5f) rbA->m_isGrounded = true;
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
            if (flippedNormal.y > 0.5f) rbB->m_isGrounded = true;
        }
    }
}





} // namespace HEIN
