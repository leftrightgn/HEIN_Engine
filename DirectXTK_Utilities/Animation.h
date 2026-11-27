#pragma once
//--------------------------------------------------------------------------------------
// File: Animation.h
//
// Simple animation playback system for CMO and SDKMESH for DirectX Tool Kit
//
// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
//--------------------------------------------------------------------------------------
#pragma once

#include "Model.h"
#include "SimpleMath.h"
#include "../Animation/AnimationTypes.h"
#include "../Animation/SkeletonRetargeter.h"
#include <DirectXMath.h>
#include <memory>
#include <utility>
#include <vector>

namespace DX
{
    struct CompactAnimData;
    struct ModelBindPose;

    enum class TranslationRetargetMode
    {
        Animation = 0,          // Raw clip translation on all bones (legacy default)
        SkeletonScaledRoot = 1  // Target bind translation on child bones, proportion-scaled translation on root/pelvis
    };

    class AnimationSDKMESH
    {
    public:
        // Additional accessors
        // Get animation time
        double GetAnimTime() const { return m_animTime; }
        // Set animation time
        void SetAnimTime(const double& animTime) { m_animTime = animTime; }
        // Set animation start time
        void SetStartTime(const double& startTime) { m_animTime = startTime; }
        // Get animation end time
        double GetEndTime() const { return m_endTime; }
        // Set animation end time
        void SetEndTime(const double& endTime) { m_endTime = endTime; }

        // Get/Set whether this animation clip loops or clamps at its final frame
        bool IsLooping() const { return m_isLooping; }
        void SetLooping(bool isLooping) { m_isLooping = isLooping; }

        // Query whether compacted animation data is loaded and its in-memory size
        bool HasAnimData() const noexcept { return m_animData != nullptr; }
        size_t GetCompactByteSize() const noexcept { return m_animSize; }
        // Get specified BoneToTrack
        uint32_t GetBoneToTrack(const int& index) { return m_boneToTrack[index]; }
        // Get bone transforms
        DirectX::XMMATRIX* GetBoneTransforms() { return m_boneTransforms; }

        const DirectX::XMMATRIX* GetLocalBones() const { return m_animBones.get(); }
        DirectX::XMMATRIX* GetLocalBones() { return m_animBones.get(); }

        // Root Motion extraction helpers
        bool HasSeparateGroundRoot() const noexcept
        {
            return (m_pelvisBoneIndex >= 0 && m_pelvisBoneIndex != m_rootBoneIndex)
                || (m_retargeter != nullptr && m_retargeter->HasSeparateSourceGroundRoot());
        }
        bool IsRetargetedFromSeparateGroundRoot() const noexcept
        {
            return m_retargeter != nullptr && m_retargeter->StripsSourceGroundRoot();
        }
        DirectX::SimpleMath::Vector3 GetBindTranslation(int boneIndex) const;
        DirectX::SimpleMath::Quaternion GetBindRotation(int boneIndex) const;
        DirectX::SimpleMath::Vector3 GetRootTranslationAtKey(int boneIndex, uint32_t key) const;
        DirectX::SimpleMath::Vector3 GetRootTranslationAtTime(int boneIndex, double time) const;
        DirectX::SimpleMath::Quaternion GetRootRotationAtTime(int boneIndex, double time) const;
        uint32_t GetNumAnimationKeys() const;
        uint32_t GetAnimationFPS() const;
        float GetScaledRootNetHorizDisplacement() const noexcept
        {
            const bool useScale = (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot || m_retargeter != nullptr);
            const float scale = useScale ? m_rootTranslationScale : 1.0f;
            return m_rootNetHorizDisplacement * scale;
        }
        float GetScaledRootHorizSpan() const noexcept
        {
            const bool useScale = (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot || m_retargeter != nullptr);
            const float scale = useScale ? m_rootTranslationScale : 1.0f;
            return m_rootHorizSpan * scale;
        }

    public:
        // Constructor
        AnimationSDKMESH() noexcept;
        // Destructor
        ~AnimationSDKMESH() = default;

        AnimationSDKMESH(AnimationSDKMESH&&) = default;
        AnimationSDKMESH& operator= (AnimationSDKMESH&&) = default;

        AnimationSDKMESH(AnimationSDKMESH const&) = delete;
        AnimationSDKMESH& operator= (AnimationSDKMESH const&) = delete;

