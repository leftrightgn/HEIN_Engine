#pragma once
#include "Components/IComponent.h"
#include <functional>
#include "DebugingTools/IGizmoEditable.h"
#include "System/ColliderPrimitives.h"
#include <cstdint>
#include <string>

namespace HEIN
{
	// Collision Filtering Layers(using BitWise Shifts)
	namespace CollisionLayer 
	{
		constexpr uint32_t Layer_None = 0;
		constexpr uint32_t Layer_Default = 1 << 0;
		constexpr uint32_t Layer_Environment = 1 << 1;
		constexpr uint32_t Layer_Player = 1 << 2;
		constexpr uint32_t Layer_Enemy = 1 << 3;
		constexpr uint32_t Layer_PlayerWeapon = 1 << 4;
		constexpr uint32_t Layer_EnemyWeapon = 1 << 5;
		constexpr uint32_t Layer_Ground = 1 << 6;
		constexpr uint32_t Layer_Wall = 1 << 7;
		constexpr uint32_t Layer_All = ~0u; // Everything all Set to 1
	};

	class SkinnedModelComponent;
	class TransformComponent;
	enum class ColliderDebugVisualState;

	class ColliderComponent : public IComponent, public ICollisionShapeProvider, public IGizmoEditable
	{
	protected:
		
		DirectX::SimpleMath::Vector3 m_offset;
		DirectX::SimpleMath::Vector3 m_rotationEuler;
		DirectX::SimpleMath::Quaternion m_rotationOffset;
		ColliderShape m_shape;
		bool m_isTrigger;
		bool m_isEnabled = true;

		TransformComponent* m_transform = nullptr;
		
		DirectX::SimpleMath::Matrix m_manualMatrix;
		bool m_useManualMatrix = false;
		bool m_isCollidingThisFrame = false;

		std::wstring m_colliderTag = L"";

		uint32_t m_layer = CollisionLayer::Layer_Default;
		uint32_t m_mask = CollisionLayer::Layer_All;

		ContactAudioState m_contactAudio;
		ColliderRuntimeModifier m_runtimeModifier;

