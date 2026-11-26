//--------------------------------------------------------------------------------------
// File: Animation.cpp
// Simple animation playback system for CMO and SDKMESH for DirectX Tool Kit
// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
//--------------------------------------------------------------------------------------

#include "pch.h"
#include "Animation.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unordered_map>

using namespace DX;
using namespace DirectX;

//--------------------------------------------------------------------------------------
// DirectX SDK SDKMESH animation
//--------------------------------------------------------------------------------------
namespace
{
#pragma pack(push,8)

    static constexpr uint32_t SDKMESH_FILE_VERSION = 101;
    static constexpr uint32_t MAX_FRAME_NAME = 100;

    struct SDKANIMATION_FILE_HEADER
    {
        uint32_t Version;
        uint8_t  IsBigEndian;
        uint32_t FrameTransformType;
        uint32_t NumFrames;
        uint32_t NumAnimationKeys;
        uint32_t AnimationFPS;
        uint64_t AnimationDataSize;
        uint64_t AnimationDataOffset;
    };

    static_assert(sizeof(SDKANIMATION_FILE_HEADER) == 40, "SDK Mesh structure size incorrect");

    struct SDKANIMATION_DATA
    {
        XMFLOAT3 Translation;
        XMFLOAT4 Orientation;
        XMFLOAT3 Scaling;
    };

    static_assert(sizeof(SDKANIMATION_DATA) == 40, "SDK Mesh structure size incorrect");

    struct SDKANIMATION_FRAME_DATA
    {
        char FrameName[MAX_FRAME_NAME];
        union
        {
            uint64_t DataOffset;
            SDKANIMATION_DATA* pAnimationData;
        };
    };

    static_assert(sizeof(SDKANIMATION_FRAME_DATA) == 112, "SDK Mesh structure size incorrect");

#pragma pack(pop)

    struct CachedAnimData
    {
        std::unique_ptr<uint8_t[]> buffer;
        size_t size = 0;
    };

    std::unordered_map<std::wstring, std::weak_ptr<CachedAnimData>> s_animCache;

    inline XMVECTOR SanitizeQuaternion(const XMFLOAT4& raw, const XMFLOAT4& fallback) noexcept
    {
        if (std::isfinite(raw.x) && std::isfinite(raw.y) && std::isfinite(raw.z) && std::isfinite(raw.w))
        {
            const float lenSq = raw.x * raw.x + raw.y * raw.y + raw.z * raw.z + raw.w * raw.w;
            if (lenSq > 1e-6f && lenSq < 1e4f)
            {
                return XMQuaternionNormalize(XMLoadFloat4(&raw));
            }
        }
        if (std::isfinite(fallback.x) && std::isfinite(fallback.y) && std::isfinite(fallback.z) && std::isfinite(fallback.w))
        {
            const float fbLenSq = fallback.x * fallback.x + fallback.y * fallback.y + fallback.z * fallback.z + fallback.w * fallback.w;
            if (fbLenSq > 1e-6f && fbLenSq < 1e4f)
            {
                return XMQuaternionNormalize(XMLoadFloat4(&fallback));
            }
        }
        return XMQuaternionIdentity();
    }

    inline XMVECTOR SanitizeVector3(const XMFLOAT3& raw, const XMFLOAT3& fallback) noexcept
    {
        if (std::isfinite(raw.x) && std::isfinite(raw.y) && std::isfinite(raw.z) &&
            std::abs(raw.x) < 1e5f && std::abs(raw.y) < 1e5f && std::abs(raw.z) < 1e5f)
        {
            return XMLoadFloat3(&raw);
        }
        if (std::isfinite(fallback.x) && std::isfinite(fallback.y) && std::isfinite(fallback.z))
        {
            return XMLoadFloat3(&fallback);
        }
        return XMVectorZero();
    }

    // Detect whether same-name rigs (e.g. UE4 3-spine vs UE5 5-spine) differ in hierarchy or rest pose and still need model-space retargeting.
    bool NeedsCrossSkeletonRetarget(
        const HEIN::SkeletonBindPose& sourceBind,
        const HEIN::SkeletonBindPose& targetBind,
        const HEIN::SkeletonProfile& srcProfile,
        const HEIN::SkeletonProfile& dstProfile
    ) noexcept
    {
        if (_wcsicmp(srcProfile.spine2.c_str(), dstProfile.spine2.c_str()) != 0)
        {
            return true;
        }
        const HEIN::HumanoidBone checkBones[] =
        {
            HEIN::HumanoidBone::LeftArm,
            HEIN::HumanoidBone::RightArm,
            HEIN::HumanoidBone::LeftUpLeg,
            HEIN::HumanoidBone::RightUpLeg
        };
        for (HEIN::HumanoidBone bone : checkBones)
        {
            const std::wstring& srcName = srcProfile.GetBone(bone);
            const std::wstring& dstName = dstProfile.GetBone(bone);
            int srcIdx = -1;
            int dstIdx = -1;
            for (size_t i = 0; i < sourceBind.boneNames.size(); ++i)
            {
                if (_wcsicmp(sourceBind.boneNames[i].c_str(), srcName.c_str()) == 0)
                {
                    srcIdx = static_cast<int>(i);
                    break;
                }
            }
            for (size_t i = 0; i < targetBind.boneNames.size(); ++i)
            {
                if (_wcsicmp(targetBind.boneNames[i].c_str(), dstName.c_str()) == 0)
                {
                    dstIdx = static_cast<int>(i);
                    break;
                }
            }
            if (srcIdx >= 0 && dstIdx >= 0 &&
                static_cast<size_t>(srcIdx) < sourceBind.bindModelRotations.size() &&
                static_cast<size_t>(dstIdx) < targetBind.bindModelRotations.size())
            {
                const XMVECTOR qa = XMQuaternionNormalize(XMLoadFloat4(&sourceBind.bindModelRotations[static_cast<size_t>(srcIdx)]));
                const XMVECTOR qb = XMQuaternionNormalize(XMLoadFloat4(&targetBind.bindModelRotations[static_cast<size_t>(dstIdx)]));
                const float absDot = std::abs(XMVectorGetX(XMVector4Dot(qa, qb)));
                // cos(4 deg half-angle) ~= 0.9975 flags an ~8 deg rest-pose orientation mismatch.
                if (absDot < 0.9975f)
                {
                    return true;
                }
            }
        }
        return false;
    }
}