        // Load animation
        HRESULT Load(_In_z_ const wchar_t* fileName);
        // Release resources
        void Release();
        // Bind model
        bool Bind(
            const DirectX::Model& model,
            TranslationRetargetMode retargetMode = TranslationRetargetMode::Animation,
            int rootBoneIndex = -1,
            std::shared_ptr<const HEIN::SkeletonBindPose> sourceSkeleton = nullptr,
            std::shared_ptr<const HEIN::SkeletonRetargeter> sharedRetargeter = nullptr,
            bool allowAutoRetarget = true
        );
        static std::shared_ptr<const HEIN::SkeletonRetargeter> CreateSharedRetargeter(
            const DirectX::Model& model,
            const std::shared_ptr<const HEIN::SkeletonBindPose>& sourceSkeleton
        );
        TranslationRetargetMode GetTranslationRetargetMode() const noexcept { return m_retargetMode; }
        void SetTranslationRetargetMode(TranslationRetargetMode mode) noexcept { m_retargetMode = mode; }
        float GetRootTranslationScale() const noexcept { return m_rootTranslationScale; }
        // Update animation
        void Update(float delta);
        // Apply bone transformations
        void Apply(const DirectX::Model& model, size_t nbones, _Out_writes_(nbones) DirectX::XMMATRIX* boneTransforms) const;
        // Sample native local TRS pose without matrix conversions
        void SampleLocalTRSAtTime(
            const DirectX::Model& model,
            double time,
            bool looping,
            size_t nbones,
            _Out_writes_(nbones) HEIN::BoneTRS* outBones
        ) const;
        void SampleLocalTRS(
            const DirectX::Model& model,
            size_t nbones,
            _Out_writes_(nbones) HEIN::BoneTRS* outBones
        ) const;
        // Apply skin matrix
        void ApplySkinMatrix(const DirectX::Model& model, size_t nbones, DirectX::XMMATRIX* outSkinningBones);

    private:
        // Start time
        double m_startTime;
        // End time
        double m_endTime;
        // Animation time
        double m_animTime;
        // Compacted animation data buffer (shared across instances using the same .sdkmesh_anim clip)
        std::shared_ptr<const CompactAnimData> m_animData;
        // Compacted animation size in bytes
        size_t  m_animSize;
        // Bone to track conversion array
        std::vector<uint32_t> m_boneToTrack;
        // Lazily allocated scratch transforms (only allocated when legacy Apply() matrix path is invoked)
        mutable DirectX::ModelBone::TransformArray  m_animBones;
        mutable size_t m_animBoneCount = 0;
        // Bone number
        int m_boneNumber;
        // Bone transform matrix
        DirectX::XMMATRIX* m_boneTransforms;
        // Blend factor
        float m_blendFactor;
        // Whether the animation loops or clamps at the last keyframe
        bool m_isLooping = true;
        TranslationRetargetMode m_retargetMode = TranslationRetargetMode::Animation;
        int m_rootBoneIndex = -1;
        int m_pelvisBoneIndex = -1;
        float m_rootTranslationScale = 1.0f;
        float m_rootNetHorizDisplacement = 0.0f;
        float m_rootHorizSpan = 0.0f;
        // Shared per-model bind pose TRS arrays (avoids duplicating bind transforms per clip)
        std::shared_ptr<const ModelBindPose> m_bindPose;
        std::shared_ptr<const HEIN::SkeletonRetargeter> m_retargeter;
        std::vector<uint32_t> m_sourceBoneToTrack;
        uint32_t m_sourceRootTrack = DirectX::ModelBone::c_Invalid;
    };

    class AnimationCMO
    {
    public:
        AnimationCMO() noexcept;
        ~AnimationCMO() = default;

        AnimationCMO(AnimationCMO&&) = default;
        AnimationCMO& operator= (AnimationCMO&&) = default;

        AnimationCMO(AnimationCMO const&) = delete;
        AnimationCMO& operator= (AnimationCMO const&) = delete;

        HRESULT Load(_In_z_ const wchar_t* fileName, size_t offset, _In_opt_z_ const wchar_t* clipName = nullptr);

        void Release()
        {
            m_animTime = m_startTime = m_endTime = 0.f;
            m_keys.clear();
            m_transforms.reset();
            m_animBones.reset();
        }

        void Bind(const DirectX::Model& model);

        void Update(float delta);

        void Apply(
            const DirectX::Model& model,
            size_t nbones,
            _Out_writes_(nbones) DirectX::XMMATRIX* boneTransforms) const;

    private:
        using Key = std::pair<uint32_t, float>;

        float  m_animTime;
        float  m_startTime;
        float  m_endTime;
        std::vector<Key> m_keys;
        DirectX::ModelBone::TransformArray  m_transforms;
        DirectX::ModelBone::TransformArray  m_animBones;
    };
}