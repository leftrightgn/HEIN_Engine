#pragma once
#include "../Animation/AnimationTypes.h"
#include "../Animation/Inertializer.h"
#include "../Animation/IPoseSource.h"
#include "../Animation/PoseBlender.h"
#include "../Animation/SkeletonRetargeter.h"
#include "../Animation/StancePoseProfile.h"
#include "../Common/SkeletonProfile.h"
#include "../DirectXTK_Utilities/Animation.h"
#include "IComponent.h"
#include <map>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#if HEIN_WITH_EDITOR
struct ImVec2;
#endif

namespace HEIN
{
	class ActorManager;
	class DirectionalLocomotionPoseSource;
	class MotionMatchingPoseSource;
	class SkinnedModelComponent;
	struct LegacySkinnedAnimationImport;

	enum class PoseSourceType
	{
		Directional = 0,
		MotionMatching = 1
	};

	enum class StancePreviewMode
	{
		Auto = 0,
		Idle = 1,
		Walk = 2,
		Run = 3
	};

	// Persistent masked animation layer driven by an independent playback clock and weight damper.
	struct PoseLayer
	{
		std::string layerName;
		std::string clipName;
		DX::AnimationSDKMESH* clip = nullptr;
		HumanoidBone splitBone = HumanoidBone::Spine;
		std::string maskName;
		BoneMaskAsset maskAsset;
		bool maskDirty = true;
		bool useCustomMask = false;
		bool looping = true;
		bool isAdditive = false;
		bool rotationOnlyChildren = true;
		bool freezePlayback = false;
		double frozenTime = 0.0;
		float meshSpaceWeight = 0.0f;
		float meshSpaceMaxTwistDeg = 75.0f;
		bool stabilizeHeadInMeshSpace = false;
		int priority = 0;
		float currentWeight = 0.0f;
		float targetWeight = 0.0f;
		float blendSpeed = 6.0f;
		double playbackTime = 0.0;
		DX::AnimationSDKMESH* prevClip = nullptr;
		double prevPlaybackTime = 0.0;
		bool prevLooping = true;
		bool prevFreezePlayback = false;
		double prevFrozenTime = 0.0;
		float clipBlendTimer = 0.0f;
		float clipBlendDuration = 0.0f;
		std::vector<BoneRotationOffset> boneOffsets;
	};

	// Two-bone analytical inverse kinematics chain evaluated in AnimatorComponent::LateUpdate.
	struct IKChain
	{
		std::wstring effectorBoneName;
		std::wstring midBoneName;
		std::wstring rootBoneName;
		std::wstring toeBoneName;
		float weight = 1.0f;
		float heightOffset = 0.0f;
		bool isFoot = false;
		int cachedEffectorIdx = -1;
		int cachedMidIdx = -1;
		int cachedRootIdx = -1;
		int cachedToeIdx = -1;
		float currentOffset = 0.0f;
		DirectX::SimpleMath::Vector3 currentNormal = DirectX::SimpleMath::Vector3::Up;
		DirectX::SimpleMath::Vector3 lastHingeAxis = DirectX::SimpleMath::Vector3::Zero;
	};

	// Optional idle-break fidget module integrated into AnimatorComponent.
	struct IdleVariantSettings
	{
		enum class Phase : int
		{
			BaseIdle = 0,
			IdleBreak = 1
		};

		bool enabled = false;
		bool requireLocomotionIdle = false;
		std::vector<std::string> baseIdleClips;
		std::vector<std::string> idleBreakClips;
		float minBaseHoldSeconds = 2.5f;
		float maxBaseHoldSeconds = 5.5f;
		float blendInDuration = 0.50f;
		float blendOutDuration = 0.55f;
		float earlyReturnLeadTime = 0.38f;
		float maxIdleSpeed = 0.20f;
		bool applyActorTimeScale = false;
		float actorTimeScale = 1.0f;

		// Runtime state (not serialized)
		Phase phase = Phase::BaseIdle;
		float stateTimer = 0.0f;
		float targetHoldDuration = 3.5f;
		std::string activeClipName;
		std::string lastBaseClip;
		std::string lastBreakClip;
		bool initializedPlayback = false;
		std::mt19937 rng;
	};