// Constructor
AnimationSDKMESH::AnimationSDKMESH() noexcept
    :
    m_startTime(0.0),               // Start time
    m_endTime(0.0),                 // End time
    m_animTime(0.0),                // Animation time
    m_animData{},                   // Animation data
    m_animSize(0),                  // Animation size
    m_boneToTrack{},                // Bone to track conversion
    m_animBones{},                  // Animation bones
    m_boneNumber{},                 // Bone number
    m_boneTransforms{},             // Bone transform matrices
    m_blendFactor{}

{
}

// Load animation data
HRESULT AnimationSDKMESH::Load(_In_z_ const wchar_t* fileName)
{
    // Release resources
    Release();

    if (!fileName)
        return E_INVALIDARG;

    std::wstring cacheKey = fileName;
    for (auto& c : cacheKey)
    {
        if (c == L'/') c = L'\\';
        c = towlower(c);
    }

    auto cachedEntry = s_animCache[cacheKey].lock();
    if (cachedEntry && cachedEntry->buffer && cachedEntry->size > 0)
    {
        m_animData = std::shared_ptr<uint8_t[]>(cachedEntry, cachedEntry->buffer.get());
        m_animSize = cachedEntry->size;
        return S_OK;
    }

    // Declare file stream
    std::ifstream inFile(fileName, std::ios::in | std::ios::binary | std::ios::ate);
    if (!inFile)
        return E_FAIL;

    // Get file size
    std::streampos length = inFile.tellg();
    if (!inFile)
        return E_FAIL;

    if (length < sizeof(SDKANIMATION_FILE_HEADER))
        return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

    if (length > UINT32_MAX)
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

    // Allocate memory area to read file
    std::unique_ptr<uint8_t[]> blob(new (std::nothrow) uint8_t[size_t(length)]);
    if (!blob)
        return E_OUTOFMEMORY;

    // Move seek pointer to the beginning
    inFile.seekg(0, std::ios::beg);
    if (!inFile)
        return E_FAIL;

    // Read file
    inFile.read(reinterpret_cast<char*>(blob.get()), length);
    if (!inFile)
        return E_FAIL;

    // Close file stream
    inFile.close();

    // Get header
    const SDKANIMATION_FILE_HEADER* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(blob.get());

    if (header->Version != SDKMESH_FILE_VERSION
        || header->IsBigEndian != 0
        || header->FrameTransformType != 0 /*FTT_RELATIVE*/
        || header->NumAnimationKeys == 0
        || header->NumFrames == 0
        || header->AnimationFPS == 0)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    // Calculate data size
    uint64_t dataSize = header->AnimationDataOffset + header->AnimationDataSize;
    if (dataSize > uint64_t(length))
        return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

    // Resolve frame data pointers once on load so the buffer can be safely shared across instances
    SDKANIMATION_FRAME_DATA* frameData = reinterpret_cast<SDKANIMATION_FRAME_DATA*>(blob.get() + header->AnimationDataOffset);
    for (size_t j = 0; j < header->NumFrames; ++j)
    {
        uint64_t offset = sizeof(SDKANIMATION_FILE_HEADER) + frameData[j].DataOffset;
        uint64_t end = offset + sizeof(SDKANIMATION_DATA) * uint64_t(header->NumAnimationKeys);
        if (end > UINT32_MAX || end > uint64_t(length))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        frameData[j].pAnimationData = reinterpret_cast<SDKANIMATION_DATA*>(blob.get() + offset);
    }

    auto newEntry = std::make_shared<CachedAnimData>();
    newEntry->buffer = std::move(blob);
    newEntry->size = static_cast<size_t>(length);
    s_animCache[cacheKey] = newEntry;

    m_animData = std::shared_ptr<uint8_t[]>(newEntry, newEntry->buffer.get());
    m_animSize = newEntry->size;
    return S_OK;
}

