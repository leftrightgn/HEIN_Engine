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
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>

using namespace DX;
using namespace DirectX;

namespace DX
{
    struct QuantizedQuat48
    {
        // High bit of packed[0] and packed[1] encodes the 2-bit dropped largest-component index (0..3);
        // lower 15 bits per word store signed values in [-1/sqrt(2), +1/sqrt(2)].
        uint16_t packed[3] = {};
    };
    static_assert(sizeof(QuantizedQuat48) == 6, "Smallest-three packed quaternion must be 6 bytes");

    struct CompactBoneTrack
    {
        DirectX::XMFLOAT3 constT = { 0.0f, 0.0f, 0.0f };
        DirectX::XMFLOAT4 constQ = { 0.0f, 0.0f, 0.0f, 1.0f };
        DirectX::XMFLOAT3 constS = { 1.0f, 1.0f, 1.0f };
        uint32_t transOffset = UINT32_MAX; // UINT32_MAX => constant track (0 per-frame bytes)
        uint32_t rotOffset = UINT32_MAX;   // UINT32_MAX => constant track (0 per-frame bytes)
        uint32_t scaleOffset = UINT32_MAX; // UINT32_MAX => constant track (0 per-frame bytes)
    };

    struct CompactAnimData
    {
        uint32_t numFrames = 0;
        uint32_t numKeys = 0;
        uint32_t fps = 30;
        size_t compactBytes = 0;
        std::vector<std::string> frameNames;
        std::vector<CompactBoneTrack> tracks;
        std::vector<DirectX::XMFLOAT3> animTranslations;
        std::vector<QuantizedQuat48> animRotations;
        std::vector<DirectX::XMFLOAT3> animScales;
    };