	// Optional whole-body two-bone IK post-pass integrated into AnimatorComponent.
	struct ProceduralIKSettings
	{
		struct DebugLine
		{
			DirectX::SimpleMath::Vector3 start;
			DirectX::SimpleMath::Vector3 end;
			DirectX::SimpleMath::Color color;
		};

		bool enabled = false;
		float globalWeight = 1.0f;
		std::vector<IKChain> chains;

		// Runtime state (not serialized)
		float pelvisOffset = 0.0f;
		uint32_t cachedModelVersion = 0;
		bool boneCacheDirty = true;
		int cachedHipsIdx = -1;
		int cachedSpineIdx = -1;
		std::vector<DirectX::SimpleMath::Matrix> modifiedBones;
		std::vector<DebugLine> debugLines;
	};

	// Unified animation brain owning clip/AnimSet loading, inertialized blending, root motion,
	// locomotion IPoseSource evaluation, layered/additive masks, reusable stances, idle variants, and post-pose IK.
	class AnimatorComponent : public IComponent
	{
	private:
		// Bound target mesh (resolved dynamically from visible SkinnedModelComponent on the same Actor).
		SkinnedModelComponent* m_boundModel = nullptr;
		uint32_t m_boundModelVersion = 0;

		// Locomotion intent and pluggable pose source driver.
		LocomotionIntent m_intent;
		PoseSourceType m_poseSourceType = PoseSourceType::Directional;
		std::unique_ptr<IPoseSource> m_poseSource;
		uint32_t m_boundPoseSourceAnimVersion = 0;
		bool m_locomotionDriven = false;
		bool m_poseSourcePaused = false;
		bool m_autoPredictTrajectory = true;
		float m_trajectoryResponsiveness = 12.0f;
		float m_defaultBlendDuration = 0.14f;
		uint8_t m_sprintTagBit = TagBitset::INVALID_BIT;
		struct TrajectoryHistorySample
		{
			float time = 0.0f;
			DirectX::SimpleMath::Vector3 position = DirectX::SimpleMath::Vector3::Zero;
			DirectX::SimpleMath::Vector3 forward = DirectX::SimpleMath::Vector3::Forward;
		};
		static constexpr size_t TRAJECTORY_HISTORY_CAPACITY = 32;
		TrajectoryHistorySample m_trajectoryHistory[TRAJECTORY_HISTORY_CAPACITY];
		size_t m_trajectoryHistoryHead = 0;
		size_t m_trajectoryHistoryCount = 0;
		float m_trajectoryHistoryClock = 0.0f;

		// Loaded clips and AnimSet configuration.
		std::map<std::string, std::unique_ptr<DX::AnimationSDKMESH>> m_animations;
		std::unordered_map<std::string, std::wstring> m_animationPaths;
		std::unordered_map<std::string, std::wstring> m_baseAnimationPaths;
		std::string m_baseAnimSetPath;
		std::shared_ptr<const SkeletonBindPose> m_baseAnimSetSourceSkeleton;
		std::string m_animPrefix;
		DX::TranslationRetargetMode m_translationRetargetMode = DX::TranslationRetargetMode::Animation;
		std::string m_lastError;

		// Primary playback, classic crossfade fallback, and inertializer state.
		DX::AnimationSDKMESH* m_currentAnimation = nullptr;
		DX::AnimationSDKMESH* m_targetAnimation = nullptr;
		bool m_isBlending = false;
		bool m_blendFromSnapshot = false;
		float m_blendTimer = 0.0f;
		float m_blendDuration = 0.25f;
		bool m_useInertialization = true;
		bool m_allowRootXZInertialize = true;
		Inertializer m_inertializer;