// Bind model and bones
bool AnimationSDKMESH::Bind(
    const Model& model,
    TranslationRetargetMode retargetMode,
    int rootBoneIndex,
    std::shared_ptr<const HEIN::SkeletonBindPose> sourceSkeleton
)
{
    assert(m_animData && m_animSize > 0);

    if (model.bones.empty())
        return false;

    m_retargetMode = retargetMode;
    m_retargeter.reset();
    m_sourceBoneToTrack.clear();
    m_sourceRootTrack = ModelBone::c_Invalid;

    const SDKANIMATION_FILE_HEADER* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    assert(header->Version == SDKMESH_FILE_VERSION);
    const SDKANIMATION_FRAME_DATA* frameData = reinterpret_cast<const SDKANIMATION_FRAME_DATA*>(m_animData.get() + header->AnimationDataOffset);

    if (header->NumAnimationKeys > 0 && header->AnimationFPS > 0)
    {
        // Calculate animation end time
        m_endTime = static_cast<float>(header->NumAnimationKeys) / static_cast<float>(header->AnimationFPS);
    }
    else
    {
        // Set to 0 if data is invalid
        m_endTime = 0.0f;
    }

    m_boneToTrack.resize(model.bones.size());
    for (uint32_t& it : m_boneToTrack)
    {
        it = ModelBone::c_Invalid;
    }

    bool result = false;
    size_t directHumanoidMatches = 0;

    for (size_t j = 0; j < header->NumFrames; ++j)
    {
        wchar_t frameName[MAX_FRAME_NAME] = {};
        MultiByteToWideChar(CP_UTF8, 0, frameData[j].FrameName, -1, frameName, MAX_FRAME_NAME);

        size_t count = 0;
        for (const DirectX::ModelBone& it : model.bones)
        {
            if (_wcsicmp(frameName, it.name.c_str()) == 0)
            {
                m_boneToTrack[count] = static_cast<uint32_t>(j);
                result = true;
                if (frameName[0] != L'\0' && _wcsicmp(frameName, L"RootNode") != 0)
                {
                    ++directHumanoidMatches;
                }
                break;
            }
            count++;
        }
    }

    // Cache each target bone's bind TRS so non-root bones keep the target skeleton's exact proportions
    m_bindScales.resize(model.bones.size(), DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f));
    m_bindRotations.resize(model.bones.size(), DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f));
    m_bindTranslations.resize(model.bones.size(), DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
    for (size_t i = 0; i < model.bones.size(); ++i)
    {
        XMVECTOR bindScale, bindRot, bindTrans;
        if (XMMatrixDecompose(&bindScale, &bindRot, &bindTrans, model.boneMatrices[i]))
        {
            XMStoreFloat3(&m_bindScales[i], bindScale);
            XMStoreFloat4(&m_bindRotations[i], XMQuaternionNormalize(bindRot));
            XMStoreFloat3(&m_bindTranslations[i], bindTrans);
        }
    }

    // Resolve the root/pelvis bone index used to scale whole-body vertical/root motion
    m_rootBoneIndex = -1;
    m_pelvisBoneIndex = -1;
    if (rootBoneIndex >= 0 && rootBoneIndex < static_cast<int>(model.bones.size()))
    {
        m_rootBoneIndex = rootBoneIndex;
    }
    else
    {
        auto containsCaseInsensitive = [](const std::wstring& hay, const wchar_t* needle) -> bool
        {
            std::wstring h = hay;
            std::wstring n = needle;
            for (wchar_t& ch : h) ch = towlower(ch);
            for (wchar_t& ch : n) ch = towlower(ch);
            return h.find(n) != std::wstring::npos;
        };
        const wchar_t* rootCandidates[] = { L"root", L"mixamorig:Hips", L"Hips", L"pelvis" };
        // Prefer exact bone name matches before substring fallback so child helpers (e.g. ik_foot_root) never shadow root.
        for (const wchar_t* cand : rootCandidates)
        {
            for (size_t i = 0; i < model.bones.size(); ++i)
            {
                if (_wcsicmp(model.bones[i].name.c_str(), cand) == 0)
                {
                    m_rootBoneIndex = static_cast<int>(i);
                    break;
                }
            }
            if (m_rootBoneIndex >= 0) break;
        }
        if (m_rootBoneIndex < 0)
        {
            for (const wchar_t* cand : rootCandidates)
            {
                for (size_t i = 0; i < model.bones.size(); ++i)
                {
                    if (containsCaseInsensitive(model.bones[i].name, cand))
                    {
                        m_rootBoneIndex = static_cast<int>(i);
                        break;
                    }
                }
                if (m_rootBoneIndex >= 0) break;
            }
        }
        if (m_rootBoneIndex < 0)
        {
            for (size_t i = 0; i < model.bones.size(); ++i)
            {
                if (model.bones[i].parentIndex == DirectX::ModelBone::c_Invalid)
                {
                    m_rootBoneIndex = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    // Track immediate child pelvis/hips under root so hip vertical bounce scales cleanly during retargeting.
    if (m_rootBoneIndex >= 0)
    {
        for (size_t i = 0; i < model.bones.size(); ++i)
        {
            if (static_cast<int>(i) == m_rootBoneIndex) continue;
            if (static_cast<int>(model.bones[i].parentIndex) != m_rootBoneIndex) continue;
            if (_wcsicmp(model.bones[i].name.c_str(), L"pelvis") == 0 ||
                _wcsicmp(model.bones[i].name.c_str(), L"hips") == 0)
            {
                m_pelvisBoneIndex = static_cast<int>(i);
                break;
            }
        }
    }

    // Compare total bound child bone lengths between target bind pose and source clip so crouch/jump start poses never skew root scale
    double targetLenSum = 0.0;
    double sourceLenSum = 0.0;
    if (header->NumAnimationKeys > 0)
    {
        for (size_t i = 0; i < model.bones.size(); ++i)
        {
            if (static_cast<int>(i) == m_rootBoneIndex) continue;
            if (model.bones[i].parentIndex == DirectX::ModelBone::c_Invalid) continue;
            const uint32_t track = m_boneToTrack[i];
            if (track == DirectX::ModelBone::c_Invalid) continue;

            const XMFLOAT3& bt = m_bindTranslations[i];
            const XMFLOAT3& st = frameData[track].pAnimationData[0].Translation;
            const float targetLen = std::sqrt(bt.x * bt.x + bt.y * bt.y + bt.z * bt.z);
            const float sourceLen = std::sqrt(st.x * st.x + st.y * st.y + st.z * st.z);
            targetLenSum += static_cast<double>(targetLen);
            sourceLenSum += static_cast<double>(sourceLen);
        }
    }
    if (targetLenSum > 0.001 && sourceLenSum > 0.001)
    {
        m_rootTranslationScale = std::clamp(static_cast<float>(targetLenSum / sourceLenSum), 0.25f, 4.0f);
    }
    else
    {
        m_rootTranslationScale = 1.0f;
    }

    // Activate generic runtime cross-skeleton retargeting when rigs differ in naming, spine topology, or rest-pose limb alignment.
    if (sourceSkeleton != nullptr && !sourceSkeleton->boneNames.empty())
    {
        const HEIN::SkeletonBindPose targetBind = HEIN::SkeletonRetargeter::BuildBindPoseFromModel(model);
        const HEIN::SkeletonProfile srcProfile = HEIN::SkeletonProfile::AutoDetectFromBoneNames(sourceSkeleton->boneNames);
        const HEIN::SkeletonProfile dstProfile = HEIN::SkeletonProfile::AutoDetectFromBoneNames(targetBind.boneNames);
        const bool shouldRetarget = (directHumanoidMatches < 6) ||
            NeedsCrossSkeletonRetarget(*sourceSkeleton, targetBind, srcProfile, dstProfile);
        if (shouldRetarget)
        {
            auto retargeter = std::make_unique<HEIN::SkeletonRetargeter>();
            if (retargeter->Build(*sourceSkeleton, targetBind, srcProfile, dstProfile))
            {
                m_sourceBoneToTrack.assign(sourceSkeleton->boneNames.size(), ModelBone::c_Invalid);
                for (size_t j = 0; j < header->NumFrames; ++j)
                {
                    wchar_t frameName[MAX_FRAME_NAME] = {};
                    MultiByteToWideChar(CP_UTF8, 0, frameData[j].FrameName, -1, frameName, MAX_FRAME_NAME);
                    for (size_t s = 0; s < sourceSkeleton->boneNames.size(); ++s)
                    {
                        if (_wcsicmp(frameName, sourceSkeleton->boneNames[s].c_str()) == 0)
                        {
                            m_sourceBoneToTrack[s] = static_cast<uint32_t>(j);
                            break;
                        }
                    }
                }
                const int srcRootIdx = retargeter->GetSourceRootBoneIndex();
                if (srcRootIdx >= 0 && static_cast<size_t>(srcRootIdx) < m_sourceBoneToTrack.size())
                {
                    m_sourceRootTrack = m_sourceBoneToTrack[static_cast<size_t>(srcRootIdx)];
                }
                m_rootTranslationScale = retargeter->GetHipHeightScale();
                m_retargeter = std::move(retargeter);
                result = true;
            }
        }
    }

    // Measure raw horizontal root travel across the clip so stationary sway clips keep hips unlocked.
    m_rootNetHorizDisplacement = 0.0f;
    m_rootHorizSpan = 0.0f;
    uint32_t dispRootTrack = DirectX::ModelBone::c_Invalid;
    if (m_retargeter != nullptr && m_sourceRootTrack != DirectX::ModelBone::c_Invalid)
    {
        dispRootTrack = m_sourceRootTrack;
    }
    else if (m_rootBoneIndex >= 0 && m_rootBoneIndex < static_cast<int>(m_boneToTrack.size()))
    {
        dispRootTrack = m_boneToTrack[static_cast<size_t>(m_rootBoneIndex)];
    }
    if (dispRootTrack != DirectX::ModelBone::c_Invalid && header->NumAnimationKeys >= 2)
    {
        const SDKANIMATION_DATA* keys = frameData[dispRootTrack].pAnimationData;
        float minX = keys[0].Translation.x;
        float maxX = minX;
        float minZ = keys[0].Translation.z;
        float maxZ = minZ;
        for (uint32_t k = 1; k < header->NumAnimationKeys; ++k)
        {
            minX = (std::min)(minX, keys[k].Translation.x);
            maxX = (std::max)(maxX, keys[k].Translation.x);
            minZ = (std::min)(minZ, keys[k].Translation.z);
            maxZ = (std::max)(maxZ, keys[k].Translation.z);
        }
        const float dxNet = keys[header->NumAnimationKeys - 1].Translation.x - keys[0].Translation.x;
        const float dzNet = keys[header->NumAnimationKeys - 1].Translation.z - keys[0].Translation.z;
        m_rootNetHorizDisplacement = std::sqrt(dxNet * dxNet + dzNet * dzNet);
        m_rootHorizSpan = std::sqrt((maxX - minX) * (maxX - minX) + (maxZ - minZ) * (maxZ - minZ));
    }

    // Allocate bone array
    m_animBones = ModelBone::MakeArray(model.bones.size());
    for (size_t i = 0; i < model.bones.size(); ++i)
    {
        m_animBones[i] = DirectX::XMMatrixIdentity();
    }
    return result;
}

// Update animation time
void AnimationSDKMESH::Update(float delta)
{
    m_animTime += delta;
}

_Use_decl_annotations_
void AnimationSDKMESH::Apply(const DirectX::Model& model, size_t nbones, XMMATRIX* boneTransforms) const
{
    assert(m_animData && m_animSize > 0);

    const SDKANIMATION_FILE_HEADER* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    SDKANIMATION_FRAME_DATA* frameData = reinterpret_cast<SDKANIMATION_FRAME_DATA*>(m_animData.get() + header->AnimationDataOffset);

    if (m_retargeter != nullptr)
    {
        static constexpr size_t STACK_CAP = 256;
        HEIN::BoneTRS stackBones[STACK_CAP];
        std::vector<HEIN::BoneTRS> heapBones;
        HEIN::BoneTRS* trsPtr = stackBones;
        if (nbones > STACK_CAP)
        {
            heapBones.resize(nbones);
            trsPtr = heapBones.data();
        }
        SampleLocalTRSAtTime(model, m_animTime, m_isLooping, nbones, trsPtr);
        const size_t safeCount = (std::min)(nbones, model.bones.size());
        for (size_t j = 0; j < safeCount; ++j)
        {
            m_animBones[j] = trsPtr[j].ToMatrix();
        }
        model.CopyAbsoluteBoneTransforms(nbones, m_animBones.get(), boneTransforms);
        return;
    }

    // Calculate keyframe interpolation
    float timeInTicks = static_cast<float>(header->AnimationFPS) * static_cast<float>(m_animTime);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    uint32_t tick1 = 0;
    uint32_t tick2 = 0;
    float lerpFactor = 0.0f;

    if (!m_isLooping && header->NumAnimationKeys > 0 && timeInTicks >= static_cast<float>(header->NumAnimationKeys - 1))
    {
        tick1 = header->NumAnimationKeys - 1;
        tick2 = tick1;
        lerpFactor = 0.0f;
    }
    else
    {
        tick1 = static_cast<uint32_t>(timeInTicks) % header->NumAnimationKeys;

        // Smooth interpolation when looping (if last frame, set next frame to 0)
        tick2 = (tick1 + 1 < header->NumAnimationKeys) ? (tick1 + 1) : (m_isLooping ? 0 : tick1);

        // Set interpolation factor
        lerpFactor = timeInTicks - std::floor(timeInTicks);
    }

    for (size_t j = 0; j < nbones; ++j)
    {
        if (m_boneToTrack[j] == ModelBone::c_Invalid)
        {
            m_animBones[j] = model.boneMatrices[j];
        }
        else
        {
            SDKANIMATION_FRAME_DATA* frame = &frameData[m_boneToTrack[j]];
            const SDKANIMATION_DATA* data1 = &frame->pAnimationData[tick1];
            const SDKANIMATION_DATA* data2 = &frame->pAnimationData[tick2];

            const DirectX::XMFLOAT3 fallbackTrans = (j < m_bindTranslations.size()) ? m_bindTranslations[j] : XMFLOAT3(0.0f, 0.0f, 0.0f);
            const DirectX::XMFLOAT4 fallbackRot = (j < m_bindRotations.size()) ? m_bindRotations[j] : XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f);
            const DirectX::XMFLOAT3 fallbackScale = (j < m_bindScales.size()) ? m_bindScales[j] : XMFLOAT3(1.0f, 1.0f, 1.0f);

            // Linear interpolation of position (Lerp)
            XMVECTOR position1 = SanitizeVector3(data1->Translation, fallbackTrans);
            XMVECTOR position2 = SanitizeVector3(data2->Translation, fallbackTrans);
            XMVECTOR interpolatedPosition = XMVectorLerp(position1, position2, lerpFactor);

            // Spherical linear interpolation of rotation (Slerp) with shortest-arc and NaN/zero guard
            XMVECTOR q1 = SanitizeQuaternion(data1->Orientation, fallbackRot);
            XMVECTOR q2 = SanitizeQuaternion(data2->Orientation, fallbackRot);
            if (XMVectorGetX(XMVector4Dot(q1, q2)) < 0.0f)
            {
                q2 = XMVectorNegate(q2);
            }
            XMVECTOR interpolatedRotation = XMQuaternionNormalize(XMQuaternionSlerp(q1, q2, lerpFactor));

            // Linear interpolation of scale (Lerp)
            XMVECTOR scale1 = SanitizeVector3(data1->Scaling, fallbackScale);
            XMVECTOR scale2 = SanitizeVector3(data2->Scaling, fallbackScale);
            XMVECTOR interpolatedScale = XMVectorLerp(scale1, scale2, lerpFactor);

            // Proportion-safe translation retargeting: scale root and child pelvis translation by skeleton ratio and preserve target child bone lengths
            if (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot)
            {
                if (static_cast<int>(j) == m_rootBoneIndex || static_cast<int>(j) == m_pelvisBoneIndex)
                {
                    interpolatedPosition = XMVectorScale(interpolatedPosition, m_rootTranslationScale);
                }
                else if (j < m_bindTranslations.size())
                {
                    interpolatedPosition = XMLoadFloat3(&m_bindTranslations[j]);
                    interpolatedScale = XMLoadFloat3(&m_bindScales[j]);
                }
            }

            // Fix matrix multiplication order (Scale x Rotation x Translation)
            XMMATRIX scale = XMMatrixScalingFromVector(interpolatedScale);
            XMMATRIX rotation = XMMatrixRotationQuaternion(interpolatedRotation);
            XMMATRIX translation = XMMatrixTranslationFromVector(interpolatedPosition);
            m_animBones[j] = scale * rotation * translation;
        }
    }

    // Apply absolute bone transformations
    model.CopyAbsoluteBoneTransforms(nbones, m_animBones.get(), boneTransforms);

    // Apply inverse bind pose matrix (prevent deformation) is currently commented out in original file
    //for (size_t index = 0; index < nbones; ++index)
    //{
        //boneTransforms[index] = XMMatrixMultiply(model.invBindPoseMatrices[index], boneTransforms[index]);
    //}
}

_Use_decl_annotations_
void AnimationSDKMESH::SampleLocalTRSAtTime(
    const DirectX::Model& model,
    double time,
    bool looping,
    size_t nbones,
    HEIN::BoneTRS* outBones
) const
{
    if (!m_animData || m_animSize == 0 || !outBones || nbones == 0 || model.bones.empty())
    {
        return;
    }

    const SDKANIMATION_FILE_HEADER* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    const SDKANIMATION_FRAME_DATA* frameData = reinterpret_cast<const SDKANIMATION_FRAME_DATA*>(m_animData.get() + header->AnimationDataOffset);

    float timeInTicks = static_cast<float>(header->AnimationFPS) * static_cast<float>(time);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    uint32_t tick1 = 0;
    uint32_t tick2 = 0;
    float lerpFactor = 0.0f;

    if (!looping && header->NumAnimationKeys > 0 && timeInTicks >= static_cast<float>(header->NumAnimationKeys - 1))
    {
        tick1 = header->NumAnimationKeys - 1;
        tick2 = tick1;
        lerpFactor = 0.0f;
    }
    else
    {
        tick1 = static_cast<uint32_t>(timeInTicks) % header->NumAnimationKeys;
        tick2 = (tick1 + 1 < header->NumAnimationKeys) ? (tick1 + 1) : (looping ? 0 : tick1);
        lerpFactor = timeInTicks - std::floor(timeInTicks);
    }

    if (m_retargeter != nullptr)
    {
        const HEIN::SkeletonBindPose& srcBind = m_retargeter->GetSourceBindPose();
        const size_t srcCount = srcBind.boneNames.size();
        static constexpr size_t STACK_CAP = 256;
        DirectX::SimpleMath::Vector3 srcPosStack[STACK_CAP];
        DirectX::SimpleMath::Quaternion srcRotStack[STACK_CAP];
        std::vector<DirectX::SimpleMath::Vector3> srcPosHeap;
        std::vector<DirectX::SimpleMath::Quaternion> srcRotHeap;
        DirectX::SimpleMath::Vector3* srcPosPtr = srcPosStack;
        DirectX::SimpleMath::Quaternion* srcRotPtr = srcRotStack;
        if (srcCount > STACK_CAP)
        {
            srcPosHeap.resize(srcCount);
            srcRotHeap.resize(srcCount);
            srcPosPtr = srcPosHeap.data();
            srcRotPtr = srcRotHeap.data();
        }

        for (size_t s = 0; s < srcCount; ++s)
        {
            const uint32_t track = (s < m_sourceBoneToTrack.size()) ? m_sourceBoneToTrack[s] : ModelBone::c_Invalid;
            if (track == ModelBone::c_Invalid)
            {
                srcPosPtr[s] = srcBind.bindTranslations[s];
                srcRotPtr[s] = srcBind.bindRotations[s];
                continue;
            }
            const SDKANIMATION_FRAME_DATA* frame = &frameData[track];
            const SDKANIMATION_DATA* data1 = &frame->pAnimationData[tick1];
            const SDKANIMATION_DATA* data2 = &frame->pAnimationData[tick2];
            const XMFLOAT3 fallbackTrans(srcBind.bindTranslations[s].x, srcBind.bindTranslations[s].y, srcBind.bindTranslations[s].z);
            const XMFLOAT4 fallbackRot(srcBind.bindRotations[s].x, srcBind.bindRotations[s].y, srcBind.bindRotations[s].z, srcBind.bindRotations[s].w);

            const XMVECTOR p1 = SanitizeVector3(data1->Translation, fallbackTrans);
            const XMVECTOR p2 = SanitizeVector3(data2->Translation, fallbackTrans);
            XMStoreFloat3(&srcPosPtr[s], XMVectorLerp(p1, p2, lerpFactor));

            XMVECTOR q1 = SanitizeQuaternion(data1->Orientation, fallbackRot);
            XMVECTOR q2 = SanitizeQuaternion(data2->Orientation, fallbackRot);
            if (XMVectorGetX(XMVector4Dot(q1, q2)) < 0.0f)
            {
                q2 = XMVectorNegate(q2);
            }
            XMStoreFloat4(&srcRotPtr[s], XMQuaternionNormalize(XMQuaternionSlerp(q1, q2, lerpFactor)));
        }

        const size_t safeCount = (std::min)(nbones, model.bones.size());
        m_retargeter->RetargetPose(srcPosPtr, srcRotPtr, srcCount, safeCount, outBones);
        return;
    }

    const size_t safeCount = (std::min)({ nbones, model.bones.size(), m_boneToTrack.size() });
    for (size_t j = 0; j < safeCount; ++j)
    {
        if (m_boneToTrack[j] == ModelBone::c_Invalid)
        {
            if (j < m_bindTranslations.size() && j < m_bindRotations.size() && j < m_bindScales.size())
            {
                outBones[j].translation = DirectX::SimpleMath::Vector3(m_bindTranslations[j]);
                outBones[j].rotation = DirectX::SimpleMath::Quaternion(m_bindRotations[j]);
                outBones[j].scale = DirectX::SimpleMath::Vector3(m_bindScales[j]);
            }
            else
            {
                outBones[j] = HEIN::BoneTRS::FromMatrix(model.boneMatrices[j]);
            }
            continue;
        }

        const SDKANIMATION_FRAME_DATA* frame = &frameData[m_boneToTrack[j]];
        const SDKANIMATION_DATA* data1 = &frame->pAnimationData[tick1];
        const SDKANIMATION_DATA* data2 = &frame->pAnimationData[tick2];

        const XMFLOAT3 fallbackTrans = (j < m_bindTranslations.size()) ? m_bindTranslations[j] : XMFLOAT3(0.0f, 0.0f, 0.0f);
        const XMFLOAT4 fallbackRot = (j < m_bindRotations.size()) ? m_bindRotations[j] : XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f);
        const XMFLOAT3 fallbackScale = (j < m_bindScales.size()) ? m_bindScales[j] : XMFLOAT3(1.0f, 1.0f, 1.0f);

        XMVECTOR position1 = SanitizeVector3(data1->Translation, fallbackTrans);
        XMVECTOR position2 = SanitizeVector3(data2->Translation, fallbackTrans);
        XMVECTOR interpolatedPosition = XMVectorLerp(position1, position2, lerpFactor);

        // Enforce shortest-arc hemisphere check and sanitize corrupt keys before SLERP.
        XMVECTOR q1 = SanitizeQuaternion(data1->Orientation, fallbackRot);
        XMVECTOR q2 = SanitizeQuaternion(data2->Orientation, fallbackRot);
        if (XMVectorGetX(XMVector4Dot(q1, q2)) < 0.0f)
        {
            q2 = XMVectorNegate(q2);
        }
        XMVECTOR interpolatedRotation = XMQuaternionNormalize(XMQuaternionSlerp(q1, q2, lerpFactor));

        XMVECTOR scale1 = SanitizeVector3(data1->Scaling, fallbackScale);
        XMVECTOR scale2 = SanitizeVector3(data2->Scaling, fallbackScale);
        XMVECTOR interpolatedScale = XMVectorLerp(scale1, scale2, lerpFactor);

        if (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot)
        {
            if (static_cast<int>(j) == m_rootBoneIndex || static_cast<int>(j) == m_pelvisBoneIndex)
            {
                interpolatedPosition = XMVectorScale(interpolatedPosition, m_rootTranslationScale);
            }
            else if (j < m_bindTranslations.size() && j < m_bindScales.size())
            {
                interpolatedPosition = XMLoadFloat3(&m_bindTranslations[j]);
                interpolatedScale = XMLoadFloat3(&m_bindScales[j]);
            }
        }

        XMStoreFloat3(&outBones[j].translation, interpolatedPosition);
        XMStoreFloat4(&outBones[j].rotation, interpolatedRotation);
        XMStoreFloat3(&outBones[j].scale, interpolatedScale);
    }
}

_Use_decl_annotations_
void AnimationSDKMESH::SampleLocalTRS(
    const DirectX::Model& model,
    size_t nbones,
    HEIN::BoneTRS* outBones
) const
{
    SampleLocalTRSAtTime(model, m_animTime, m_isLooping, nbones, outBones);
}

// Apply skin matrix (apply inverse bind pose matrix to prevent deformation)
void AnimationSDKMESH::ApplySkinMatrix(const DirectX::Model& model, size_t nbones, DirectX::XMMATRIX* outSkinningBones)
{
    // Apply inverse bind pose matrix (prevent deformation)
    for (size_t index = 0; index < nbones; ++index)
    {
        outSkinningBones[index] = XMMatrixMultiply(model.invBindPoseMatrices[index], outSkinningBones[index]);
    }
}

void AnimationSDKMESH::Release()
{
    m_animTime = 0.0;
    m_animSize = 0;
    m_animData.reset();
    m_boneToTrack.clear();
    m_animBones.reset();
    m_bindTranslations.clear();
    m_bindRotations.clear();
    m_bindScales.clear();
    m_rootTranslationScale = 1.0f;
    m_rootBoneIndex = -1;
    m_pelvisBoneIndex = -1;
    m_rootNetHorizDisplacement = 0.0f;
    m_rootHorizSpan = 0.0f;
    m_retargeter.reset();
    m_sourceBoneToTrack.clear();
    m_sourceRootTrack = DirectX::ModelBone::c_Invalid;
}

DirectX::SimpleMath::Vector3 AnimationSDKMESH::GetBindTranslation(int boneIndex) const
{
    if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= m_bindTranslations.size())
    {
        return DirectX::SimpleMath::Vector3::Zero;
    }
    const XMFLOAT3& t = m_bindTranslations[static_cast<size_t>(boneIndex)];
    return DirectX::SimpleMath::Vector3(t.x, t.y, t.z);
}

DirectX::SimpleMath::Quaternion AnimationSDKMESH::GetBindRotation(int boneIndex) const
{
    if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= m_bindRotations.size())
    {
        return DirectX::SimpleMath::Quaternion::Identity;
    }
    const XMFLOAT4& r = m_bindRotations[static_cast<size_t>(boneIndex)];
    DirectX::SimpleMath::Quaternion q(r.x, r.y, r.z, r.w);
    q.Normalize();
    return q;
}

