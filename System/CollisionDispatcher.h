#pragma once
#include "CollisionMath.h"
#include "ColliderPrimitives.h"

namespace HEIN
{
	class ColliderComponent;

	class CollisionDispatcher
	{
	public:
		static CollisionManifold CheckCollision(const CollisionShapeView& shapeA, const CollisionShapeView& shapeB);
		static HEIN::CollisionManifold CheckCollision(HEIN::ColliderComponent* colA, HEIN::ColliderComponent* colB);
	};
}
