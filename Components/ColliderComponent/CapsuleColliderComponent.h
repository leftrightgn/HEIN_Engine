#pragma once
#include "ColliderComponent.h"

namespace HEIN
{
	class StaticModelComponent;

	class CapsuleColliderComponent : public ColliderComponent
	{
	private:

		float m_radius;
		float m_height;

		DirectX::SimpleMath::Vector3 m_worldTopCenter;
		DirectX::SimpleMath::Vector3 m_worldBottomCenter;
		DirectX::SimpleMath::Vector3 m_worldupDir;
		DirectX::SimpleMath::Vector3 m_worldrightDir;
		DirectX::SimpleMath::Vector3 m_worldforwardDir;

	public:
		std::string GetComponentName() const override { return "CapsuleColliderComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;


		CapsuleColliderComponent(Actor* owner);
	

		void Initialize(float radius, float height);

		void Start() override;
		void Update(float /*deltaTime*/) override {}

		void SyncColliderState() override;

		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;

		float GetRadius() const { return m_radius; }
		float GetHeight() const { return m_height; }

		void SetRadius(float radius) { m_radius = radius; }
		void SetHeight(float height) { m_height = height; }
		
		DirectX::SimpleMath::Vector3 GetWorldTopCenter() const { return m_worldTopCenter; }
		DirectX::SimpleMath::Vector3 GetWorldBottomCenter() const { return m_worldBottomCenter; }
		bool TryGetWorldBounds(DirectX::BoundingBox& outBox) const override
		{
			// Include downward ray-ring lookahead pad (0.6m) so CheckCapsuleVsMesh step-snapping is preserved
			const DirectX::SimpleMath::Vector3 padXZ(m_radius, m_radius, m_radius);
			const DirectX::SimpleMath::Vector3 capMin = DirectX::SimpleMath::Vector3::Min(m_worldTopCenter, m_worldBottomCenter)
				- DirectX::SimpleMath::Vector3(m_radius, m_radius * 2.0f + 0.6f, m_radius);
			const DirectX::SimpleMath::Vector3 capMax = DirectX::SimpleMath::Vector3::Max(m_worldTopCenter, m_worldBottomCenter) + padXZ;
			DirectX::BoundingBox::CreateFromPoints(outBox, capMin, capMax);
			return true;
		}

		bool IntersectsFrustum(const DirectX::BoundingFrustum& frustum) const override;
	};


}