DirectX::SimpleMath::Vector3 AnimationSDKMESH::GetRootTranslationAtKey(int boneIndex, uint32_t key) const
{
    if (!m_animData || boneIndex < 0 || boneIndex >= static_cast<int>(m_boneToTrack.size()))
        return DirectX::SimpleMath::Vector3::Zero;

    const bool useRetargetRoot = (m_retargeter != nullptr && m_sourceRootTrack != DirectX::ModelBone::c_Invalid && boneIndex == m_rootBoneIndex);
    const uint32_t track = useRetargetRoot ? m_sourceRootTrack : m_boneToTrack[boneIndex];
    if (track == DirectX::ModelBone::c_Invalid)
        return DirectX::SimpleMath::Vector3::Zero;

    const auto* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    if (!header || header->NumAnimationKeys == 0)
        return DirectX::SimpleMath::Vector3::Zero;

    uint32_t clampedKey = (key < header->NumAnimationKeys) ? key : (header->NumAnimationKeys - 1);
    const auto* frameData = reinterpret_cast<const SDKANIMATION_FRAME_DATA*>(m_animData.get() + header->AnimationDataOffset);
    const auto* keyData = &frameData[track].pAnimationData[clampedKey];
    DirectX::SimpleMath::Vector3 result(keyData->Translation.x, keyData->Translation.y, keyData->Translation.z);
    if (useRetargetRoot || (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot && boneIndex == m_rootBoneIndex))
    {
        result *= m_rootTranslationScale;
    }
    return result;
}