    struct ModelBindPose
    {
        std::vector<DirectX::XMFLOAT3> translations;
        std::vector<DirectX::XMFLOAT4> rotations;
        std::vector<DirectX::XMFLOAT3> scales;
    };
}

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

    static constexpr float kInvSqrt2 = 0.7071067811865475244f;
    static constexpr float kQuat15Max = 32767.0f;

    std::unordered_map<std::wstring, std::weak_ptr<DX::CompactAnimData>> s_animCache;

    struct CachedBindPoseEntry
    {
        std::weak_ptr<DX::ModelBindPose> pose;
        size_t boneCount = 0;
        uint64_t hash = 0;
    };

    std::unordered_map<const DirectX::ModelBone*, CachedBindPoseEntry> s_bindPoseCache;

    uint64_t ComputeModelBindPoseHash(const DirectX::Model& model) noexcept
    {
        uint64_t h = 14695981039346656037ull;
        auto mixBytes = [&h](const void* data, size_t byteCount) noexcept
        {
            const uint8_t* ptr = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < byteCount; ++i)
            {
                h ^= ptr[i];
                h *= 1099511628211ull;
            }
        };
        const size_t boneCount = model.bones.size();
        mixBytes(&boneCount, sizeof(boneCount));
        for (size_t i = 0; i < boneCount; ++i)
        {
            const std::wstring& name = model.bones[i].name;
            mixBytes(name.data(), name.size() * sizeof(wchar_t));
            DirectX::XMFLOAT4X4 matF;
            XMStoreFloat4x4(&matF, model.boneMatrices[i]);
            mixBytes(&matF, sizeof(matF));
        }
        return h;
    }

    std::shared_ptr<const DX::ModelBindPose> GetOrBuildModelBindPose(const DirectX::Model& model)
    {
        const DirectX::ModelBone* key = model.bones.data();
        const size_t boneCount = model.bones.size();
        const uint64_t hash = ComputeModelBindPoseHash(model);

        auto it = s_bindPoseCache.find(key);
        if (it != s_bindPoseCache.end())
        {
            if (auto locked = it->second.pose.lock())
            {
                if (it->second.boneCount == boneCount && it->second.hash == hash)
                {
                    return locked;
                }
            }
        }

        for (auto cleanIt = s_bindPoseCache.begin(); cleanIt != s_bindPoseCache.end(); )
        {
            if (cleanIt->second.pose.expired())
            {
                cleanIt = s_bindPoseCache.erase(cleanIt);
            }
            else
            {
                ++cleanIt;
            }
        }

        auto pose = std::make_shared<DX::ModelBindPose>();
        pose->scales.resize(boneCount, DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f));
        pose->rotations.resize(boneCount, DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f));
        pose->translations.resize(boneCount, DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f));
        for (size_t i = 0; i < boneCount; ++i)
        {
            XMVECTOR bindScale, bindRot, bindTrans;
            if (XMMatrixDecompose(&bindScale, &bindRot, &bindTrans, model.boneMatrices[i]))
            {
                XMStoreFloat3(&pose->scales[i], bindScale);
                XMStoreFloat4(&pose->rotations[i], XMQuaternionNormalize(bindRot));
                XMStoreFloat3(&pose->translations[i], bindTrans);
            }
        }

        s_bindPoseCache[key] = CachedBindPoseEntry{ pose, boneCount, hash };
        return pose;
    }

    // Smallest-Three 48-bit quaternion packing: stores the 2-bit dominant axis index and three 15-bit components in [-1/sqrt(2), +1/sqrt(2)].
    inline DX::QuantizedQuat48 EncodeQuat48(const XMFLOAT4& raw) noexcept
    {
        float q[4] = { raw.x, raw.y, raw.z, raw.w };
        const float lenSq = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
        if (lenSq > 1e-8f)
        {
            const float invLen = 1.0f / std::sqrt(lenSq);
            q[0] *= invLen;
            q[1] *= invLen;
            q[2] *= invLen;
            q[3] *= invLen;
        }
        else
        {
            q[0] = 0.0f; q[1] = 0.0f; q[2] = 0.0f; q[3] = 1.0f;
        }

        uint32_t maxIdx = 0;
        float maxAbs = std::abs(q[0]);
        for (uint32_t i = 1; i < 4; ++i)
        {
            const float a = std::abs(q[i]);
            if (a > maxAbs)
            {
                maxAbs = a;
                maxIdx = i;
            }
        }
        if (q[maxIdx] < 0.0f)
        {
            q[0] = -q[0];
            q[1] = -q[1];
            q[2] = -q[2];
            q[3] = -q[3];
        }

        uint16_t u[3] = {};
        uint32_t outSlot = 0;
        for (uint32_t i = 0; i < 4; ++i)
        {
            if (i == maxIdx) continue;
            const float norm01 = std::clamp((q[i] / kInvSqrt2) * 0.5f + 0.5f, 0.0f, 1.0f);
            const int qi = std::clamp(static_cast<int>(std::lround(norm01 * kQuat15Max)), 0, 32767);
            u[outSlot++] = static_cast<uint16_t>(qi);
        }

        DX::QuantizedQuat48 result;
        result.packed[0] = static_cast<uint16_t>(u[0] | ((maxIdx & 1u) << 15));
        result.packed[1] = static_cast<uint16_t>(u[1] | (((maxIdx >> 1) & 1u) << 15));
        result.packed[2] = u[2];
        return result;
    }

    inline XMVECTOR DecodeQuat48(const DX::QuantizedQuat48& qq) noexcept
    {
        const uint32_t maxIdx = ((qq.packed[0] >> 15) & 1u) | (((qq.packed[1] >> 15) & 1u) << 1);
        const float c[3] =
        {
            ((static_cast<float>(qq.packed[0] & 0x7FFFu) / kQuat15Max) * 2.0f - 1.0f) * kInvSqrt2,
            ((static_cast<float>(qq.packed[1] & 0x7FFFu) / kQuat15Max) * 2.0f - 1.0f) * kInvSqrt2,
            ((static_cast<float>(qq.packed[2] & 0x7FFFu) / kQuat15Max) * 2.0f - 1.0f) * kInvSqrt2
        };
        const float sumSq = c[0] * c[0] + c[1] * c[1] + c[2] * c[2];
        const float missing = std::sqrt((std::max)(0.0f, 1.0f - sumSq));

        float out[4] = {};
        uint32_t srcSlot = 0;
        for (uint32_t i = 0; i < 4; ++i)
        {
            out[i] = (i == maxIdx) ? missing : c[srcSlot++];
        }
        return XMVectorSet(out[0], out[1], out[2], out[3]);
    }

    inline XMFLOAT3 ExtractTrackTranslationFloat(const DX::CompactAnimData& anim, uint32_t trackIndex, uint32_t key) noexcept
    {
        const DX::CompactBoneTrack& tr = anim.tracks[trackIndex];
        if (tr.transOffset == UINT32_MAX)
        {
            return tr.constT;
        }
        return anim.animTranslations[static_cast<size_t>(tr.transOffset) + key];
    }

    inline XMVECTOR SampleTrackTranslation(const DX::CompactAnimData& anim, uint32_t trackIndex, uint32_t key) noexcept
    {
        const DX::CompactBoneTrack& tr = anim.tracks[trackIndex];
        if (tr.transOffset == UINT32_MAX)
        {
            return XMLoadFloat3(&tr.constT);
        }
        return XMLoadFloat3(&anim.animTranslations[static_cast<size_t>(tr.transOffset) + key]);
    }

    inline XMVECTOR SampleTrackRotation(const DX::CompactAnimData& anim, uint32_t trackIndex, uint32_t key) noexcept
    {
        const DX::CompactBoneTrack& tr = anim.tracks[trackIndex];
        if (tr.rotOffset == UINT32_MAX)
        {
            return XMLoadFloat4(&tr.constQ);
        }
        return DecodeQuat48(anim.animRotations[static_cast<size_t>(tr.rotOffset) + key]);
    }

    inline XMVECTOR SampleTrackScale(const DX::CompactAnimData& anim, uint32_t trackIndex, uint32_t key) noexcept
    {
        const DX::CompactBoneTrack& tr = anim.tracks[trackIndex];
        if (tr.scaleOffset == UINT32_MAX)
        {
            return XMLoadFloat3(&tr.constS);
        }
        return XMLoadFloat3(&anim.animScales[static_cast<size_t>(tr.scaleOffset) + key]);
    }

    inline XMFLOAT4 SanitizeQuaternionFloat(const XMFLOAT4& raw, const XMFLOAT4& fallback) noexcept
    {
        if (std::isfinite(raw.x) && std::isfinite(raw.y) && std::isfinite(raw.z) && std::isfinite(raw.w))
        {
            const float lenSq = raw.x * raw.x + raw.y * raw.y + raw.z * raw.z + raw.w * raw.w;
            if (lenSq > 1e-6f && lenSq < 1e4f)
            {
                const float invLen = 1.0f / std::sqrt(lenSq);
                return XMFLOAT4(raw.x * invLen, raw.y * invLen, raw.z * invLen, raw.w * invLen);
            }
        }
        if (std::isfinite(fallback.x) && std::isfinite(fallback.y) && std::isfinite(fallback.z) && std::isfinite(fallback.w))
        {
            const float fbLenSq = fallback.x * fallback.x + fallback.y * fallback.y + fallback.z * fallback.z + fallback.w * fallback.w;
            if (fbLenSq > 1e-6f && fbLenSq < 1e4f)
            {
                const float invLen = 1.0f / std::sqrt(fbLenSq);
                return XMFLOAT4(fallback.x * invLen, fallback.y * invLen, fallback.z * invLen, fallback.w * invLen);
            }
        }
        return XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f);
    }

    inline XMFLOAT3 SanitizeVector3Float(const XMFLOAT3& raw, const XMFLOAT3& fallback) noexcept
    {
        if (std::isfinite(raw.x) && std::isfinite(raw.y) && std::isfinite(raw.z) &&
            std::abs(raw.x) < 1e5f && std::abs(raw.y) < 1e5f && std::abs(raw.z) < 1e5f)
        {
            return raw;
        }
        if (std::isfinite(fallback.x) && std::isfinite(fallback.y) && std::isfinite(fallback.z))
        {
            return fallback;
        }
        return XMFLOAT3(0.0f, 0.0f, 0.0f);
    }

    std::wstring ToLowerWideAsciiOrLocale(const wchar_t* s)
    {
        if (!s) return std::wstring();
        std::wstring out(s);
        for (wchar_t& ch : out)
        {
            ch = std::towlower(ch);
        }
        return out;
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

    auto cacheIt = s_animCache.find(cacheKey);
    if (cacheIt != s_animCache.end())
    {
        if (auto cachedEntry = cacheIt->second.lock())
        {
            if (cachedEntry->numKeys > 0 && cachedEntry->numFrames > 0)
            {
                m_animData = cachedEntry;
                m_animSize = cachedEntry->compactBytes;
                return S_OK;
            }
        }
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

    // Allocate temporary file read buffer (freed immediately after compact packing)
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

    const uint32_t numFrames = header->NumFrames;
    const uint32_t numKeys = header->NumAnimationKeys;
    const SDKANIMATION_FRAME_DATA* frameData = reinterpret_cast<const SDKANIMATION_FRAME_DATA*>(blob.get() + header->AnimationDataOffset);

    auto compact = std::make_shared<DX::CompactAnimData>();
    compact->numFrames = numFrames;
    compact->numKeys = numKeys;
    compact->fps = header->AnimationFPS;
    compact->frameNames.resize(numFrames);
    compact->tracks.resize(numFrames);

    std::vector<XMFLOAT3> tmpT(numKeys);
    std::vector<XMFLOAT4> tmpQ(numKeys);
    std::vector<XMFLOAT3> tmpS(numKeys);
    const XMFLOAT3 zeroT(0.0f, 0.0f, 0.0f);
    const XMFLOAT4 idQ(0.0f, 0.0f, 0.0f, 1.0f);
    const XMFLOAT3 oneS(1.0f, 1.0f, 1.0f);

    static constexpr float kConstPosEps = 1e-3f;
    static constexpr float kConstScaleEps = 1e-3f;
    static constexpr float kConstRotMinDot = 0.999999f;

    for (uint32_t j = 0; j < numFrames; ++j)
    {
        uint64_t offset = sizeof(SDKANIMATION_FILE_HEADER) + frameData[j].DataOffset;
        uint64_t end = offset + sizeof(SDKANIMATION_DATA) * uint64_t(numKeys);
        if (end > UINT32_MAX || end > uint64_t(length))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        const SDKANIMATION_DATA* srcKeys = reinterpret_cast<const SDKANIMATION_DATA*>(blob.get() + offset);
        const char* rawName = frameData[j].FrameName;
        size_t nameLen = 0;
        while (nameLen < MAX_FRAME_NAME && rawName[nameLen] != '\0')
        {
            ++nameLen;
        }
        compact->frameNames[j].assign(rawName, nameLen);

        tmpT[0] = SanitizeVector3Float(srcKeys[0].Translation, zeroT);
        tmpQ[0] = SanitizeQuaternionFloat(srcKeys[0].Orientation, idQ);
        tmpS[0] = SanitizeVector3Float(srcKeys[0].Scaling, oneS);

        bool tConst = true;
        bool rConst = true;
        bool sConst = true;
        for (uint32_t k = 1; k < numKeys; ++k)
        {
            const XMFLOAT3 tk = SanitizeVector3Float(srcKeys[k].Translation, tmpT[k - 1]);
            const XMFLOAT4 qk = SanitizeQuaternionFloat(srcKeys[k].Orientation, tmpQ[k - 1]);
            const XMFLOAT3 sk = SanitizeVector3Float(srcKeys[k].Scaling, tmpS[k - 1]);
            tmpT[k] = tk;
            tmpQ[k] = qk;
            tmpS[k] = sk;

            if (tConst && (
                std::abs(tk.x - tmpT[0].x) > kConstPosEps ||
                std::abs(tk.y - tmpT[0].y) > kConstPosEps ||
                std::abs(tk.z - tmpT[0].z) > kConstPosEps))
            {
                tConst = false;
            }
            if (sConst && (
                std::abs(sk.x - tmpS[0].x) > kConstScaleEps ||
                std::abs(sk.y - tmpS[0].y) > kConstScaleEps ||
                std::abs(sk.z - tmpS[0].z) > kConstScaleEps))
            {
                sConst = false;
            }
            if (rConst)
            {
                const float dot = std::abs(qk.x * tmpQ[0].x + qk.y * tmpQ[0].y + qk.z * tmpQ[0].z + qk.w * tmpQ[0].w);
                if (dot < kConstRotMinDot)
                {
                    rConst = false;
                }
            }
        }

        DX::CompactBoneTrack& dstTrack = compact->tracks[j];
        dstTrack.constT = tmpT[0];
        dstTrack.constQ = tmpQ[0];
        dstTrack.constS = tmpS[0];

        if (!tConst)
        {
            dstTrack.transOffset = static_cast<uint32_t>(compact->animTranslations.size());
            compact->animTranslations.insert(compact->animTranslations.end(), tmpT.begin(), tmpT.end());
        }
        if (!rConst)
        {
            dstTrack.rotOffset = static_cast<uint32_t>(compact->animRotations.size());
            compact->animRotations.reserve(compact->animRotations.size() + numKeys);
            for (uint32_t k = 0; k < numKeys; ++k)
            {
                compact->animRotations.push_back(EncodeQuat48(tmpQ[k]));
            }
        }
        if (!sConst)
        {
            dstTrack.scaleOffset = static_cast<uint32_t>(compact->animScales.size());
            compact->animScales.insert(compact->animScales.end(), tmpS.begin(), tmpS.end());
        }
    }

    compact->frameNames.shrink_to_fit();
    compact->tracks.shrink_to_fit();
    compact->animTranslations.shrink_to_fit();
    compact->animRotations.shrink_to_fit();
    compact->animScales.shrink_to_fit();

    size_t bytes = sizeof(DX::CompactAnimData);
    bytes += compact->frameNames.capacity() * sizeof(std::string);
    for (const std::string& fn : compact->frameNames)
    {
        bytes += fn.capacity();
    }
    bytes += compact->tracks.capacity() * sizeof(DX::CompactBoneTrack);
    bytes += compact->animTranslations.capacity() * sizeof(XMFLOAT3);
    bytes += compact->animRotations.capacity() * sizeof(DX::QuantizedQuat48);
    bytes += compact->animScales.capacity() * sizeof(XMFLOAT3);
    compact->compactBytes = bytes;

    for (auto cleanIt = s_animCache.begin(); cleanIt != s_animCache.end(); )
    {
        if (cleanIt->second.expired())
        {
            cleanIt = s_animCache.erase(cleanIt);
        }
        else
        {
            ++cleanIt;
        }
    }
    s_animCache[cacheKey] = compact;

    m_animData = compact;
    m_animSize = compact->compactBytes;
    return S_OK;
}

std::shared_ptr<const HEIN::SkeletonRetargeter> AnimationSDKMESH::CreateSharedRetargeter(
    const DirectX::Model& model,
    const std::shared_ptr<const HEIN::SkeletonBindPose>& sourceSkeleton
)
{
    if (model.bones.empty() || !sourceSkeleton || sourceSkeleton->boneNames.empty())
    {
        return nullptr;
    }

    std::unordered_set<std::wstring> sourceBoneSet;
    sourceBoneSet.reserve(sourceSkeleton->boneNames.size());
    for (const std::wstring& sname : sourceSkeleton->boneNames)
    {
        if (!sname.empty())
        {
            sourceBoneSet.insert(ToLowerWideAsciiOrLocale(sname.c_str()));
        }
    }

    size_t directHumanoidMatches = 0;
    for (const DirectX::ModelBone& bone : model.bones)
    {
        if (bone.name.empty() || _wcsicmp(bone.name.c_str(), L"RootNode") == 0) continue;
        if (sourceBoneSet.find(ToLowerWideAsciiOrLocale(bone.name.c_str())) != sourceBoneSet.end())
        {
            ++directHumanoidMatches;
        }
    }

    const HEIN::SkeletonBindPose targetBind = HEIN::SkeletonRetargeter::BuildBindPoseFromModel(model);
    const HEIN::SkeletonProfile srcProfile = HEIN::SkeletonProfile::AutoDetectFromBoneNames(sourceSkeleton->boneNames);
    const HEIN::SkeletonProfile dstProfile = HEIN::SkeletonProfile::AutoDetectFromBoneNames(targetBind.boneNames);
    const bool shouldRetarget = (directHumanoidMatches < 6) ||
        NeedsCrossSkeletonRetarget(*sourceSkeleton, targetBind, srcProfile, dstProfile);
    if (!shouldRetarget)
    {
        return nullptr;
    }

    auto retargeter = std::make_shared<HEIN::SkeletonRetargeter>();
    if (!retargeter->Build(*sourceSkeleton, targetBind, srcProfile, dstProfile))
    {
        return nullptr;
    }
    return retargeter;
}

// Bind model and bones
bool AnimationSDKMESH::Bind(
    const Model& model,
    TranslationRetargetMode retargetMode,
    int rootBoneIndex,
    std::shared_ptr<const HEIN::SkeletonBindPose> sourceSkeleton,
    std::shared_ptr<const HEIN::SkeletonRetargeter> sharedRetargeter,
    bool allowAutoRetarget
)
{
    assert(m_animData && m_animSize > 0);

    if (model.bones.empty())
        return false;

    m_retargetMode = retargetMode;
    m_retargeter.reset();
    m_sourceBoneToTrack.clear();
    m_sourceRootTrack = ModelBone::c_Invalid;

    const DX::CompactAnimData* anim = m_animData.get();
    assert(anim != nullptr);

    if (anim->numKeys > 0 && anim->fps > 0)
    {
        // Calculate animation end time
        m_endTime = static_cast<float>(anim->numKeys) / static_cast<float>(anim->fps);
    }
    else
    {
        // Set to 0 if data is invalid
        m_endTime = 0.0f;
    }

    m_boneToTrack.assign(model.bones.size(), ModelBone::c_Invalid);

    // Hash frame track names once in lowercase so bone mapping across 250+ clips avoids O(F * B) string scans
    std::unordered_map<std::wstring, uint32_t> frameNameToTrack;
    frameNameToTrack.reserve(anim->numFrames);
    for (size_t j = 0; j < anim->frameNames.size(); ++j)
    {
        if (anim->frameNames[j].empty()) continue;
        wchar_t frameName[MAX_FRAME_NAME] = {};
        MultiByteToWideChar(CP_UTF8, 0, anim->frameNames[j].c_str(), -1, frameName, MAX_FRAME_NAME);
        if (frameName[0] != L'\0')
        {
            frameNameToTrack[ToLowerWideAsciiOrLocale(frameName)] = static_cast<uint32_t>(j);
        }
    }

    bool result = false;
    for (size_t count = 0; count < model.bones.size(); ++count)
    {
        const auto it = frameNameToTrack.find(ToLowerWideAsciiOrLocale(model.bones[count].name.c_str()));
        if (it != frameNameToTrack.end())
        {
            m_boneToTrack[count] = it->second;
            result = true;
        }
    }

    // Share one ModelBindPose across every clip bound to this skeleton instead of cloning bind arrays per clip
    m_bindPose = GetOrBuildModelBindPose(model);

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
    if (anim->numKeys > 0 && m_bindPose)
    {
        for (size_t i = 0; i < model.bones.size(); ++i)
        {
            if (static_cast<int>(i) == m_rootBoneIndex) continue;
            if (model.bones[i].parentIndex == DirectX::ModelBone::c_Invalid) continue;
            const uint32_t track = m_boneToTrack[i];
            if (track == DirectX::ModelBone::c_Invalid || track >= anim->tracks.size()) continue;

            const XMFLOAT3& bt = m_bindPose->translations[i];
            const XMFLOAT3& st = anim->tracks[track].constT;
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

    // Reuse prebuilt shared retargeter when provided, otherwise auto-build only when allowed.
    std::shared_ptr<const HEIN::SkeletonRetargeter> resolvedRetargeter = sharedRetargeter;
    if (resolvedRetargeter == nullptr && allowAutoRetarget && sourceSkeleton != nullptr && !sourceSkeleton->boneNames.empty())
    {
        resolvedRetargeter = CreateSharedRetargeter(model, sourceSkeleton);
    }
    if (resolvedRetargeter != nullptr)
    {
        const HEIN::SkeletonBindPose& srcBind = resolvedRetargeter->GetSourceBindPose();
        m_sourceBoneToTrack.assign(srcBind.boneNames.size(), ModelBone::c_Invalid);
        for (size_t s = 0; s < srcBind.boneNames.size(); ++s)
        {
            const auto it = frameNameToTrack.find(ToLowerWideAsciiOrLocale(srcBind.boneNames[s].c_str()));
            if (it != frameNameToTrack.end())
            {
                m_sourceBoneToTrack[s] = it->second;
            }
        }
        const int srcRootIdx = resolvedRetargeter->GetSourceRootBoneIndex();
        if (srcRootIdx >= 0 && static_cast<size_t>(srcRootIdx) < m_sourceBoneToTrack.size())
        {
            m_sourceRootTrack = m_sourceBoneToTrack[static_cast<size_t>(srcRootIdx)];
        }
        m_rootTranslationScale = resolvedRetargeter->GetHipHeightScale();
        m_retargeter = std::move(resolvedRetargeter);
        result = true;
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
    if (dispRootTrack != DirectX::ModelBone::c_Invalid && dispRootTrack < anim->tracks.size() && anim->numKeys >= 2)
    {
        const XMFLOAT3 tStart = ExtractTrackTranslationFloat(*anim, dispRootTrack, 0);
        const XMFLOAT3 tEnd = ExtractTrackTranslationFloat(*anim, dispRootTrack, anim->numKeys - 1);
        float minX = tStart.x;
        float maxX = minX;
        float minZ = tStart.z;
        float maxZ = minZ;
        for (uint32_t k = 1; k < anim->numKeys; ++k)
        {
            const XMFLOAT3 tk = ExtractTrackTranslationFloat(*anim, dispRootTrack, k);
            minX = (std::min)(minX, tk.x);
            maxX = (std::max)(maxX, tk.x);
            minZ = (std::min)(minZ, tk.z);
            maxZ = (std::max)(maxZ, tk.z);
        }
        const float dxNet = tEnd.x - tStart.x;
        const float dzNet = tEnd.z - tStart.z;
        m_rootNetHorizDisplacement = std::sqrt(dxNet * dxNet + dzNet * dzNet);
        m_rootHorizSpan = std::sqrt((maxX - minX) * (maxX - minX) + (maxZ - minZ) * (maxZ - minZ));
    }

    // Defer m_animBones allocation until Apply() so modern TRS-sampled clips keep zero matrix scratch memory.
    m_animBones.reset();
    m_animBoneCount = 0;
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
    const DX::CompactAnimData* anim = m_animData.get();
    if (!anim || anim->numKeys == 0) return;

    const size_t requiredBones = (std::max)(nbones, model.bones.size());
    if (!m_animBones || m_animBoneCount != requiredBones)
    {
        m_animBoneCount = requiredBones;
        m_animBones = ModelBone::MakeArray(m_animBoneCount);
        for (size_t i = 0; i < m_animBoneCount; ++i)
        {
            m_animBones[i] = DirectX::XMMatrixIdentity();
        }
    }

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
    float timeInTicks = static_cast<float>(anim->fps) * static_cast<float>(m_animTime);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    uint32_t tick1 = 0;
    uint32_t tick2 = 0;
    float lerpFactor = 0.0f;

    if (!m_isLooping && anim->numKeys > 0 && timeInTicks >= static_cast<float>(anim->numKeys - 1))
    {
        tick1 = anim->numKeys - 1;
        tick2 = tick1;
        lerpFactor = 0.0f;
    }
    else
    {
        tick1 = static_cast<uint32_t>(timeInTicks) % anim->numKeys;

        // Smooth interpolation when looping (if last frame, set next frame to 0)
        tick2 = (tick1 + 1 < anim->numKeys) ? (tick1 + 1) : (m_isLooping ? 0 : tick1);

        // Set interpolation factor
        lerpFactor = timeInTicks - std::floor(timeInTicks);
    }

    for (size_t j = 0; j < nbones; ++j)
    {
        const uint32_t trackIdx = (j < m_boneToTrack.size()) ? m_boneToTrack[j] : ModelBone::c_Invalid;
        if (trackIdx == ModelBone::c_Invalid || trackIdx >= anim->tracks.size())
        {
            m_animBones[j] = model.boneMatrices[j];
        }
        else
        {
            // Linear interpolation of position (Lerp)
            const XMVECTOR position1 = SampleTrackTranslation(*anim, trackIdx, tick1);
            const XMVECTOR position2 = SampleTrackTranslation(*anim, trackIdx, tick2);
            XMVECTOR interpolatedPosition = XMVectorLerp(position1, position2, lerpFactor);

            // Spherical linear interpolation of rotation (Slerp) with shortest-arc hemisphere check
            const XMVECTOR q1 = SampleTrackRotation(*anim, trackIdx, tick1);
            XMVECTOR q2 = SampleTrackRotation(*anim, trackIdx, tick2);
            if (XMVectorGetX(XMVector4Dot(q1, q2)) < 0.0f)
            {
                q2 = XMVectorNegate(q2);
            }
            const XMVECTOR interpolatedRotation = XMQuaternionNormalize(XMQuaternionSlerp(q1, q2, lerpFactor));

            // Linear interpolation of scale (Lerp)
            const XMVECTOR scale1 = SampleTrackScale(*anim, trackIdx, tick1);
            const XMVECTOR scale2 = SampleTrackScale(*anim, trackIdx, tick2);
            XMVECTOR interpolatedScale = XMVectorLerp(scale1, scale2, lerpFactor);

            // Proportion-safe translation retargeting: scale root and child pelvis translation by skeleton ratio and preserve target child bone lengths
            if (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot)
            {
                if (static_cast<int>(j) == m_rootBoneIndex || static_cast<int>(j) == m_pelvisBoneIndex)
                {
                    interpolatedPosition = XMVectorScale(interpolatedPosition, m_rootTranslationScale);
                }
                else if (m_bindPose && j < m_bindPose->translations.size())
                {
                    interpolatedPosition = XMLoadFloat3(&m_bindPose->translations[j]);
                    interpolatedScale = XMLoadFloat3(&m_bindPose->scales[j]);
                }
            }

            // Fix matrix multiplication order (Scale x Rotation x Translation)
            const XMMATRIX scale = XMMatrixScalingFromVector(interpolatedScale);
            const XMMATRIX rotation = XMMatrixRotationQuaternion(interpolatedRotation);
            const XMMATRIX translation = XMMatrixTranslationFromVector(interpolatedPosition);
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

    const DX::CompactAnimData* anim = m_animData.get();
    if (!anim || anim->numKeys == 0 || anim->fps == 0)
    {
        return;
    }

    float timeInTicks = static_cast<float>(anim->fps) * static_cast<float>(time);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    uint32_t tick1 = 0;
    uint32_t tick2 = 0;
    float lerpFactor = 0.0f;

    if (!looping && anim->numKeys > 0 && timeInTicks >= static_cast<float>(anim->numKeys - 1))
    {
        tick1 = anim->numKeys - 1;
        tick2 = tick1;
        lerpFactor = 0.0f;
    }
    else
    {
        tick1 = static_cast<uint32_t>(timeInTicks) % anim->numKeys;
        tick2 = (tick1 + 1 < anim->numKeys) ? (tick1 + 1) : (looping ? 0 : tick1);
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
            if (track == ModelBone::c_Invalid || track >= anim->tracks.size())
            {
                srcPosPtr[s] = srcBind.bindTranslations[s];
                srcRotPtr[s] = srcBind.bindRotations[s];
                continue;
            }

            const XMVECTOR p1 = SampleTrackTranslation(*anim, track, tick1);
            const XMVECTOR p2 = SampleTrackTranslation(*anim, track, tick2);
            XMStoreFloat3(&srcPosPtr[s], XMVectorLerp(p1, p2, lerpFactor));

            const XMVECTOR q1 = SampleTrackRotation(*anim, track, tick1);
            XMVECTOR q2 = SampleTrackRotation(*anim, track, tick2);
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
        const uint32_t trackIdx = m_boneToTrack[j];
        if (trackIdx == ModelBone::c_Invalid || trackIdx >= anim->tracks.size())
        {
            if (m_bindPose && j < m_bindPose->translations.size() && j < m_bindPose->rotations.size() && j < m_bindPose->scales.size())
            {
                outBones[j].translation = DirectX::SimpleMath::Vector3(m_bindPose->translations[j]);
                outBones[j].rotation = DirectX::SimpleMath::Quaternion(m_bindPose->rotations[j]);
                outBones[j].scale = DirectX::SimpleMath::Vector3(m_bindPose->scales[j]);
            }
            else
            {
                outBones[j] = HEIN::BoneTRS::FromMatrix(model.boneMatrices[j]);
            }
            continue;
        }

        const XMVECTOR position1 = SampleTrackTranslation(*anim, trackIdx, tick1);
        const XMVECTOR position2 = SampleTrackTranslation(*anim, trackIdx, tick2);
        XMVECTOR interpolatedPosition = XMVectorLerp(position1, position2, lerpFactor);

        // Enforce shortest-arc hemisphere check before SLERP across compressed dominant-component flips.
        const XMVECTOR q1 = SampleTrackRotation(*anim, trackIdx, tick1);
        XMVECTOR q2 = SampleTrackRotation(*anim, trackIdx, tick2);
        if (XMVectorGetX(XMVector4Dot(q1, q2)) < 0.0f)
        {
            q2 = XMVectorNegate(q2);
        }
        const XMVECTOR interpolatedRotation = XMQuaternionNormalize(XMQuaternionSlerp(q1, q2, lerpFactor));

        const XMVECTOR scale1 = SampleTrackScale(*anim, trackIdx, tick1);
        const XMVECTOR scale2 = SampleTrackScale(*anim, trackIdx, tick2);
        XMVECTOR interpolatedScale = XMVectorLerp(scale1, scale2, lerpFactor);

        if (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot)
        {
            if (static_cast<int>(j) == m_rootBoneIndex || static_cast<int>(j) == m_pelvisBoneIndex)
            {
                interpolatedPosition = XMVectorScale(interpolatedPosition, m_rootTranslationScale);
            }
            else if (m_bindPose && j < m_bindPose->translations.size() && j < m_bindPose->scales.size())
            {
                interpolatedPosition = XMLoadFloat3(&m_bindPose->translations[j]);
                interpolatedScale = XMLoadFloat3(&m_bindPose->scales[j]);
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
    m_animBoneCount = 0;
    m_bindPose.reset();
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
    if (!m_bindPose || boneIndex < 0 || static_cast<size_t>(boneIndex) >= m_bindPose->translations.size())
    {
        return DirectX::SimpleMath::Vector3::Zero;
    }
    const XMFLOAT3& t = m_bindPose->translations[static_cast<size_t>(boneIndex)];
    return DirectX::SimpleMath::Vector3(t.x, t.y, t.z);
}

DirectX::SimpleMath::Quaternion AnimationSDKMESH::GetBindRotation(int boneIndex) const
{
    if (!m_bindPose || boneIndex < 0 || static_cast<size_t>(boneIndex) >= m_bindPose->rotations.size())
    {
        return DirectX::SimpleMath::Quaternion::Identity;
    }
    const XMFLOAT4& r = m_bindPose->rotations[static_cast<size_t>(boneIndex)];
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
    const DX::CompactAnimData* anim = m_animData.get();
    if (!anim || track == DirectX::ModelBone::c_Invalid || track >= anim->tracks.size() || anim->numKeys == 0)
        return DirectX::SimpleMath::Vector3::Zero;

    const uint32_t clampedKey = (key < anim->numKeys) ? key : (anim->numKeys - 1);
    const XMFLOAT3 kt = ExtractTrackTranslationFloat(*anim, track, clampedKey);
    DirectX::SimpleMath::Vector3 result(kt.x, kt.y, kt.z);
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
    const DX::CompactAnimData* anim = m_animData.get();
    if (!anim || track == DirectX::ModelBone::c_Invalid || track >= anim->tracks.size() || anim->numKeys == 0 || anim->fps == 0)
        return DirectX::SimpleMath::Vector3::Zero;

    float timeInTicks = static_cast<float>(anim->fps) * static_cast<float>(time);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    const uint32_t tick1 = static_cast<uint32_t>(timeInTicks);
    const float scale = (useRetargetRoot || (m_retargetMode == TranslationRetargetMode::SkeletonScaledRoot && boneIndex == m_rootBoneIndex))
        ? m_rootTranslationScale
        : 1.0f;

    // Extrapolate the final stride step across [nk-1, nk) when looping so velocity stays continuous at the loop seam.
    if (tick1 >= anim->numKeys - 1)
    {
        const XMFLOAT3 lastT = ExtractTrackTranslationFloat(*anim, track, anim->numKeys - 1);
        DirectX::SimpleMath::Vector3 result(lastT.x, lastT.y, lastT.z);
        if (m_isLooping && anim->numKeys >= 2)
        {
            const XMFLOAT3 prevT = ExtractTrackTranslationFloat(*anim, track, anim->numKeys - 2);
            const DirectX::SimpleMath::Vector3 prevPos(prevT.x, prevT.y, prevT.z);
            const float extraTicks = std::clamp(timeInTicks - static_cast<float>(anim->numKeys - 1), 0.0f, 1.0f);
            result += (result - prevPos) * extraTicks;
        }
        return result * scale;
    }

    const uint32_t tick2 = tick1 + 1;
    const float lerpFactor = timeInTicks - std::floor(timeInTicks);
    const XMVECTOR p1 = SampleTrackTranslation(*anim, track, tick1);
    const XMVECTOR p2 = SampleTrackTranslation(*anim, track, tick2);
    DirectX::SimpleMath::Vector3 result;
    DirectX::XMStoreFloat3(&result, DirectX::XMVectorLerp(p1, p2, lerpFactor));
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
    const DX::CompactAnimData* anim = m_animData.get();
    if (!anim || track == DirectX::ModelBone::c_Invalid || track >= anim->tracks.size() || anim->numKeys == 0 || anim->fps == 0)
    {
        return bindRot;
    }

    float timeInTicks = static_cast<float>(anim->fps) * static_cast<float>(time);
    if (timeInTicks < 0.0f) timeInTicks = 0.0f;

    uint32_t tick1 = static_cast<uint32_t>(timeInTicks);
    if (tick1 >= anim->numKeys - 1)
    {
        if (m_isLooping)
        {
            tick1 = tick1 % anim->numKeys;
        }
        else
        {
            DirectX::SimpleMath::Quaternion out;
            XMStoreFloat4(&out, XMQuaternionNormalize(SampleTrackRotation(*anim, track, anim->numKeys - 1)));
            return out;
        }
    }

    const uint32_t tick2 = (tick1 + 1 < anim->numKeys) ? (tick1 + 1) : (m_isLooping ? 0 : tick1);
    const float lerpFactor = timeInTicks - std::floor(timeInTicks);
    const XMVECTOR q1 = SampleTrackRotation(*anim, track, tick1);
    XMVECTOR q2 = SampleTrackRotation(*anim, track, tick2);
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
    return m_animData ? m_animData->numKeys : 0;
}

uint32_t AnimationSDKMESH::GetAnimationFPS() const
{
    return m_animData ? m_animData->fps : 0;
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