	public:
		std::string GetComponentName() const override { return "ColliderComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;

		ColliderComponent(Actor* owner, ColliderShape shape);
		virtual ~ColliderComponent() = default;

		void Start() override;
		void Update(float /*deltaTime*/) override {}

		void OnInspectorGUI(GameContext& gameContext) override;
		void DrawGizmo(
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			int operation,
			int mode
		) override;

		virtual void SyncColliderState() = 0;

		virtual void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override = 0;

		void SetManualMatrix(const DirectX::SimpleMath::Matrix& matirx)
		{
			m_manualMatrix = matirx;
			m_useManualMatrix = true;
		}

		ColliderShape GetShape() { return m_shape; }
		void SetTrigger(bool active) { m_isTrigger = active; }
		bool IsTrigger() const { return m_isTrigger; }
		void SetEnabled(bool enabled) { m_isEnabled = enabled; }
		bool IsEnabled() const { return m_isEnabled; }
		bool IsEffectivelyEnabled() const noexcept
		{
			return m_isEnabled && (!m_runtimeModifier.hasOverride || m_runtimeModifier.enabled);
		}
		ColliderDebugVisualState EvaluateDebugVisualState() const;
		DirectX::SimpleMath::Color ResolveDebugColor(const GameContext& gameContext) const;
		void SetOffset(const DirectX::SimpleMath::Vector3& offset) { m_offset = offset; }
		DirectX::SimpleMath::Vector3 GetOffset() const { return m_offset; }
		void SetRotationOffset(const DirectX::SimpleMath::Vector3& rotation)
		{
			m_rotationEuler = rotation;
			m_rotationOffset = DirectX::SimpleMath::Quaternion::CreateFromYawPitchRoll(
				rotation.y,
				rotation.x,
				rotation.z
			);
			m_rotationOffset.Normalize();
		}
		DirectX::SimpleMath::Vector3 GetRotationOffset() const { return m_rotationEuler; }

		std::wstring GetColliderTag() const { return m_colliderTag; }
		void SetColliderTag(std::wstring tag) { m_colliderTag = tag; }

		void SetCollidingThisFrame(bool isColliding) { m_isCollidingThisFrame = isColliding; }
		bool IsCollidingThisFrame() const { return m_isCollidingThisFrame; }

		void SetCollisionLayer(uint32_t layer) { m_layer = layer; }
		uint32_t GetCollisionLayer() const  { return m_layer; }

		void SetCollisionMask(uint32_t mask) { m_mask = mask; }
		uint32_t GetCollisionMask() const { return m_mask; }

		void SetContactSoundCue(const std::string& cue) { m_contactAudio.cue = cue; }
		const std::string& GetContactSoundCue() const { return m_contactAudio.cue; }

		void SetContactSoundLayerMask(uint32_t mask) { m_contactAudio.layerMask = mask; }
		uint32_t GetContactSoundLayerMask() const { return m_contactAudio.layerMask; }

		void SetContactSoundCooldown(float cooldown) { m_contactAudio.cooldown = cooldown; }
		float GetContactSoundCooldown() const { return m_contactAudio.cooldown; }

		void SetRequireOwnerMovementForContactSound(bool requireMove) { m_contactAudio.requireOwnerMovement = requireMove; }
		bool RequiresOwnerMovementForContactSound() const { return m_contactAudio.requireOwnerMovement; }

		void TickContactSoundTimer(float deltaTime) { m_contactAudio.Tick(deltaTime); }
		bool IsContactSoundReady() const { return m_contactAudio.IsReady(); }
		void ResetContactSoundTimer() { m_contactAudio.ResetTimer(); }

		bool IsGround() const
		{
			if (m_colliderTag == L"Wall" || (m_layer & CollisionLayer::Layer_Wall) != 0) return false;
			if (m_colliderTag == L"Ground" || (m_layer & CollisionLayer::Layer_Ground) != 0) return true;
			return (m_layer & CollisionLayer::Layer_Environment) != 0;
		}

		bool IsWall() const
		{
			if (m_colliderTag == L"Wall" || (m_layer & CollisionLayer::Layer_Wall) != 0) return true;
			return false;
		}

		DirectX::SimpleMath::Matrix GetCalculateWorldMatrix() { return CalculateWorldMatrix(); }

		virtual bool TryGetWorldBounds(DirectX::BoundingBox& /*outBox*/) const { return false; }
		virtual bool IntersectsFrustum(const DirectX::BoundingFrustum& /*frustum*/) const { return true; }
		virtual void ReleaseDebugResources() {}

		// Optional game-layer hook so collider debug colors reflect gameplay state (e.g., i-frames or inactive hitboxes) without engine-to-game coupling.
		using DebugStateResolver = std::function<bool(Actor* owner, ColliderDebugVisualState& outState)>;
		static void SetDebugStateResolver(DebugStateResolver resolver);
		static bool ResolveOwnerDebugVisualState(Actor* owner, ColliderDebugVisualState& outState);

		void FillCollisionShapeView(CollisionShapeView& outView) const
		{
			outView.shape = m_shape;
			outView.colliderTag = &m_colliderTag;
			PopulateShapeView(outView);
		}

		// ICollisionShapeProvider
		void ResetFrameCollisionFlags() override { m_isCollidingThisFrame = false; }
		void CollectCollisionShapes(
			bool isStaticActorBase,
			float deltaTime,
			std::vector<CollisionShapeView>& outShapes
		) override;
		bool IntersectsAnyFrustum(const DirectX::BoundingFrustum& frustum) const override { return IntersectsFrustum(frustum); }
		void CollectColliderTags(std::vector<std::string>& outTags) const override;
		bool TryGetBaseCapsuleMetrics(
			const std::wstring& /*tag*/,
			float& /*outHeight*/,
			float& /*outRadius*/
		) const override
		{
			return false;
		}
		bool ApplyRuntimeModifierByTag(const std::wstring& tag, const ColliderRuntimeModifier& mod) override;
		void ClearRuntimeModifiers() override { m_runtimeModifier = {}; }

	protected:
		virtual void PopulateShapeView(CollisionShapeView& /*outView*/) const {}
		DirectX::SimpleMath::Matrix CalculateWorldMatrix();
	};
}