DirectX::SimpleMath::Vector3 AnimationSDKMESH::GetRootTranslationAtTime(int boneIndex, double time) const
{
    if (!m_animData || boneIndex < 0 || boneIndex >= static_cast<int>(m_boneToTrack.size()))
        return DirectX::SimpleMath::Vector3::Zero;

    const bool useRetargetRoot = (m_retargeter != nullptr && m_sourceRootTrack != DirectX::ModelBone::c_Invalid && boneIndex == m_rootBoneIndex);
    const uint32_t track = useRetargetRoot ? m_sourceRootTrack : m_boneToTrack[boneIndex];
    if (track == DirectX::ModelBone::c_Invalid)
        return DirectX::SimpleMath::Vector3::Zero;

    const auto* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    if (!header || header->NumAnimationKeys == 0 || header->AnimationFPS == 0)
        return DirectX::SimpleMath::Vector3::Zero;

    float timeInTicks = static_cast<float>(header->AnimationFPS) * static_cast<float>(time);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    uint32_t tick1 = static_cast<uint32_t>(timeInTicks);
    const auto* frameData = reinterpret_cast<const SDKANIMATION_FRAME_DATA*>(m_animData.get() + header->AnimationDataOffset);

    const float scale = (useRetargetRoot || (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot && boneIndex == m_rootBoneIndex))
        ? m_rootTranslationScale
        : 1.0f;

    // Extrapolate the final stride step across [nk-1, nk) when looping so velocity stays continuous at the loop seam.
    if (tick1 >= header->NumAnimationKeys - 1)
    {
        const auto* lastData = &frameData[track].pAnimationData[header->NumAnimationKeys - 1];
        DirectX::SimpleMath::Vector3 result(lastData->Translation.x, lastData->Translation.y, lastData->Translation.z);
        if (m_isLooping && header->NumAnimationKeys >= 2)
        {
            const auto* prevData = &frameData[track].pAnimationData[header->NumAnimationKeys - 2];
            const DirectX::SimpleMath::Vector3 prevPos(prevData->Translation.x, prevData->Translation.y, prevData->Translation.z);
            const float extraTicks = std::clamp(timeInTicks - static_cast<float>(header->NumAnimationKeys - 1), 0.0f, 1.0f);
            result += (result - prevPos) * extraTicks;
        }
        return result * scale;
    }

    uint32_t tick2 = tick1 + 1;
    float lerpFactor = timeInTicks - std::floor(timeInTicks);

    const auto* data1 = &frameData[track].pAnimationData[tick1];
    const auto* data2 = &frameData[track].pAnimationData[tick2];

    DirectX::XMVECTOR p1 = DirectX::XMLoadFloat3(&data1->Translation);
    DirectX::XMVECTOR p2 = DirectX::XMLoadFloat3(&data2->Translation);
    DirectX::XMVECTOR p = DirectX::XMVectorLerp(p1, p2, lerpFactor);
    DirectX::SimpleMath::Vector3 result;
    DirectX::XMStoreFloat3(&result, p);
    return result * scale;
}