		// Pre-allocated TRS pose evaluation buffers.
		AnimationPose m_basePose;
		AnimationPose m_targetPose;
		AnimationPose m_snapshotPose;
		AnimationPose m_overlayPose;
		AnimationPose m_overlaySnapshotPose;
		AnimationPose m_overlayBlendPose;
		AnimationPose m_additivePose;
		AnimationPose m_additiveRefPose;
		AnimationPose m_additiveDeltaPose;
		AnimationPose m_poseLayerSamplePose;
		AnimationPose m_poseLayerPrevPose;
		AnimationPose m_poseLayerRefPose;
		AnimationPose m_poseLayerDeltaPose;
		AnimationPose m_finalPose;
		bool m_hasEvaluatedPose = false;

		// Versioned handle tables for O(1) clip and bone-mask lookups.
		std::vector<DX::AnimationSDKMESH*> m_clipSlots;
		std::vector<std::string> m_clipSlotNames;
		std::unordered_map<std::string, uint16_t> m_clipNameToSlot;
		uint32_t m_animSetVersion = 1;
		std::vector<BoneMaskAsset> m_boneMasks;
		std::unordered_map<std::string, uint16_t> m_maskNameToSlot;
		uint32_t m_maskVersion = 1;

		// Transient upper-body overlay action state.
		DX::AnimationSDKMESH* m_overlayAnimation = nullptr;
		std::string m_overlayAnimationName;
		bool m_overlayActive = false;
		bool m_overlayHasBlend = false;
		float m_overlayBlendTimer = 0.0f;
		float m_overlayBlendDuration = 0.15f;
		float m_overlayWeight = 0.0f;
		HumanoidBone m_overlaySplitBone = HumanoidBone::Spine;
		BoneMaskAsset m_overlayMaskAsset;
		bool m_overlayMaskDirty = true;

		// Optional additive action layer state.
		DX::AnimationSDKMESH* m_additiveAnimation = nullptr;
		std::string m_additiveAnimationName;
		MaskHandle m_additiveMaskHandle;
		float m_additiveWeight = 0.0f;
		bool m_additiveRotationOnlyChildren = true;

		// Sorted stack of persistent masked pose layers (e.g., WeaponStance, WeaponSwap).
		std::vector<PoseLayer> m_poseLayers;

		// Root motion tracking and extraction settings.
		bool m_enableRootMotion = false;
		bool m_rootMotionExtractY = false;
		float m_rootMotionMinSpeed = 0.5f;
		std::wstring m_rootBoneName;
		bool m_hasActiveRootMotion = false;
		bool m_isLockingRootXZ = false;
		float m_rootBoneLocalDeltaY = 0.0f;
		DirectX::SimpleMath::Vector3 m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
		DirectX::SimpleMath::Vector3 m_initialRootTranslation = DirectX::SimpleMath::Vector3::Zero;
		double m_prevAnimTime = 0.0;
		bool m_hasPrevRootTranslation = false;
		DirectX::SimpleMath::Vector3 m_targetInitialRootTranslation = DirectX::SimpleMath::Vector3::Zero;
		double m_targetPrevAnimTime = 0.0;
		bool m_targetHasPrevRootTranslation = false;

		// Generic data-driven stance profiles usable by any armed or posed actor.
		std::vector<StancePoseProfile> m_stanceProfiles;
		std::string m_activeStanceProfileId;
		bool m_stanceSuppressed = false;
		bool m_keepStanceInAction = false;
		StancePreviewMode m_stancePreviewMode = StancePreviewMode::Auto;
		float m_smoothedWalkAlpha = 0.0f;
		float m_smoothedRunAlpha = 0.0f;
		float m_smoothedMeshSpaceWeight = 0.0f;
		int m_stanceBand = 0;
		BoneMaskAsset m_stanceIdleMask;
		BoneMaskAsset m_stanceWalkMask;
		BoneMaskAsset m_stanceRunMask;
		BoneMaskAsset m_stanceRuleMask;
		BoneMaskAsset m_stanceBlendedMask;
		HumanoidBone m_cachedStanceIdleBone = HumanoidBone::Hips;
		HumanoidBone m_cachedStanceWalkBone = HumanoidBone::Hips;
		HumanoidBone m_cachedStanceRunBone = HumanoidBone::Hips;
		HumanoidBone m_cachedStanceRuleBone = HumanoidBone::Hips;
		size_t m_cachedStanceMaskBoneCount = 0;
		size_t m_cachedStanceRuleBoneCount = 0;
		bool m_cachedStanceFeatherSpine = false;
		bool m_cachedStanceRuleFeatherSpine = false;
		bool m_hasSmoothedStanceMask = false;

