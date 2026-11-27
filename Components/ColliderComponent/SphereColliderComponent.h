#pragma once
#include "ColliderComponent.h"

namespace HEIN
{
	class StaticModelComponent;

	class SphereColliderComponent : public ColliderComponent
	{
	private:

		float m_radius;

		DirectX::BoundingSphere m_worldSphere;

	public:
		std::string GetComponentName() const override { return "SphereColliderComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;


		SphereColliderComponent(Actor* owner);
	
		void Initialize(const float radius);
		void InitializeFromModel(StaticModelComponent* staticModel);

		void Start() override;
		void Update(float /*deltaTime*/) override {}

		void OnInspectorGUI(GameContext& gameContext) override;
		void SyncColliderState() override;
		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;

		float GetRadius() const { return m_radius; }

		DirectX::BoundingSphere GetWorldSphere() const { return m_worldSphere; }
		bool TryGetWorldBounds(DirectX::BoundingBox& outBox) const override
		{
			DirectX::BoundingBox::CreateFromSphere(outBox, m_worldSphere);
			return true;
		}

		bool IntersectsFrustum(const DirectX::BoundingFrustum& frustum) const override;

	protected:
		void PopulateShapeView(CollisionShapeView& outView) const override
		{
			outView.sphere.center = m_worldSphere.Center;
			outView.sphere.radius = m_worldSphere.Radius;
		}
	};


}

