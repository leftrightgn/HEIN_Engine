#pragma once
#include "IComponent.h"

namespace HEIN
{
	class TransformComponent;

	// Handles physical forces, integrating acceleration and velocity.
	// Essential for the kinematic separation of Solid Pushboxes.
	class RigidBodyComponent : public IComponent
	{
	private:
		
		TransformComponent* m_transform;

		DirectX::SimpleMath::Vector3 m_velocity;
		DirectX::SimpleMath::Vector3 m_acceleration;

		float m_mass;
		bool m_useGravity;
		bool m_isKinematic;
		bool m_isGrounded = false;

		// Ground snapping and slope adherence settings
		bool m_needsInitialSnap = true;
		bool m_allowDistanceCulling = false;
		float m_groundSnapOffset = 0.5f;
		float m_groundHoverOffset = 0.0f;
		float m_gravityScale = 1.0f;
		float m_maxStepDownHeight = 2.5f;
		float m_minWalkableSlopeNormalY = 0.45f;
	public:
		std::string GetComponentName() const override { return "RigidBodyComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		// Getter and setter for the snapping 
		bool NeedsInitialSnap() const { return m_needsInitialSnap; }
		void SetNeedsInitialSnap(bool needsSnap) { m_needsInitialSnap = needsSnap; }

		// PURPOSE: Uses an exaggerated gravity scale (architected as -98.0 m/s^2 conceptually) 
		// to enforce snappy, fast-paced action combat without floaty jump physics.
		// INTENT: Ensures that when actors become airborne, they return to the ground rapidly,
		// maintaining the high-intensity tempo of the game's combat mechanics.
		static constexpr float GRAVITY_FORCE = -98.0f;

		friend class PhysicsSystem;
	public:

		RigidBodyComponent(Actor* owner);

		void Initialize(float mass, bool useGravity, bool isKinematic);

		void Start() override;
		void Update(float deltaTime) override;
		void Draw(
			GameContext& /*gameContext*/,
			const DirectX::SimpleMath::Matrix& /*world*/,
			const DirectX::SimpleMath::Matrix& /*view*/,
			const DirectX::SimpleMath::Matrix& /*proj*/
		) override { }

		void AddForce(const DirectX::SimpleMath::Vector3& force);
		void SetVelocity(const DirectX::SimpleMath::Vector3& velocity);
		void SetHorizontalVelocity(const DirectX::SimpleMath::Vector3& velocity);
		DirectX::SimpleMath::Vector3 GetVelocity() const;

		float GetMass() const { return m_mass; }
		void SetMass(float mass) { m_mass = mass; }
		 
		bool isKinematic() const { return m_isKinematic; }
		void SetKinematic(bool isKinematic) { m_isKinematic = isKinematic; }
		bool UsesGravity() const { return m_useGravity; }
		bool IsGrounded() const { return m_isGrounded; }
		void SetGrounded(bool grounded) noexcept { m_isGrounded = grounded; }
		bool AllowsDistanceCulling() const { return m_allowDistanceCulling; }
		void SetAllowDistanceCulling(bool allow) { m_allowDistanceCulling = allow; }
		float GetGroundSnapOffset() const { return m_groundSnapOffset; }
		void SetGroundSnapOffset(float offset) { m_groundSnapOffset = offset; }
		float GetGroundHoverOffset() const { return m_groundHoverOffset; }
		void SetGroundHoverOffset(float offset) { m_groundHoverOffset = offset; }
		float GetGravityScale() const { return m_gravityScale; }
		void SetGravityScale(float scale) { m_gravityScale = (scale >= 0.0f) ? scale : 0.0f; }
		float GetMaxStepDownHeight() const { return m_maxStepDownHeight; }
		void SetMaxStepDownHeight(float height) { m_maxStepDownHeight = (height >= 0.0f) ? height : 0.0f; }
		float GetMinWalkableSlopeNormalY() const { return m_minWalkableSlopeNormalY; }
		void SetMinWalkableSlopeNormalY(float minY) { m_minWalkableSlopeNormalY = (minY < 0.1f) ? 0.1f : ((minY > 1.0f) ? 1.0f : minY); }
	};

}

