#pragma once
#include "Common/SkeletonProfile.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/IComponent.h"
#include "DebugingTools/IGizmoEditable.h"
#include "System/ColliderPrimitives.h"
#include <cstdint>
#include <string>
#include <vector>

namespace HEIN
{
	class IBonePoseProvider;

	enum class BoneBindMode
	{
		SingleBone = 0,
		TwoBoneSpan = 1
	};

	enum class BoneReferenceMode
	{
		Humanoid = 0,
		RawBoneName = 1
	};

	// Pure data descriptor and world-space cache for a single bone-attached collider
	struct BoneColliderEntry
	{
		std::wstring tag = L"BoneCollider";
		BoneBindMode bindMode = BoneBindMode::TwoBoneSpan;
		BoneReferenceMode refMode = BoneReferenceMode::Humanoid;
		HumanoidBone humanoidBoneA = HumanoidBone::Spine2;
		HumanoidBone humanoidBoneB = HumanoidBone::Hips;
		std::wstring boneAName;
		std::wstring boneBName;
		int cachedBoneAIndex = -1;
		int cachedBoneBIndex = -1;

		ColliderShape shape = ColliderShape::Capsule;
		float radius = 1.0f;
		float height = 1.0f;
		float spanHeightScale = 1.0f;
		DirectX::SimpleMath::Vector3 extents = DirectX::SimpleMath::Vector3(0.5f, 0.5f, 0.5f);
		DirectX::SimpleMath::Vector3 localOffset = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 localRotationEuler = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Quaternion localRotation = DirectX::SimpleMath::Quaternion::Identity;

		bool enabled = true;
		bool isTrigger = true;
		uint32_t layer = CollisionLayer::Layer_Default;
		uint32_t mask = CollisionLayer::Layer_All;
		ContactAudioState contactAudio;
		ColliderRuntimeModifier runtimeModifier;

		// World-space cache populated once per frame by SkeletalColliderSystem
		bool worldValid = false;
		bool isCollidingThisFrame = false;
		DirectX::SimpleMath::Matrix boneBasisMatrix = DirectX::SimpleMath::Matrix::Identity;
		DirectX::SimpleMath::Matrix worldMatrix = DirectX::SimpleMath::Matrix::Identity;
		DirectX::SimpleMath::Vector3 worldRight = DirectX::SimpleMath::Vector3::Right;
		DirectX::SimpleMath::Vector3 worldUp = DirectX::SimpleMath::Vector3::Up;
		DirectX::SimpleMath::Vector3 worldForward = DirectX::SimpleMath::Vector3::Backward;
		float effectiveRadius = 1.0f;
		float effectiveHeight = 1.0f;
		CapsulePrimitive worldCapsule;
		SpherePrimitive worldSphere;
		OBBPrimitive worldOBB;
		DirectX::BoundingBox worldBounds;
	};

	// Consolidates all bone-linked hitboxes of an actor into one data-oriented component
	class SkeletalColliderComponent : public IComponent, public ICollisionShapeProvider, public IGizmoEditable
	{
	private:
		std::vector<BoneColliderEntry> m_entries;
		std::string m_rigPresetPath;
		uint32_t m_defaultLayer = CollisionLayer::Layer_Default;
		uint32_t m_defaultMask = CollisionLayer::Layer_All;
		bool m_defaultIsTrigger = true;
		const IBonePoseProvider* m_cachedPoseProvider = nullptr;
		uint32_t m_cachedModelVersion = 0u;
		bool m_boneCacheDirty = true;
		int m_selectedEntryIndex = 0;

		const IBonePoseProvider* FindOwnerPoseProvider() const;
		void SyncEntryEulerToQuaternion(BoneColliderEntry& entry);

	public:
		SkeletalColliderComponent(Actor* owner);
		std::string GetComponentName() const override { return "SkeletalColliderComponent"; }

		void Update(float /*deltaTime*/) override {}
		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;

		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;
		void DrawGizmo(
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			int operation,
			int mode
		) override;

		// ICollisionShapeProvider
		void ResetFrameCollisionFlags() override;
		void CollectCollisionShapes(
			bool isStaticActorBase,
			float deltaTime,
			std::vector<CollisionShapeView>& outShapes
		) override;
		bool IntersectsAnyFrustum(const DirectX::BoundingFrustum& frustum) const override;
		void CollectColliderTags(std::vector<std::string>& outTags) const override;
		bool TryGetBaseCapsuleMetrics(
			const std::wstring& tag,
			float& outHeight,
			float& outRadius
		) const override;
		bool ApplyRuntimeModifierByTag(const std::wstring& tag, const ColliderRuntimeModifier& mod) override;
		void ClearRuntimeModifiers() override;

		// Presets and file I/O
		void PopulateHumanoidPreset(uint32_t layer, uint32_t mask, bool isTrigger = true, bool upperBodyOnly = false);
		bool SaveRigPresetToFile(const std::string& path) const;
		bool LoadRigPresetFromFile(const std::string& path);

		// Data accessors for SkeletalColliderSystem
		std::vector<BoneColliderEntry>& GetEntries() noexcept { return m_entries; }
		const std::vector<BoneColliderEntry>& GetEntries() const noexcept { return m_entries; }
		void InvalidateBoneCache() noexcept { m_boneCacheDirty = true; }
		bool IsBoneCacheDirty() const noexcept { return m_boneCacheDirty; }
		const IBonePoseProvider* GetCachedPoseProvider() const noexcept { return m_cachedPoseProvider; }
		uint32_t GetCachedModelVersion() const noexcept { return m_cachedModelVersion; }
		void MarkBoneCacheSynced(const IBonePoseProvider* poseProvider, uint32_t modelVersion) noexcept
		{
			m_cachedPoseProvider = poseProvider;
			m_cachedModelVersion = modelVersion;
			m_boneCacheDirty = false;
		}
	};
}
