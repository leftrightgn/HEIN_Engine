#pragma once
#include "ColliderPrimitives.h"
#include "CollisionDispatcher.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Framework/GameContext.h"
#include <DirectXCollision.h>
#include <cfloat>
#include <memory>
#include <utility>
#include <vector>

namespace HEIN
{
    class Actor;
    class ActorManager; 
    class ColliderComponent;

    struct RaycastHit
    {
        DirectX::SimpleMath::Vector3 point = DirectX::SimpleMath::Vector3::Zero;
        DirectX::SimpleMath::Vector3 normal = DirectX::SimpleMath::Vector3::Up;
        float distance = FLT_MAX;
        ActorID hitActorID = INVALID_ACTOR_ID;
    };

    class PhysicsSystem
    {
    public:
        // Pass ActorManager by reference
        void UpdateMovement(GameContext& gameContext, HEIN::ActorManager& actorManager, float deltaTime);
        void UpdateCollisions(GameContext& gameContext, HEIN::ActorManager& actorManager, float deltaTime);

        // Unified spatial ray/spherecast over active scene colliders (avoids per-component raw collider pointer caches).
        static bool Raycast(
            HEIN::ActorManager& actorManager,
            const DirectX::SimpleMath::Vector3& origin,
            const DirectX::SimpleMath::Vector3& dir,
            float maxDistance,
            uint32_t layerMask,
            RaycastHit& outHit,
            ActorID ignoredActorID = INVALID_ACTOR_ID,
            float sphereRadius = 0.0f,
            float minDistance = 0.0f
        );

        // Unified vertical ground query over active terrain, ground AABBs, and walkable mesh triangles.
        static bool QueryGroundHeight(
            HEIN::ActorManager& actorManager,
            const DirectX::SimpleMath::Vector3& pos,
            float& outHeight,
            DirectX::SimpleMath::Vector3* outNormal = nullptr,
            ActorID ignoredActorID = INVALID_ACTOR_ID,
            uint32_t groundLayerMask = (CollisionLayer::Layer_Environment | CollisionLayer::Layer_Ground)
        );
    private:
        void ResolvePhysicalOverlap(Actor* actorA, Actor* actorB, const HEIN::CollisionManifold& mainfold);
        void TryTriggerContactSound(
            HEIN::ActorManager& actorManager,
            Actor* owner,
            ContactAudioState* contactAudio,
            uint32_t otherLayer
        );
        std::vector<CollisionShapeView> m_broadphaseShapes;
        std::vector<std::pair<const void*, const void*>> m_previousContactSoundPairs;
    };
}