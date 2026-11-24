#pragma once
#include "../Animation/AnimationTypes.h"
#include "../Animation/Inertializer.h"
#include "../Animation/IPoseSource.h"
#include "../Animation/PoseBlender.h"
#include "../Common/SkeletonProfile.h"
#include "../Common/StringUtils.h"
#include "IComponent.h"
#include "DirectXTK_Utilities/Animation.h"
#include <map>

namespace HEIN
{
	// Reusable per-bone local rotation offset (degrees) applied on top of a pose layer, scaled by layer weight.
	struct BoneRotationOffset
	{
		HumanoidBone bone = HumanoidBone::RightHand;
		DirectX::SimpleMath::Vector3 rotationDeg = DirectX::SimpleMath::Vector3::Zero;

		bool operator==(const BoneRotationOffset& other) const noexcept
		{
			return bone == other.bone &&
				rotationDeg.x == other.rotationDeg.x &&
				rotationDeg.y == other.rotationDeg.y &&
				rotationDeg.z == other.rotationDeg.z;
		}
		bool operator!=(const BoneRotationOffset& other) const noexcept
		{
			return !(*this == other);
		}
	};

	// Persistent named pose layer blended over base locomotion or combat poses.
	struct PoseLayer
	{
		std::string layerName;
		std::string clipName;
		DX::AnimationSDKMESH* clip = nullptr;
		HumanoidBone splitBone = HumanoidBone::Spine;
		std::string maskName;
		BoneMaskAsset maskAsset;
		bool maskDirty = true;
		bool looping = true;
		bool isAdditive = false;
		bool rotationOnlyChildren = true;
		int priority = 0;
		float currentWeight = 0.0f;
		float targetWeight = 0.0f;
		float blendSpeed = 6.0f;
		double playbackTime = 0.0;
		std::vector<BoneRotationOffset> boneOffsets;
	};

	/// <summary>
	/// Manages skeletal animations, bone matrix palette calculations, and Mixamo SDKMesh rendering.
	/// Executes during Phase C (Transform Cascading & Skeletal Animation) to sync bone transformations
	/// for accurate physics and combat rendering without 1-frame delays.
	/// </summary>
	class SkinnedModelComponent : public IComponent
	{
	private:
		SkeletonProfile m_skeletonProfile;

		// Model And Animation Data 
		DirectX::ModelBone::TransformArray m_drawBones;
		DirectX::ModelBone::TransformArray m_skinBones;
		DirectX::ModelBone::TransformArray m_composedLocalBones;

		// Pre-allocated TRS pose buffers and inertialization state (zero per-frame heap allocs)
		AnimationPose m_basePose;
		AnimationPose m_targetPose;
		AnimationPose m_snapshotPose;
		AnimationPose m_overlayPose;
		AnimationPose m_overlaySnapshotPose;
		AnimationPose m_overlayBlendPose;
		AnimationPose m_additivePose;
		AnimationPose m_additiveRefPose;
		AnimationPose m_additiveDeltaPose;
		AnimationPose m_finalPose;
		Inertializer m_inertializer;
		bool m_useInertialization = true;
		bool m_hasEvaluatedPose = false;
		std::vector<int> m_cachedParentIndices;
		//DX::AnimationSDKMESH m_animation;
		static std::shared_ptr<DirectX::EffectFactory> s_fxFactory;

		static std::unordered_map<std::wstring, std::weak_ptr<DirectX::Model>> s_modelCache;

		std::wstring m_modelPath;
		std::wstring m_textureDir;

		std::shared_ptr<DirectX::Model> m_model;

		std::unordered_map<std::string, std::unique_ptr<DX::AnimationSDKMESH>> m_animations;
		std::unordered_map<std::string, std::wstring> m_animationPaths;
		std::unordered_map<std::string, std::wstring> m_baseAnimationPaths;
		std::vector<DX::AnimationSDKMESH*> m_clipSlots;
		std::vector<std::string> m_clipSlotNames;
		std::unordered_map<std::string, uint16_t> m_clipNameToSlot;
		uint32_t m_animSetVersion = 1;
		std::vector<BoneMaskAsset> m_boneMasks;
		std::unordered_map<std::string, uint16_t> m_maskNameToSlot;
		uint32_t m_maskVersion = 1;
		std::string m_baseAnimSetPath;
		DX::TranslationRetargetMode m_translationRetargetMode = DX::TranslationRetargetMode::Animation;
		std::string m_lastError;