		// Integrated optional Idle Variant and Whole-Body Procedural IK modules.
		IdleVariantSettings m_idleVariant;
		ProceduralIKSettings m_ik;

#if HEIN_WITH_EDITOR
		// Isolated state and scratch buffers for the dockable Animation View Studio.
		struct AnimationStudioState
		{
			int previewStateMode = 0; // 0=Idle, 1=Walk, 2=Run, 3=Custom Clip
			int customStanceState = 0; // 0=Idle, 1=Walk, 2=Run, 3=None
			std::string stateBaseClips[3];
			std::string customClipName;
			std::string selectedStanceProfileId;
			double playbackTime = 0.0;
			bool isPlaying = true;
			bool loop = true;
			float playbackSpeed = 1.0f;
			bool lockRootXZ = true;
			bool applyStance = true;
			bool showGrid = true;
			bool showSkeleton = false;
			bool showAttachedProps = true;
			float camYaw = 0.45f;
			float camPitch = 0.20f;
			float camDist = 6.0f;
			DirectX::SimpleMath::Vector3 camTarget = DirectX::SimpleMath::Vector3(0.0f, 1.5f, 0.0f);
			bool camInitialized = false;
			float bgColor[3] = { 0.09f, 0.10f, 0.13f };
			float lightBrightness = 1.25f;
			bool lightFollowCamera = true;
			float lightYaw = 0.55f;
			std::string statusMessage;
			float statusTimer = 0.0f;
			std::string profileIdDraft;
			std::string profileIdDraftOwner;
			AnimationPose basePose;
			AnimationPose stanceSamplePose;
			AnimationPose stanceRefPose;
			AnimationPose stanceDeltaPose;
			BoneMaskAsset stanceMask;
			HumanoidBone cachedMaskBone = HumanoidBone::Hips;
			size_t cachedMaskBoneCount = 0;
			bool cachedFeatherSpine = false;
		};
		AnimationStudioState m_studio;

		std::string ResolveStudioBaseClipName() const;
		int ClassifyLocomotionStateForClip(const std::string& clipName) const;
		void SelectStudioPreviewClip(const std::string& clipName);
#endif

		void EnsureModelBound();
		void PredictFutureTrajectory(
			const DirectX::SimpleMath::Vector3& actorForward,
			const DirectX::SimpleMath::Vector3& actorRight
		);
		void RecordAndBuildPastTrajectory(
			float deltaTime,
			const DirectX::SimpleMath::Vector3& actorPos,
			const DirectX::SimpleMath::Vector3& actorForward,
			const DirectX::SimpleMath::Vector3& actorRight
		);
		void DrivePoseSource(float deltaTime);
		const StanceClipRule* FindMatchingStanceRule(const StancePoseProfile& profile, const std::string& activeClipName) const;
		void UpdateStanceLayer(float deltaTime, bool snapImmediate);
		void EvaluateAnimationInternal(float deltaTime, bool snapStance);

