#pragma once
#include <SimpleMath.h>
#include <functional>
#include <string>

namespace HEIN
{
	class Actor;
	class ColliderComponent;

	struct TriggerEventPayLoad
	{
		Actor* actorA = nullptr;
		Actor* actorB = nullptr;
		std::wstring colliderTagA;
		std::wstring colliderTagB;
		HEIN::ColliderComponent* triggerA = nullptr;
		HEIN::ColliderComponent* triggerB = nullptr;
		DirectX::SimpleMath::Vector3 contactPoint = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 contactNormal = DirectX::SimpleMath::Vector3::UnitY;
	};

	typedef std::function<void(const TriggerEventPayLoad&)> TriggerEventCallback;
}