		DX::AnimationSDKMESH* m_currentAnimation = nullptr;
		DX::AnimationSDKMESH* m_targetAnimation = nullptr;

		DX::AnimationSDKMESH* m_overlayAnimation = nullptr;
		std::string m_overlayAnimationName;
		HumanoidBone m_overlaySplitBone = HumanoidBone::Spine;
		BoneMaskAsset m_overlayMaskAsset;
		bool m_overlayMaskDirty = true;
		bool m_overlayActive = false;
		bool m_overlayHasBlend = false;
		bool m_hasComposedLocalBones = false;
		float m_overlayWeight = 0.0f;
		float m_overlayBlendTimer = 0.0f;
		float m_overlayBlendDuration = 0.15f;

		DX::AnimationSDKMESH* m_additiveAnimation = nullptr;
		std::string m_additiveAnimationName;
		MaskHandle m_additiveMaskHandle;
		float m_additiveWeight = 0.0f;
		bool m_additiveRotationOnlyChildren = true;

		std::string m_animPrefix;
		std::vector<PoseLayer> m_poseLayers;
		AnimationPose m_poseLayerSamplePose;
		AnimationPose m_poseLayerRefPose;
		AnimationPose m_poseLayerDeltaPose;

		bool m_isVisible = true;
		bool m_isBlending = false;
		bool m_blendFromSnapshot = false;
		float m_blendTimer = 0.0f;
		float m_blendDuration = 0.0f;
		
		bool m_needsReload = false;

		// Ghost / Transparency Effect Parameters
		bool m_isGhostMode = false;
		DirectX::SimpleMath::Vector4 m_ghostColor = DirectX::SimpleMath::Vector4(0.25f, 0.75f, 1.0f, 0.4f);
		float m_ghostRimPower = 3.0f;
		float m_ghostRimIntensity = 2.0f;
		float m_ghostTime = 0.0f;

		// Hit Flash Effect (triggered by HealthComponent when damage is taken)
		DirectX::SimpleMath::Vector4 m_hitFlashColor = DirectX::SimpleMath::Vector4(1.0f, 0.1f, 0.1f, 0.8f);
		float m_hitFlashDuration = 0.15f;
		float m_hitFlashTimer = 0.0f;

		// Root Motion Settings & State
		bool m_enableRootMotion = false;
		bool m_rootMotionExtractY = false;
		std::wstring m_rootBoneName = L"";
		bool m_hasActiveRootMotion = false;
		DirectX::SimpleMath::Vector3 m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_initialRootTranslation = DirectX::SimpleMath::Vector3::Zero;
		float m_rootBoneLocalDeltaY = 0.0f;
		bool m_hasPrevRootTranslation = false;
		double m_prevAnimTime = 0.0;
		float m_rootMotionMinSpeed = 0.5f;
		bool m_allowRootXZInertialize = false;
		bool m_isLockingRootXZ = false;

		// Target animation root motion tracking during crossfades
		DirectX::SimpleMath::Vector3 m_targetInitialRootTranslation = DirectX::SimpleMath::Vector3::Zero;
		bool m_targetHasPrevRootTranslation = false;
		double m_targetPrevAnimTime = 0.0;

		bool ShouldLockAndExtractRootMotion(const DX::AnimationSDKMESH* anim) const;

		DirectX::SimpleMath::Vector3 ExtractClipRootMotionDelta(
			DX::AnimationSDKMESH* anim,
			int rootIdx,
			double& inOutPrevTime,
			bool& inOutHasPrev
		);

		void LockRootBoneTRS(
			AnimationPose& pose,
			int rootIdx,
			const DirectX::SimpleMath::Vector3& initialPos
		);

		void ApplyRootMotionDeltaToWorld(const DirectX::SimpleMath::Vector3& localDelta, float deltaTime);

		struct SkinnedPartComputeResources
		{
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> bindPoseSRV;
			Microsoft::WRL::ComPtr<ID3D11Buffer> outputVB;
			Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> outputUAV;
			uint32_t vertexCount = 0;
		};

		Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout; // For CustomSkinned_VS.hlsl
		std::map<void*, Microsoft::WRL::ComPtr<ID3D11InputLayout>> m_staticInputLayouts; // For non-skinned parts (uses void* to avoid missing includes)
		std::map<void*, SkinnedPartComputeResources> m_skinnedPartResources;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbMatrices;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbLighting;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbSkinning;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbStaticMatrices;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;
		bool m_useComputeSkinning = true;
		bool m_skinningDirty = true;