		void LoadAnimationInternal(
			const std::string& name,
			const wchar_t* animPath,
			bool isBaseSetClip,
			bool deferSlotRebuild = false,
			const std::shared_ptr<const SkeletonRetargeter>& sharedRetargeter = nullptr,
			bool allowAutoRetarget = true
		);
		void RebuildClipSlots();
		void CrossfadeAnimationInternal(DX::AnimationSDKMESH* requestedAnim, float duration, bool forceRestart);
		DX::AnimationSDKMESH* FindAnimationWithPrefix(const std::string& name, std::string* outResolvedName = nullptr) const;
		void ResizePoseBuffers(size_t boneCount);
		void CaptureFinalPoseSnapshot(AnimationPose& outPose) const;
		void BuildSubtreeMaskAsset(HumanoidBone splitBone, const std::string& maskAssetName, BoneMaskAsset& outMask) const;
		void BuildStanceMaskAsset(HumanoidBone splitBone, bool featherSpine, const std::string& maskAssetName, BoneMaskAsset& outMask) const;
		void RebuildOverlayMask(HumanoidBone splitBone);
		bool ShouldLockAndExtractRootMotion(const DX::AnimationSDKMESH* anim) const;
		DirectX::SimpleMath::Vector3 ExtractClipRootMotionDelta(
			DX::AnimationSDKMESH* anim,
			int rootIdx,
			double& inOutPrevTime,
			bool& inOutHasPrev
		);
		void LockRootBoneTRS(AnimationPose& pose, int rootIdx, const DX::AnimationSDKMESH* anim);
		void ApplyRootMotionDeltaToWorld(const DirectX::SimpleMath::Vector3& localDelta, float deltaTime);

		// Integrated Idle Variant helpers (implemented in AnimatorComponent_Procedural.cpp).
		float RollIdleBaseHoldDuration();
		std::string PickNextIdleClip(const std::vector<std::string>& pool, const std::string& avoidClip) const;
		bool IsLocomotionAtRestForIdle() const;
		void CancelIdleVariantToLocomotion();
		void StartIdleVariant();
		void UpdateIdleVariant(float deltaTime);

		// Integrated Procedural IK helpers (implemented in AnimatorComponent_Procedural.cpp).
		void RefreshIKBoneIndexCache(SkinnedModelComponent* model);
		bool QueryIKGroundHeight(const DirectX::SimpleMath::Vector3& pos, float& outHeight, DirectX::SimpleMath::Vector3* outNormal = nullptr) const;
		void SolveWholeBodyIK(float deltaTime);
		void SolveTwoBoneIK(
			SkinnedModelComponent* model,
			DirectX::SimpleMath::Matrix* localBones,
			int rootIdx, int midIdx, int effectorIdx, int toeIdx,
			const DirectX::SimpleMath::Matrix& worldMatrix,
			bool hasActorGround, float actorGroundHeight,
			float weight, float heightOffset, bool alignToTerrain,
			float deltaTime, float& currentOffset,
			DirectX::SimpleMath::Vector3& currentNormal,
			DirectX::SimpleMath::Vector3& lastHingeAxis
		);

		void SerializeProceduralModules(nlohmann::json& data) const;
		void DeserializeProceduralModules(const nlohmann::json& data);
		void DeserializeLegacyIdleVariant(const nlohmann::json& data);
		void DeserializeLegacyProceduralIK(const nlohmann::json& data);
		void DrawProceduralModulesInspectorGUI();

	public:
		AnimatorComponent(Actor* owner);
		~AnimatorComponent() override;

		void Start() override;
		void Update(float /*deltaTime*/) override {}
		void LateUpdate(float deltaTime) override;
		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;
		TickPhase GetTickPhase() const noexcept override { return TickPhase::Animation; }
		void EvaluateAnimation(float deltaTime);

		// Integrated Idle Variant API.
		bool IsIdleVariantEnabled() const noexcept { return m_idleVariant.enabled; }
		void SetIdleVariantEnabled(bool enabled) noexcept { m_idleVariant.enabled = enabled; }
		bool HasIdleVariantConfigured() const noexcept { return m_idleVariant.enabled || !m_idleVariant.baseIdleClips.empty() || !m_idleVariant.idleBreakClips.empty(); }
		void TriggerRandomIdleBreakNow();
		void ReturnToBaseIdle(bool instant = false);
		IdleVariantSettings& EditIdleVariantSettings() noexcept { return m_idleVariant; }
		const IdleVariantSettings& GetIdleVariantSettings() const noexcept { return m_idleVariant; }

