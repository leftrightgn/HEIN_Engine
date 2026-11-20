#pragma once
#include "CollisionDispatcher.h"
#include "Framework/GameContext.h"
#include <DirectXCollision.h>
#include <cfloat>
#include <memory>
#include <utility>
#include <vector>

namespace HEIN
{
    class ActorManager; 
    class ColliderComponent;

    class PhysicsSystem
    {
    public:
        // Pass ActorManager by reference
        void UpdateMovement(GameContext& gameContext, HEIN::ActorManager& actorManager, float deltaTime);
        void UpdateCollisions(GameContext& gameContext, HEIN::ActorManager& actorManager, float deltaTime);
    private:
        struct BroadphaseColliderEntry
        {
            HEIN::ColliderComponent* collider = nullptr;
            DirectX::BoundingBox worldBounds;
            bool hasFiniteBounds = false;
            float minX = -FLT_MAX;
            float maxX = FLT_MAX;
            bool isStaticNonTrigger = false;
        };

        void ResolvePhysicalOverlap(HEIN::ColliderComponent* colA, HEIN::ColliderComponent* colB, const HEIN::CollisionManifold& mainfold);
        void TryTriggerContactSound(HEIN::ActorManager& actorManager, HEIN::ColliderComponent* sourceCol, HEIN::ColliderComponent* otherCol);
        std::vector<BroadphaseColliderEntry> m_broadphaseColliders;
        std::vector<std::pair<const HEIN::ColliderComponent*, const HEIN::ColliderComponent*>> m_previousContactSoundPairs;
    };
}