		void InitializeComputeSkinningResources(ID3D11Device* device, ID3D11DeviceContext* context);
		void PopulateMeshBonePalette(const DirectX::ModelMesh& mesh, DirectX::XMMATRIX* outBones) const;
		const SkinnedPartComputeResources* FindComputePartResources(const DirectX::ModelMeshPart& part) const;
		void BindPreSkinnedOutputBuffer(ID3D11DeviceContext* context, const SkinnedPartComputeResources& res, const DirectX::ModelMeshPart& part) const;
		void LoadAnimationInternal(const std::string& name, const wchar_t* animPath, bool isBaseSetClip);
		void ReloadAllAnimations();
		void RebuildClipSlots();
		void ResizePoseBuffers(size_t boneCount);
		void CaptureFinalPoseSnapshot(AnimationPose& outPose) const;
		void CrossfadeAnimationInternal(DX::AnimationSDKMESH* requestedAnim, float duration, bool forceRestart);
		DX::AnimationSDKMESH* FindAnimationWithPrefix(const std::string& name, std::string* outResolvedName = nullptr) const;
		void BuildSubtreeMaskAsset(HumanoidBone splitBone, const std::string& maskAssetName, BoneMaskAsset& outMask) const;

	public:
		static void PruneModelCache();
		
		SkinnedModelComponent(Actor* owner);

		void Initialize(
			GameContext& gameContext, 
			const wchar_t* modelPath, 
			const wchar_t* textureDir
		);

		void Update(float deltaTime) override;

		void DispatchSkinning(GameContext& gameContext);

		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world, 
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;