		// Integrated Procedural IK API.
		bool IsIKEnabled() const noexcept { return m_ik.enabled; }
		void SetIKEnabled(bool enabled) noexcept { m_ik.enabled = enabled; }
		void EnsureDefaultFootIKChains();
		ProceduralIKSettings& EditProceduralIKSettings() noexcept { return m_ik; }
		const ProceduralIKSettings& GetProceduralIKSettings() const noexcept { return m_ik; }
		void EvaluateImmediate();
		void DriveLocomotionImmediate(float deltaTime = 0.0f);

		SkinnedModelComponent* ResolveTargetModel() const;
		void NotifyModelChanged();
		void ImportLegacyAnimationData(const LegacySkinnedAnimationImport& data);

		void SetLocomotionIntent(const LocomotionIntent& intent) noexcept { m_intent = intent; }
		const LocomotionIntent& GetLocomotionIntent() const noexcept { return m_intent; }
		LocomotionIntent& EditLocomotionIntent() noexcept { return m_intent; }

		void SetLocomotionDriven(bool enabled) noexcept { m_locomotionDriven = enabled; }
		bool IsLocomotionDriven() const noexcept { return m_locomotionDriven; }
		void SetPoseSourcePaused(bool paused) noexcept { m_poseSourcePaused = paused; }
		bool IsPoseSourcePaused() const noexcept { return m_poseSourcePaused; }

		void SetAutoPredictTrajectory(bool enabled) noexcept { m_autoPredictTrajectory = enabled; }
		bool IsAutoPredictTrajectoryEnabled() const noexcept { return m_autoPredictTrajectory; }

		PoseSourceType GetPoseSourceType() const noexcept { return m_poseSourceType; }
		void SetPoseSourceType(PoseSourceType type);
		void SetPoseSource(std::unique_ptr<IPoseSource> source);
		IPoseSource* GetPoseSource() const noexcept { return m_poseSource.get(); }
		DirectionalLocomotionPoseSource* GetDirectionalPoseSource() const noexcept;
		MotionMatchingPoseSource* GetMotionMatchingPoseSource() const noexcept;
		bool HasRootMotionLocomotion() const noexcept;

		// Skeleton metadata forwarded from the bound SkinnedModelComponent.
		size_t GetBoneCount() const;
		int GetRootBoneIndex() const;
		int GetBoneIndexConst(const std::wstring& boneName) const;
		const std::vector<int>& GetParentBoneIndices() const;
		const SkeletonProfile& GetSkeletonProfile() const;
		std::string GetBoneName(int index) const;

		// Clip and AnimSet management.
		void LoadAnimation(const std::string& name, const wchar_t* animPath);
		void LoadBaseAnimSet(const std::string& animSetPath);
		void ReloadAllAnimations();
		void SetBaseAnimSetPath(const std::string& path);
		const std::string& GetBaseAnimSetPath() const noexcept { return m_baseAnimSetPath; }
		void RemoveAnimation(const std::string& name);
		void SetTranslationRetargetMode(DX::TranslationRetargetMode mode);
		DX::TranslationRetargetMode GetTranslationRetargetMode() const noexcept { return m_translationRetargetMode; }
		const std::map<std::string, std::unique_ptr<DX::AnimationSDKMESH>>& GetLoadedAnimations() const noexcept { return m_animations; }
		std::vector<std::string> GetClipNames() const { return m_clipSlotNames; }
		uint32_t GetAnimSetVersion() const noexcept { return m_animSetVersion; }

		// Direct playback and pose-source command execution.
		void ChangeAnimation(const std::string& name);
		void CrossfadeAnimation(const std::string& name, float duration = 0.25f, bool forceRestart = false);
		void CrossfadeAnimation(ClipHandle handle, float duration = 0.14f, bool forceRestart = false);
		void ApplyPoseSourceCommand(const PoseSourceCommand& command);

		bool HasAnimation(const std::string& name) const;
		float GetAnimationDuration(const std::string& name) const;
		float GetCurrentAnimationDuration() const;
		float GetCurrentAnimationTime() const;
		bool IsCurrentAnimationLooping() const;
		std::string GetCurrentAnimationName() const { return GetClipName(GetCurrentClipHandle()); }
		bool HasEvaluatedPose() const noexcept { return m_hasEvaluatedPose; }
		const AnimationPose& GetCurrentFinalPose() const noexcept { return m_finalPose; }