DirectX::SimpleMath::Quaternion AnimationSDKMESH::GetRootRotationAtTime(int boneIndex, double time) const
{
    DirectX::SimpleMath::Quaternion bindRot = GetBindRotation(boneIndex);
    if (!m_animData || boneIndex < 0 || boneIndex >= static_cast<int>(m_boneToTrack.size()))
    {
        return bindRot;
    }

    const bool useRetargetRoot = (m_retargeter != nullptr && m_sourceRootTrack != DirectX::ModelBone::c_Invalid && boneIndex == m_rootBoneIndex);
    if (useRetargetRoot)
    {
        const int srcRootIdx = m_retargeter->GetSourceRootBoneIndex();
        const HEIN::SkeletonBindPose& srcBind = m_retargeter->GetSourceBindPose();
        if (srcRootIdx >= 0 && static_cast<size_t>(srcRootIdx) < srcBind.bindRotations.size())
        {
            bindRot = srcBind.bindRotations[static_cast<size_t>(srcRootIdx)];
        }
    }

    const uint32_t track = useRetargetRoot ? m_sourceRootTrack : m_boneToTrack[static_cast<size_t>(boneIndex)];
    if (track == DirectX::ModelBone::c_Invalid)
    {
        return bindRot;
    }

    const auto* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    if (!header || header->NumAnimationKeys == 0 || header->AnimationFPS == 0)
    {
        return bindRot;
    }

    float timeInTicks = static_cast<float>(header->AnimationFPS) * static_cast<float>(time);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    const auto* frameData = reinterpret_cast<const SDKANIMATION_FRAME_DATA*>(m_animData.get() + header->AnimationDataOffset);
    const XMFLOAT4 fallbackRot(bindRot.x, bindRot.y, bindRot.z, bindRot.w);
    uint32_t tick1 = static_cast<uint32_t>(timeInTicks);
    if (tick1 >= header->NumAnimationKeys - 1)
    {
        if (m_isLooping)
        {
            tick1 = tick1 % header->NumAnimationKeys;
        }
        else
        {
            const auto* lastData = &frameData[track].pAnimationData[header->NumAnimationKeys - 1];
            DirectX::SimpleMath::Quaternion out;
            XMStoreFloat4(&out, SanitizeQuaternion(lastData->Orientation, fallbackRot));
            return out;
        }
    }

    const uint32_t tick2 = (tick1 + 1 < header->NumAnimationKeys) ? (tick1 + 1) : (m_isLooping ? 0 : tick1);
    const float lerpFactor = timeInTicks - std::floor(timeInTicks);
    const auto* data1 = &frameData[track].pAnimationData[tick1];
    const auto* data2 = &frameData[track].pAnimationData[tick2];
    XMVECTOR q1 = SanitizeQuaternion(data1->Orientation, fallbackRot);
    XMVECTOR q2 = SanitizeQuaternion(data2->Orientation, fallbackRot);
    if (XMVectorGetX(XMVector4Dot(q1, q2)) < 0.0f)
    {
        q2 = XMVectorNegate(q2);
    }
    DirectX::SimpleMath::Quaternion out;
    XMStoreFloat4(&out, XMQuaternionNormalize(XMQuaternionSlerp(q1, q2, lerpFactor)));
    return out;
}

