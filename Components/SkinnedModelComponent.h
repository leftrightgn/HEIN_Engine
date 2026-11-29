#pragma once
#include "../Animation/AnimationTypes.h"
#include "../Animation/PoseBlender.h"
#include "../Animation/StancePoseProfile.h"
#include "../Common/IBonePoseProvider.h"
#include "../Common/SkeletonProfile.h"
#include "../Common/StringUtils.h"
#include "IComponent.h"
#include "DirectXTK_Utilities/Animation.h"
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace HEIN
{
	// Temporary container holding legacy animation JSON properties on SkinnedModelComponent
	// so older scene files auto-migrate cleanly into AnimatorComponent on load.
	struct LegacySkinnedAnimationImport
	{
		bool hasLegacyData = false;
		std::string baseAnimSetPath;
		std::unordered_map<std::string, std::wstring> animationPaths;
		bool enableRootMotion = false;
		bool rootMotionExtractY = false;
		float rootMotionMinSpeed = 0.5f;
		std::wstring rootBoneName;
		bool useInertialization = true;
		std::string animPrefix;
		DX::TranslationRetargetMode translationRetargetMode = DX::TranslationRetargetMode::Animation;
	};

	// CPU-side backup of bone matrices so the editor studio viewport can preview poses without corrupting the live scene.
	struct BonePoseSnapshot
	{
		std::vector<DirectX::SimpleMath::Matrix> composedLocal;
		std::vector<DirectX::SimpleMath::Matrix> draw;
		std::vector<DirectX::SimpleMath::Matrix> skin;
		bool hasComposed = false;
	};

	/// <summary>
	/// Pure skeletal mesh skinning and D3D11 rendering component.
	/// Receives evaluated local TRS poses from AnimatorComponent (and optional post-eval Foot IK overrides),
	/// updates bone matrix palettes, dispatches GPU skinning, and draws Mixamo SDKMesh geometry.
	/// </summary>
	class SkinnedModelComponent : public IComponent, public IBonePoseProvider
	{
	private:
		SkeletonProfile m_skeletonProfile;
		SkeletonPreset m_skeletonPreset = SkeletonPreset::Auto;

		DirectX::ModelBone::TransformArray m_drawBones;
		DirectX::ModelBone::TransformArray m_skinBones;
		DirectX::ModelBone::TransformArray m_composedLocalBones;
		bool m_hasComposedLocalBones = false;
		std::vector<int> m_cachedParentIndices;

		static std::shared_ptr<DirectX::EffectFactory> s_fxFactory;
		static std::unordered_map<std::wstring, std::weak_ptr<DirectX::Model>> s_modelCache;

		std::wstring m_modelPath;
		std::wstring m_textureDir;
		std::shared_ptr<DirectX::Model> m_model;
		uint32_t m_modelVersion = 0;
		std::string m_lastError;

		bool m_isVisible = true;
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

		LegacySkinnedAnimationImport m_legacyAnimImport;

		struct SkinnedComputeStream
		{
			const DirectX::ModelMesh* mesh = nullptr;
			ID3D11Buffer* sourceVB = nullptr;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> bindPoseSRV;
			Microsoft::WRL::ComPtr<ID3D11Buffer> outputVB;
			Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> outputUAV;
			uint32_t vertexCount = 0;
		};

		struct CachedMeshPartBinding
		{
			const DirectX::ModelMesh* mesh = nullptr;
			DirectX::ModelMeshPart* part = nullptr;
			int computeStreamIndex = -1;
			bool isSkinned = false;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> diffuseSRV;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> normalSRV;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> specularSRV;
		};

		Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout;
		std::map<void*, Microsoft::WRL::ComPtr<ID3D11InputLayout>> m_staticInputLayouts;
		std::vector<SkinnedComputeStream> m_computeStreams;
		std::vector<CachedMeshPartBinding> m_cachedPartBindings;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbMatrices;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbBonePalette;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbLighting;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbSkinning;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbStaticMatrices;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerState;
		bool m_useComputeSkinning = true;
		bool m_skinningDirty = true;

		DirectX::BoundingSphere m_localBounds{ DirectX::SimpleMath::Vector3::Zero, 3.0f };

		void InitializeComputeSkinningResources(ID3D11Device* device, ID3D11DeviceContext* context);
		void BuildCachedPartBindings(ID3D11Device* device);
		void PopulateMeshBonePalette(const DirectX::ModelMesh& mesh, DirectX::XMMATRIX* outBones) const;
		void BindPreSkinnedOutputBuffer(ID3D11DeviceContext* context, const SkinnedComputeStream& stream, const DirectX::ModelMeshPart& part) const;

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

		DirectX::Model* GetModel() const noexcept { return m_model.get(); }
		uint32_t GetModelVersion() const noexcept { return m_modelVersion; }
		const std::wstring& GetModelPath() const noexcept { return m_modelPath; }
		const std::wstring& GetTextureDir() const noexcept { return m_textureDir; }

		DirectX::SimpleMath::Vector3 GetBoneWorldPosition(
			const wchar_t* boneName,
			const DirectX::SimpleMath::Matrix& actorWorldMatrix
		);
		DirectX::SimpleMath::Vector3 GetBoneWorldPosition(
			HumanoidBone bone,
			const DirectX::SimpleMath::Matrix& actorWorldMatrix
		);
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

		bool IsPoseProviderActive() const noexcept override { return m_isVisible && (m_model != nullptr); }
		uint32_t GetPoseModelVersion() const noexcept override { return m_modelVersion; }
		size_t GetPoseBoneCount() const override { return GetBoneCount(); }
		std::string GetPoseBoneName(int index) const override { return GetBoneName(index); }
		int FindPoseBoneIndex(const std::wstring& boneName) const override { return GetBoneIndexConst(boneName); }
		const SkeletonProfile& GetPoseSkeletonProfile() const noexcept override { return m_skeletonProfile; }
		DirectX::SimpleMath::Vector3 GetPoseBoneWorldPosition(
			int boneIndex,
			const DirectX::SimpleMath::Matrix& actorWorld
		) const override;
		DirectX::SimpleMath::Matrix GetPoseBoneWorldMatrix(
			int boneIndex,
			const DirectX::SimpleMath::Matrix& actorWorld
		) const override;

		const SkeletonProfile& GetSkeletonProfile() const noexcept { return m_skeletonProfile; }
		void SetSkeletonProfile(const SkeletonProfile& profile)
		{
			m_skeletonProfile = profile;
			++m_modelVersion;
		}
		SkeletonPreset GetSkeletonPreset() const noexcept { return m_skeletonPreset; }
		void SetSkeletonPreset(SkeletonPreset preset);
		void RefreshSkeletonProfileFromModel();

		std::string GetComponentName() const override { return "SkinnedModelComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void InitializeAfterDeserialize(GameContext& gameContext) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		int GetBoneIndex(const std::wstring boneName);
		int GetBoneIndexConst(const std::wstring& boneName) const;
		const std::vector<int>& GetParentBoneIndices() const noexcept { return m_cachedParentIndices; }

		size_t GetBoneCount() const { return m_model ? m_model->bones.size() : 0; }

		std::string GetBoneName(int index) const
		{
			if (!m_model || index < 0 || index >= static_cast<int>(m_model->bones.size())) return "Unknown";
			return StringUtils::ToString(m_model->bones[index].name);
		}

		int GetParentBoneIndex(int index) const
		{
			if (!m_model || index < 0 || index >= static_cast<int>(m_model->bones.size())) return -1;
			return m_model->bones[index].parentIndex;
		}

		DirectX::SimpleMath::Matrix GetBindPoseLocalMatrix(int index) const
		{
			if (!m_model || index < 0 || index >= static_cast<int>(m_model->bones.size())) return DirectX::SimpleMath::Matrix::Identity;
			return m_model->boneMatrices[index];
		}

		const DirectX::SimpleMath::Matrix* GetCurrentLocalBones() const
		{
			if (m_hasComposedLocalBones)
			{
				return reinterpret_cast<const DirectX::SimpleMath::Matrix*>(m_composedLocalBones.get());
			}
			if (m_model && m_model->bones.size() > 0)
			{
				return reinterpret_cast<const DirectX::SimpleMath::Matrix*>(m_composedLocalBones.get());
			}
			return nullptr;
		}

		void ApplyLocalPose(const AnimationPose& finalPose);
		void OverrideBones(const DirectX::SimpleMath::Matrix* localBones);
		void CaptureBoneSnapshot(BonePoseSnapshot& outSnapshot) const;
		void RestoreBoneSnapshot(const BonePoseSnapshot& snapshot);
		void MarkSkinningDirty() noexcept { m_skinningDirty = true; }

		void SetVisible(bool visible)
		{
			if (!m_isVisible && visible)
			{
				m_skinningDirty = true;
			}
			m_isVisible = visible;
		}
		bool IsVisible() const noexcept { return m_isVisible; }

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

		const DirectX::BoundingSphere& GetLocalBoundingSphere() const noexcept { return m_localBounds; }
		DirectX::BoundingSphere GetWorldBoundingSphere(const DirectX::SimpleMath::Matrix& world) const noexcept
		{
			DirectX::BoundingSphere worldSphere;
			m_localBounds.Transform(worldSphere, world);
			return worldSphere;
		}
	};
}