		ClipHandle GetClipHandle(const std::string& name) const;
		std::string GetClipName(ClipHandle handle) const;
		ClipHandle GetCurrentClipHandle() const;
		float GetClipDuration(ClipHandle handle) const;
		bool SampleClipLocalTRS(ClipHandle handle, double time, bool looping, AnimationPose& outPose) const;
		bool GetClipRootTranslationAtTime(ClipHandle handle, double time, DirectX::SimpleMath::Vector3& outPos) const;
		bool GetClipRootRotationAtTime(ClipHandle handle, double time, DirectX::SimpleMath::Quaternion& outRot) const;

		// Bone masks, inertialization, transient overlay, additive, and persistent pose layers.
		MaskHandle RegisterBoneMask(const std::string& name, const BoneMaskAsset& mask);
		MaskHandle RegisterSubtreeBoneMask(const std::string& name, int rootBoneIndex, float weight = 1.0f);
		MaskHandle GetMaskHandle(const std::string& name) const;
		const BoneMaskAsset* ResolveBoneMask(MaskHandle handle) const;

		void SetUseInertialization(bool enable);
		bool IsUsingInertialization() const noexcept { return m_useInertialization; }

		void SetOverlayAnimation(
			const std::string& name,
			float blendDuration = 0.15f,
			bool looping = true,
			HumanoidBone splitBone = HumanoidBone::Spine,
			bool forceRestart = true
		);
		void ClearOverlayAnimation(float blendDuration = 0.15f);
		bool IsOverlayActive() const noexcept { return m_overlayActive; }
		const std::string& GetOverlayAnimationName() const noexcept { return m_overlayAnimationName; }

		void SetAdditiveAnimation(
			const std::string& name,
			float weight = 1.0f,
			bool looping = true,
			const std::string& maskName = "",
			bool rotationOnlyChildren = true
		);
		void ClearAdditiveAnimation();
		bool IsAdditiveActive() const noexcept { return m_additiveAnimation != nullptr && m_additiveWeight > 0.0001f; }

		void SetAnimPrefix(const std::string& prefix);
		const std::string& GetAnimPrefix() const noexcept { return m_animPrefix; }

		void SetPoseLayer(
			const std::string& layerName,
			const std::string& clipName,
			float targetWeight = 1.0f,
			float blendDuration = 0.15f,
			bool looping = true,
			HumanoidBone splitBone = HumanoidBone::Spine,
			int priority = 0,
			bool isAdditive = false,
			bool forceRestart = true,
			const std::string& maskName = "",
			bool rotationOnlyChildren = true
		);
		void ClearPoseLayer(const std::string& layerName, float blendDuration = 0.15f);
		void SetPoseLayerWeight(const std::string& layerName, float targetWeight, float blendDuration = 0.15f);
		void SetPoseLayerBoneOffsets(const std::string& layerName, const std::vector<BoneRotationOffset>& offsets);
		void SetPoseLayerBlendOptions(
			const std::string& layerName,
			float meshSpaceWeight,
			bool freezePlayback,
			double frozenTime,
			float meshSpaceMaxTwistDeg = 75.0f,
			bool stabilizeHeadInMeshSpace = false
		);
		void SetPoseLayerCustomMask(const std::string& layerName, const BoneMaskAsset& mask);
		void ClearPoseLayerCustomMask(const std::string& layerName);
		bool HasActivePoseLayer(const std::string& layerName) const;
		float GetPoseLayerNormalizedTime(const std::string& layerName) const;
		bool IsPoseLayerFinished(const std::string& layerName) const;

