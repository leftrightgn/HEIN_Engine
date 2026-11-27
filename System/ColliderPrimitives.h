#pragma once
#include <DirectXCollision.h>
#include <SimpleMath.h>
#include <cfloat>
#include <cstdint>
#include <string>
#include <vector>

namespace HEIN
{
	class Actor;
	class ColliderComponent;
	class MeshColliderComponent;
	class TerrainColliderComponent;

	enum class ColliderShape
	{
		Sphere,
		AABB,
		OBB,
		Capsule,
		Mesh,
		Terrain
	};

	// Pure world-space geometry primitives with zero component dependencies
	struct CapsulePrimitive
	{
		DirectX::SimpleMath::Vector3 top = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 bottom = DirectX::SimpleMath::Vector3::Zero;
		float radius = 0.5f;
	};

	struct SpherePrimitive
	{
		DirectX::SimpleMath::Vector3 center = DirectX::SimpleMath::Vector3::Zero;
		float radius = 0.5f;
	};

	struct OBBPrimitive
	{
		DirectX::BoundingOrientedBox box;
	};

	struct AABBPrimitive
	{
		DirectX::BoundingBox box;
	};

	// Non-destructive per-frame modifier applied by gameplay states without mutating serialized fields
	struct ColliderRuntimeModifier
	{
		bool hasOverride = false;
		bool enabled = true;
		float heightScale = 1.0f;
		float radiusScale = 1.0f;
		DirectX::SimpleMath::Vector3 offsetDelta = DirectX::SimpleMath::Vector3::Zero;
	};

	// Pure contact-sound state shared by standalone and bone-attached colliders
	struct ContactAudioState
	{
		std::string cue;
		uint32_t layerMask = 0u;
		float cooldown = 0.18f;
		float timer = 0.0f;
		bool requireOwnerMovement = false;

		void Tick(float deltaTime)
		{
			if (timer > 0.0f)
			{
				timer -= deltaTime;
				if (timer < 0.0f) timer = 0.0f;
			}
		}

		bool IsReady() const noexcept { return timer <= 0.0f; }
		void ResetTimer() noexcept { timer = cooldown; }
	};

	// Snapshot of one collision shape submitted by any provider to PhysicsSystem broadphase
	struct CollisionShapeView
	{
		Actor* owner = nullptr;
		ColliderComponent* sourceComponent = nullptr;
		ContactAudioState* contactAudio = nullptr;
		const std::wstring* colliderTag = nullptr;
		ColliderShape shape = ColliderShape::Capsule;
		uint32_t layer = 0u;
		uint32_t mask = ~0u;
		bool isTrigger = false;
		bool isStaticNonTrigger = false;
		bool hasFiniteBounds = false;
		DirectX::BoundingBox worldBounds;
		float minX = -FLT_MAX;
		float maxX = FLT_MAX;
		bool* collidingFlag = nullptr;
		CapsulePrimitive capsule;
		SpherePrimitive sphere;
		OBBPrimitive obb;
		AABBPrimitive aabb;
		MeshColliderComponent* meshCollider = nullptr;
		TerrainColliderComponent* terrainCollider = nullptr;
	};

	// Implemented by both standalone ColliderComponent (1 shape) and SkeletalColliderComponent (N bone shapes)
	class ICollisionShapeProvider
	{
	public:
		virtual ~ICollisionShapeProvider() = default;
		virtual void ResetFrameCollisionFlags() = 0;
		virtual void CollectCollisionShapes(
			bool isStaticActorBase,
			float deltaTime,
			std::vector<CollisionShapeView>& outShapes
		) = 0;
		virtual bool IntersectsAnyFrustum(const DirectX::BoundingFrustum& frustum) const = 0;
		virtual void CollectColliderTags(std::vector<std::string>& outTags) const = 0;
		virtual bool TryGetBaseCapsuleMetrics(
			const std::wstring& tag,
			float& outHeight,
			float& outRadius
		) const = 0;
		virtual bool ApplyRuntimeModifierByTag(
			const std::wstring& tag,
			const ColliderRuntimeModifier& mod
		) = 0;
		virtual void ClearRuntimeModifiers() = 0;
	};
}