		void DrawDepthOnly(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;

		void DrawShadow(
			GameContext& gameContext, 
			const DirectX::SimpleMath::Matrix& lightViewProj
		) override;

		bool IsComputeSkinningEnabled() const noexcept { return m_useComputeSkinning; }
		void SetComputeSkinningEnabled(bool enabled) noexcept { m_useComputeSkinning = enabled; m_skinningDirty = true; }

		DirectX::SimpleMath::Vector3 GetBoneWorldPosition(
			const wchar_t* boneName,
			const DirectX::SimpleMath::Matrix& actorWorldMatrix
		);
		DirectX::SimpleMath::Vector3 GetBoneWorldPosition(
			HumanoidBone bone,
			const DirectX::SimpleMath::Matrix& actorWorldMatrix
		);

		const SkeletonProfile& GetSkeletonProfile() const { return m_skeletonProfile; }
		void SetSkeletonProfile(const SkeletonProfile& profile)
		{
			m_skeletonProfile = profile;
			m_overlayMaskDirty = true;
		}
		DirectX::SimpleMath::Vector3 GetBoneWorldPosition(
			const int boneNum,
			const DirectX::SimpleMath::Matrix& actorWorldMatrix
		);

		DirectX::SimpleMath::Matrix GetBoneWorldMatrix(
			const wchar_t* boneName,
			const DirectX::SimpleMath::Matrix& actorWorldMatrix
		);

		DirectX::SimpleMath::Matrix GetBoneWorldMatrix(
			const int boneNum,
			const DirectX::SimpleMath::Matrix& actorWorldMatrix
		);

		std::string GetComponentName() const override { return "SkinnedModelComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void InitializeAfterDeserialize(GameContext& gameContext) override;

		void OnInspectorGUI(GameContext& gameContext) override;

		int GetBoneIndex(const std::wstring boneName);
		int GetBoneIndexConst(const std::wstring& boneName) const;

		void LoadAnimation(const std::string& name, const wchar_t* animPath);
		void RemoveAnimation(const std::string& name);
		const std::string& GetBaseAnimSetPath() const noexcept { return m_baseAnimSetPath; }
		void SetBaseAnimSetPath(const std::string& path);
		DX::TranslationRetargetMode GetTranslationRetargetMode() const noexcept { return m_translationRetargetMode; }
		void SetTranslationRetargetMode(DX::TranslationRetargetMode mode);
		void LoadBaseAnimSet(const std::string& animSetPath);
		void ChangeAnimation(const std::string& name);
		void CrossfadeAnimation(const std::string& name, float duration, bool forceRestart = false);
		void CrossfadeAnimation(ClipHandle handle, float duration, bool forceRestart = false);
		void ApplyPoseSourceCommand(const PoseSourceCommand& command);
		ClipHandle GetClipHandle(const std::string& name) const;
		std::string GetClipName(ClipHandle handle) const;
		ClipHandle GetCurrentClipHandle() const;
		float GetClipDuration(ClipHandle handle) const;
		bool SampleClipLocalTRS(ClipHandle handle, double time, bool looping, AnimationPose& outPose) const;
		bool GetClipRootTranslationAtTime(ClipHandle handle, double time, DirectX::SimpleMath::Vector3& outPos) const;
		const AnimationPose& GetCurrentFinalPose() const noexcept { return m_finalPose; }
		const std::vector<int>& GetParentBoneIndices() const noexcept { return m_cachedParentIndices; }
		bool HasEvaluatedPose() const noexcept { return m_hasEvaluatedPose; }
		uint32_t GetAnimSetVersion() const noexcept { return m_animSetVersion; }
		MaskHandle RegisterBoneMask(const std::string& name, const BoneMaskAsset& mask);
		MaskHandle RegisterSubtreeBoneMask(const std::string& name, int rootBoneIndex, float weight = 1.0f);
		MaskHandle GetMaskHandle(const std::string& name) const;
		const BoneMaskAsset* ResolveBoneMask(MaskHandle handle) const;
		bool IsInertializationEnabled() const noexcept { return m_useInertialization; }
		void SetUseInertialization(bool enable);
		void ResetInertializer() { m_inertializer.Reset(); }
		void SetOverlayAnimation(
			const std::string& name,
			float blendDuration,
			bool looping = true,
			HumanoidBone splitBone = HumanoidBone::Spine,
			bool forceRestart = false
		);
		void ClearOverlayAnimation(float blendDuration = 0.15f);
		void SetAdditiveAnimation(
			const std::string& name,
			float weight,
			bool looping = true,
			const std::string& maskName = "",
			bool rotationOnlyChildren = true
		);
		void ClearAdditiveAnimation();
		void SetAnimPrefix(const std::string& prefix);
		const std::string& GetAnimPrefix() const noexcept { return m_animPrefix; }
		void SetPoseLayer(
			const std::string& layerName,
			const std::string& clipName,
			float targetWeight,
			float blendDuration = 0.18f,
			bool looping = true,
			HumanoidBone splitBone = HumanoidBone::Spine,
			int priority = 0,
			bool isAdditive = false,
			bool forceRestart = false,
			const std::string& maskName = "",
			bool rotationOnlyChildren = true
		);
		void ClearPoseLayer(const std::string& layerName, float blendDuration = 0.18f);
		void SetPoseLayerWeight(const std::string& layerName, float targetWeight, float blendDuration = 0.15f);
		void SetPoseLayerBoneOffsets(const std::string& layerName, const std::vector<BoneRotationOffset>& offsets);
		bool HasActivePoseLayer(const std::string& layerName) const;
		float GetPoseLayerNormalizedTime(const std::string& layerName) const;
		bool IsPoseLayerFinished(const std::string& layerName) const;
		void RebuildOverlayMask(HumanoidBone splitBone = HumanoidBone::Spine);
		bool IsOverlayActive() const { return m_overlayActive || m_overlayWeight > 0.001f; }
		const std::string& GetOverlayAnimationName() const { return m_overlayAnimationName; }
		float GetAnimationDuration(const std::string& name) const;
		bool HasAnimation(const std::string& name) const;
		bool IsAnimationFinished() const
		{
			if (!m_currentAnimation) return true;
			if (m_currentAnimation->IsLooping()) return false;
			return m_currentAnimation->GetAnimTime() >= (m_currentAnimation->GetEndTime() - 0.001);
		}
		float GetCurrentAnimationTime() const
		{
			return m_currentAnimation ? static_cast<float>(m_currentAnimation->GetAnimTime()) : 0.0f;
		}
		float GetCurrentAnimationDuration() const
		{
			return m_currentAnimation ? static_cast<float>(m_currentAnimation->GetEndTime()) : 0.0f;
		}
		bool IsCurrentAnimationLooping() const
		{
			return m_currentAnimation ? m_currentAnimation->IsLooping() : false;
		}

		void SetVisible(bool visible)
		{
			if (!m_isVisible && visible)
			{
				m_inertializer.Reset();
				m_skinningDirty = true;
			}
			m_isVisible = visible;
		}
		bool IsVisible() const { return m_isVisible; }

		// Ghost Effect API
		void SetGhostMode(bool enable) { m_isGhostMode = enable; }
		bool IsGhostMode() const { return m_isGhostMode; }
		void SetGhostColor(const DirectX::SimpleMath::Vector4& col) { m_ghostColor = col; }
		const DirectX::SimpleMath::Vector4& GetGhostColor() const { return m_ghostColor; }
		void SetGhostRim(float power, float intensity) { m_ghostRimPower = power; m_ghostRimIntensity = intensity; }
		float GetGhostRimPower() const { return m_ghostRimPower; }
		float GetGhostRimIntensity() const { return m_ghostRimIntensity; }

		// Hit Flash API: tints the model with color (a = strength) and fades out over duration seconds
		void TriggerHitFlash(const DirectX::SimpleMath::Vector4& color, float duration)
		{
			m_hitFlashColor = color;
			m_hitFlashDuration = (duration > 0.001f) ? duration : 0.001f;
			m_hitFlashTimer = m_hitFlashDuration;
		}
		bool IsHitFlashing() const { return m_hitFlashTimer > 0.0f; }

		// Root Motion API
		bool IsRootMotionEnabled() const { return m_enableRootMotion; }
		void SetEnableRootMotion(bool enable)
		{
			m_enableRootMotion = enable;
			ResetRootMotionTracking();
		}

		bool IsRootMotionExtractY() const { return m_rootMotionExtractY; }
		void SetRootMotionExtractY(bool extractY) { m_rootMotionExtractY = extractY; }

		float GetRootMotionMinSpeed() const noexcept { return m_rootMotionMinSpeed; }
		void SetRootMotionMinSpeed(float minSpeed) noexcept { m_rootMotionMinSpeed = (minSpeed > 0.0f) ? minSpeed : 0.0f; }

		const std::wstring& GetRootBoneName() const { return m_rootBoneName; }
		void SetRootBoneName(const std::wstring& name) { m_rootBoneName = name; }

		bool HasActiveRootMotion() const { return m_enableRootMotion && m_hasActiveRootMotion; }
		bool IsCurrentClipRootMotionDriven() const;
		DirectX::SimpleMath::Vector3 GetRootMotionDelta() const { return m_rootMotionDelta; }
		DirectX::SimpleMath::Vector3 GetRootMotionVelocity() const { return m_rootMotionVelocity; }
		float GetRootBoneLocalDeltaY() const { return m_rootBoneLocalDeltaY; }
		int GetRootBoneIndex() const;

		void ResetRootMotionTracking()
		{
			m_hasPrevRootTranslation = false;
			m_targetHasPrevRootTranslation = false;
			m_prevAnimTime = 0.0;
			m_targetPrevAnimTime = 0.0;
			m_hasActiveRootMotion = false;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
			m_rootBoneLocalDeltaY = 0.0f;
			m_allowRootXZInertialize = false;
			m_isLockingRootXZ = false;
		}
		const DirectX::SimpleMath::Matrix* GetCurrentLocalBones() const
		{
			if (m_hasComposedLocalBones)
			{
				return reinterpret_cast<const DirectX::SimpleMath::Matrix*>(m_composedLocalBones.get());
			}
			if (m_currentAnimation)
			{
				return reinterpret_cast<const DirectX::SimpleMath::Matrix*>(m_currentAnimation->GetLocalBones());
			}
			return nullptr;
		}

		size_t GetBoneCount() const { return m_model ? m_model->bones.size() : 0; }

		std::string GetBoneName(int index) const
		{
			if (!m_model || index < 0 || index >= m_model->bones.size()) return "Unknown";
			return StringUtils::ToString(m_model->bones[index].name);
		}

		int GetParentBoneIndex(int index) const
		{
			if (!m_model || index < 0 || index >= m_model->bones.size()) return -1;
			return m_model->bones[index].parentIndex;
		}

		DirectX::SimpleMath::Matrix GetBindPoseLocalMatrix(int index) const
		{
			if (!m_model || index < 0 || index >= m_model->bones.size()) return DirectX::SimpleMath::Matrix::Identity;
			return m_model->boneMatrices[index];
		}

		void OverrideBones(const DirectX::SimpleMath::Matrix* localBones);

		const DirectX::BoundingSphere& GetLocalBoundingSphere() const noexcept { return m_localBounds; }
		DirectX::BoundingSphere GetWorldBoundingSphere(const DirectX::SimpleMath::Matrix& world) const noexcept
		{
			DirectX::BoundingSphere worldSphere;
			m_localBounds.Transform(worldSphere, world);
			return worldSphere;
		}

	private:
		DirectX::BoundingSphere m_localBounds{ DirectX::SimpleMath::Vector3::Zero, 3.0f };
	};
}