		// Root motion configuration & frame queries.
		void SetEnableRootMotion(bool enable) noexcept { m_enableRootMotion = enable; }
		bool IsRootMotionEnabled() const noexcept { return m_enableRootMotion; }
		void SetRootMotionExtractY(bool enable) noexcept { m_rootMotionExtractY = enable; }
		bool IsRootMotionExtractYEnabled() const noexcept { return m_rootMotionExtractY; }
		void SetRootMotionMinSpeed(float minSpeed) noexcept { m_rootMotionMinSpeed = std::max(0.0f, minSpeed); }
		float GetRootMotionMinSpeed() const noexcept { return m_rootMotionMinSpeed; }
		void SetRootBoneName(const std::wstring& boneName) { m_rootBoneName = boneName; }
		const std::wstring& GetRootBoneName() const noexcept { return m_rootBoneName; }
		DirectX::SimpleMath::Vector3 GetRootMotionVelocity() const noexcept { return m_rootMotionVelocity; }
		DirectX::SimpleMath::Vector3 GetRootMotionDelta() const noexcept { return m_rootMotionDelta; }
		bool HasActiveRootMotion() const noexcept { return m_hasActiveRootMotion; }
		float GetRootBoneLocalDeltaY() const noexcept { return m_rootBoneLocalDeltaY; }
		bool IsCurrentClipRootMotionDriven() const;
		void ResetRootMotionTracking();

		// Reusable Idle/Walk/Run StancePoseProfile management.
		void SetActiveStance(const std::string& profileId);
		const std::string& GetActiveStanceId() const noexcept { return m_activeStanceProfileId; }
		void SetStanceSuppressed(bool suppressed) noexcept { m_stanceSuppressed = suppressed; }
		bool IsStanceSuppressed() const noexcept { return m_stanceSuppressed; }
		void SetKeepStanceInAction(bool keep) noexcept { m_keepStanceInAction = keep; }
		bool IsKeepingStanceInAction() const noexcept { return m_keepStanceInAction; }
		void SetStancePreviewMode(StancePreviewMode mode) noexcept { m_stancePreviewMode = mode; }
		StancePreviewMode GetStancePreviewMode() const noexcept { return m_stancePreviewMode; }
		void AddOrUpdateStanceProfile(const StancePoseProfile& profile);
		const StancePoseProfile* FindStanceProfile(const std::string& id) const;
		StancePoseProfile* FindStanceProfileMutable(const std::string& id);
		bool RemoveStanceProfile(const std::string& id);
		const std::vector<StancePoseProfile>& GetStanceProfiles() const noexcept { return m_stanceProfiles; }
		std::vector<StancePoseProfile>& EditStanceProfiles() noexcept { return m_stanceProfiles; }
		size_t SaveLinkedStanceProfiles() const;
		static size_t SaveAllLinkedStanceProfiles(ActorManager& actorManager);

#if HEIN_WITH_EDITOR
		void EnsureStudioDefaults();
		void ResetStudioCamera();
		void RenderStudioPreviewPass(
			GameContext& gameContext,
			ActorManager& actorManager,
			const DirectX::SimpleMath::Matrix& previewView,
			const DirectX::SimpleMath::Matrix& previewProj
		);
		void DrawAnimationViewportOverlayUI(
			GameContext& gameContext,
			const ImVec2& contentPos,
			const ImVec2& contentSize
		);
		void DrawAnimationStudioEditorUI(GameContext& gameContext);

		float GetStudioCamYaw() const noexcept { return m_studio.camYaw; }
		float GetStudioCamPitch() const noexcept { return m_studio.camPitch; }
		float GetStudioCamDist() const noexcept { return m_studio.camDist; }
		const DirectX::SimpleMath::Vector3& GetStudioCamTarget() const noexcept { return m_studio.camTarget; }
		bool IsStudioGridVisible() const noexcept { return m_studio.showGrid; }
		const float* GetStudioBgColor() const noexcept { return m_studio.bgColor; }
		float GetStudioLightBrightness() const noexcept { return m_studio.lightBrightness; }
		bool IsStudioLightFollowCamera() const noexcept { return m_studio.lightFollowCamera; }
		float GetStudioLightYaw() const noexcept { return m_studio.lightYaw; }
#endif

		std::string GetComponentName() const override { return "AnimatorComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void InitializeAfterDeserialize(GameContext& gameContext) override;
		void OnInspectorGUI(GameContext& gameContext) override;
	};
}