uint32_t AnimationSDKMESH::GetNumAnimationKeys() const
{
    if (!m_animData) return 0;
    const auto* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    return header ? header->NumAnimationKeys : 0;
}

uint32_t AnimationSDKMESH::GetAnimationFPS() const
{
    if (!m_animData) return 0;
    const auto* header = reinterpret_cast<const SDKANIMATION_FILE_HEADER*>(m_animData.get());
    return header ? header->AnimationFPS : 0;
}



//--------------------------------------------------------------------------------------
// Visual Studio Starter Kit CMO animation
//--------------------------------------------------------------------------------------
namespace
{
#pragma pack(push,1)

    struct Clip
    {
        float StartTime;
        float EndTime;
        uint32_t keys;
    };

    static_assert(sizeof(Clip) == 12, "CMO Mesh structure size incorrect");

    struct Keyframe
    {
        uint32_t BoneIndex;
        float Time;
        DirectX::XMFLOAT4X4 Transform;
    };
    static_assert(sizeof(Keyframe) == 72, "CMO Mesh structure size incorrect");

#pragma pack(pop)
}

AnimationCMO::AnimationCMO() noexcept :
    m_animTime(0.0f),
    m_startTime(0.0f),
    m_endTime(0.0f)
{
}

_Use_decl_annotations_
HRESULT AnimationCMO::Load(const wchar_t* fileName, size_t offset, const wchar_t* clipName)
{
    if (!fileName || !offset)
        return E_INVALIDARG;

    std::ifstream inFile(fileName, std::ios::in | std::ios::binary | std::ios::ate);
    if (!inFile)
        return E_FAIL;

    std::streampos length = inFile.tellg();
    if (!inFile)
        return E_FAIL;

    if (length > UINT32_MAX)
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

    inFile.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!inFile)
        return E_FAIL;

    std::streamoff remaining = length - static_cast<std::streamoff>(offset);

    if (remaining < sizeof(uint32_t))
        return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

    size_t dataSize = static_cast<size_t>(remaining);
    std::unique_ptr<uint8_t[]> blob(new (std::nothrow) uint8_t[dataSize]);
    if (!blob)
        return E_OUTOFMEMORY;

    inFile.read(reinterpret_cast<char*>(blob.get()), remaining);
    if (!inFile)
        return E_FAIL;

    inFile.close();

    const uint32_t* nClips = reinterpret_cast<const uint32_t*>(blob.get());
    size_t usedSize = sizeof(uint32_t);
    if (dataSize < usedSize)
        return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

    if (!nClips)
        return E_FAIL;

    for (size_t j = 0; j < *nClips; ++j)
    {
        // Clip name
        const uint32_t* nName = reinterpret_cast<const uint32_t*>(blob.get() + usedSize);
        usedSize += sizeof(uint32_t);
        if (dataSize < usedSize)
            return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

        const wchar_t* name = reinterpret_cast<const wchar_t*>(blob.get() + usedSize);

        usedSize += sizeof(wchar_t) * (*nName);
        if (dataSize < usedSize)
            return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

        const Clip* clip = reinterpret_cast<const Clip*>(blob.get() + usedSize);
        usedSize += sizeof(Clip);
        if (dataSize < usedSize)
            return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

        if (!clip->keys)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

        const Keyframe* keys = reinterpret_cast<const Keyframe*>(blob.get() + usedSize);
        usedSize += sizeof(Keyframe) * clip->keys;
        if (dataSize < usedSize)
            return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

        if (!clipName || _wcsicmp(clipName, name) == 0)
        {
            m_startTime = clip->StartTime;
            m_endTime = clip->EndTime;

            m_keys.resize(clip->keys);
            m_transforms = ModelBone::MakeArray(clip->keys);

            for (size_t k = 0; k < clip->keys; ++k)
            {
                m_keys[k].first = keys[k].BoneIndex;
                m_keys[k].second = keys[k].Time;
                m_transforms[k] = XMLoadFloat4x4(&keys[k].Transform);
            }
            return S_OK;
        }
    }
    return E_FAIL;
}

void AnimationCMO::Bind(const Model& model)
{
    assert(!m_keys.empty());

    m_animBones = ModelBone::MakeArray(model.bones.size());
    for (size_t i = 0; i < model.bones.size(); ++i)
    {
        m_animBones[i] = DirectX::XMMatrixIdentity();
    }
}

void AnimationCMO::Update(float delta)
{
    m_animTime += delta;
    if (m_animTime > m_endTime)
    {
        m_animTime -= m_endTime;
    }
}

_Use_decl_annotations_
void AnimationCMO::Apply(const Model& model, size_t nbones, XMMATRIX* boneTransforms) const
{
    assert(!m_keys.empty());

    if (!nbones || !boneTransforms)
    {
        throw std::invalid_argument("Bone transforms array required");
    }

    if (nbones < model.bones.size())
    {
        throw std::invalid_argument("Bone transforms array is too small");
    }

    if (model.bones.empty())
    {
        throw std::runtime_error("Model is missing bones");
    }

    // Compute local bone transforms
    model.CopyBoneTransformsTo(nbones, m_animBones.get());

    // Apply keyframes
    if (m_animTime >= m_startTime)
    {
        size_t k = 0;
        for (const Key& kit : m_keys)
        {
            if (kit.second > m_animTime)
            {
                break;
            }

            m_animBones[kit.first] = m_transforms[k];
            ++k;
        }
    }

    // Compute absolute locations
    model.CopyAbsoluteBoneTransforms(nbones, m_animBones.get(), boneTransforms);

    // Adjust for model's bind pose.
    for (size_t j = 0; j < nbones; ++j)
    {
        boneTransforms[j] = XMMatrixMultiply(model.invBindPoseMatrices[j], boneTransforms[j]);
    }
}