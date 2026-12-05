#include "pch.h"
#include "SkeletonRetargeter.h"
#include "../Assets/AssetRegistry.h"
#include "../Common/StringUtils.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <unordered_map>

namespace HEIN
{
#pragma pack(push, 8)
	struct SdkMeshBinaryHeader
	{
		uint32_t Version;
		uint8_t IsBigEndian;
		uint64_t HeaderSize;
		uint64_t NonBufferDataSize;
		uint64_t BufferDataSize;
		uint32_t NumVertexBuffers;
		uint32_t NumIndexBuffers;
		uint32_t NumMeshes;
		uint32_t NumTotalSubsets;
		uint32_t NumFrames;
		uint32_t NumMaterials;
		uint64_t VertexStreamHeadersOffset;
		uint64_t IndexStreamHeadersOffset;
		uint64_t MeshDataOffset;
		uint64_t SubsetDataOffset;
		uint64_t FrameDataOffset;
		uint64_t MaterialDataOffset;
	};

	struct SdkMeshBinaryFrame
	{
		char Name[100];
		uint32_t Mesh;
		uint32_t ParentFrame;
		uint32_t ChildFrame;
		uint32_t SiblingFrame;
		DirectX::XMFLOAT4X4 Matrix;
		uint32_t AnimationDataIndex;
	};
#pragma pack(pop)

	static_assert(offsetof(SdkMeshBinaryHeader, FrameDataOffset) == 88, "SDKMESH header FrameDataOffset mismatch");
	static_assert(sizeof(SdkMeshBinaryFrame) == 184, "SDKMESH frame size mismatch");

	static bool EqualsIgnoreCaseW(const std::wstring& a, const std::wstring& b)
	{
		if (a.size() != b.size()) return false;
		for (size_t i = 0; i < a.size(); ++i)
		{
			if (std::towlower(a[i]) != std::towlower(b[i])) return false;
		}
		return true;
	}

	static bool ContainsIgnoreCaseW(const std::wstring& haystack, const wchar_t* needle)
	{
		if (!needle || needle[0] == L'\0') return false;
		std::wstring lowerHay = haystack;
		std::wstring lowerNeedle = needle;
		for (wchar_t& ch : lowerHay) ch = std::towlower(ch);
		for (wchar_t& ch : lowerNeedle) ch = std::towlower(ch);
		return lowerHay.find(lowerNeedle) != std::wstring::npos;
	}

	static int FindBoneIndexExact(const std::vector<std::wstring>& boneNames, const std::wstring& name)
	{
		if (name.empty()) return -1;
		for (size_t i = 0; i < boneNames.size(); ++i)
		{
			if (EqualsIgnoreCaseW(boneNames[i], name)) return static_cast<int>(i);
		}
		return -1;
	}

	static void BuildTopologicalOrder(const std::vector<int>& parentIndices, std::vector<int>& outOrder)
	{
		const size_t count = parentIndices.size();
		outOrder.clear();
		outOrder.reserve(count);
		std::vector<uint8_t> visited(count, 0);

		for (size_t i = 0; i < count; ++i)
		{
			if (visited[i]) continue;
			int stack[256];
			size_t depth = 0;
			int curr = static_cast<int>(i);
			while (curr >= 0 && static_cast<size_t>(curr) < count && !visited[static_cast<size_t>(curr)] && depth < 256)
			{
				stack[depth++] = curr;
				curr = parentIndices[static_cast<size_t>(curr)];
			}
			for (size_t k = depth; k > 0; --k)
			{
				const int node = stack[k - 1];
				if (!visited[static_cast<size_t>(node)])
				{
					visited[static_cast<size_t>(node)] = 1;
					outOrder.push_back(node);
				}
			}
		}
	}

	static DirectX::XMVECTOR ComputeMinArcQuat(DirectX::FXMVECTOR dirFrom, DirectX::FXMVECTOR dirTo) noexcept
	{
		const DirectX::XMVECTOR a = DirectX::XMVector3Normalize(dirFrom);
		const DirectX::XMVECTOR b = DirectX::XMVector3Normalize(dirTo);
		const float dot = std::clamp(DirectX::XMVectorGetX(DirectX::XMVector3Dot(a, b)), -1.0f, 1.0f);
		if (dot > 0.9999f)
		{
			return DirectX::XMQuaternionIdentity();
		}
		if (dot < -0.9999f)
		{
			DirectX::XMVECTOR ortho = DirectX::XMVector3Cross(DirectX::XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), a);
			if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(ortho)) < 1e-6f)
			{
				ortho = DirectX::XMVector3Cross(DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), a);
			}
			return DirectX::XMQuaternionRotationAxis(DirectX::XMVector3Normalize(ortho), DirectX::XM_PI);
		}
		const DirectX::XMVECTOR axis = DirectX::XMVector3Cross(a, b);
		const float w = 1.0f + dot;
		return DirectX::XMQuaternionNormalize(
			DirectX::XMVectorSet(
				DirectX::XMVectorGetX(axis),
				DirectX::XMVectorGetY(axis),
				DirectX::XMVectorGetZ(axis),
				w
			)
		);
	}

	// Match both primary limb direction and secondary anatomical plane so wrists and elbows do not twist across rest poses.
	static DirectX::XMVECTOR ComputeFrameAlignQuat(
		DirectX::FXMVECTOR priFrom,
		DirectX::FXMVECTOR secFrom,
		DirectX::FXMVECTOR priTo,
		DirectX::FXMVECTOR secTo
	) noexcept
	{
		const DirectX::XMVECTOR x1 = DirectX::XMVector3Normalize(priFrom);
		const DirectX::XMVECTOR z1Raw = DirectX::XMVector3Cross(x1, DirectX::XMVector3Normalize(secFrom));
		if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(z1Raw)) < 1e-8f)
		{
			return ComputeMinArcQuat(priFrom, priTo);
		}
		const DirectX::XMVECTOR z1 = DirectX::XMVector3Normalize(z1Raw);
		const DirectX::XMVECTOR y1 = DirectX::XMVector3Normalize(DirectX::XMVector3Cross(z1, x1));

		const DirectX::XMVECTOR x2 = DirectX::XMVector3Normalize(priTo);
		const DirectX::XMVECTOR z2Raw = DirectX::XMVector3Cross(x2, DirectX::XMVector3Normalize(secTo));
		if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(z2Raw)) < 1e-8f)
		{
			return ComputeMinArcQuat(priFrom, priTo);
		}
		const DirectX::XMVECTOR z2 = DirectX::XMVector3Normalize(z2Raw);
		const DirectX::XMVECTOR y2 = DirectX::XMVector3Normalize(DirectX::XMVector3Cross(z2, x2));

		const DirectX::XMMATRIX b1(
			DirectX::XMVectorSetW(x1, 0.0f),
			DirectX::XMVectorSetW(y1, 0.0f),
			DirectX::XMVectorSetW(z1, 0.0f),
			DirectX::XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f)
		);
		const DirectX::XMMATRIX b2(
			DirectX::XMVectorSetW(x2, 0.0f),
			DirectX::XMVectorSetW(y2, 0.0f),
			DirectX::XMVectorSetW(z2, 0.0f),
			DirectX::XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f)
		);
		const DirectX::XMMATRIX rotMat = DirectX::XMMatrixMultiply(DirectX::XMMatrixTranspose(b1), b2);
		return DirectX::XMQuaternionNormalize(DirectX::XMQuaternionRotationMatrix(rotMat));
	}

	static DirectX::XMVECTOR ComputeElbowBendNormal(
		DirectX::FXMVECTOR uaDir,
		DirectX::FXMVECTOR faDir
	) noexcept
	{
		const DirectX::XMVECTOR crossVec = DirectX::XMVector3Cross(uaDir, faDir);
		if (DirectX::XMVectorGetX(DirectX::XMVector3Length(crossVec)) > 0.08f)
		{
			return DirectX::XMVector3Normalize(crossVec);
		}
		// Straight T-pose arms fall back to crossing against character forward so the elbow hinge still points anatomically.
		const DirectX::XMVECTOR fwdFallback = DirectX::XMVector3Cross(
			uaDir,
			DirectX::XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f)
		);
		if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(fwdFallback)) > 1e-6f)
		{
			return DirectX::XMVector3Normalize(fwdFallback);
		}
		return DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
	}

	static bool IsDescendantOf(const SkeletonBindPose& bind, int boneIdx, int ancestorIdx)
	{
		if (boneIdx < 0 || ancestorIdx < 0 || boneIdx == ancestorIdx) return false;
		const size_t maxSteps = bind.boneNames.size();
		int curr = boneIdx;
		for (size_t step = 0; step < maxSteps && curr >= 0; ++step)
		{
			curr = bind.parentIndices[static_cast<size_t>(curr)];
			if (curr == ancestorIdx) return true;
		}
		return false;
	}

	static int ExtractSegmentNumberAfterKeyword(const std::wstring& boneName, const wchar_t* keyword)
	{
		std::wstring lowerName = boneName;
		std::wstring lowerKey = keyword;
		for (wchar_t& ch : lowerName) ch = std::towlower(ch);
		for (wchar_t& ch : lowerKey) ch = std::towlower(ch);
		const size_t pos = lowerName.find(lowerKey);
		if (pos == std::wstring::npos) return -1;

		size_t idx = pos + lowerKey.size();
		while (idx < lowerName.size() && !std::iswdigit(lowerName[idx]))
		{
			++idx;
		}
		if (idx >= lowerName.size()) return -1;

		int value = 0;
		while (idx < lowerName.size() && std::iswdigit(lowerName[idx]))
		{
			value = value * 10 + static_cast<int>(lowerName[idx] - L'0');
			++idx;
		}
		return value;
	}

	static void FindFingerChain(
		const SkeletonBindPose& bind,
		int handIndex,
		const wchar_t* fingerKeyword,
		int outSegments[3]
	)
	{
		outSegments[0] = -1;
		outSegments[1] = -1;
		outSegments[2] = -1;
		if (handIndex < 0 || !fingerKeyword) return;

		for (size_t i = 0; i < bind.boneNames.size(); ++i)
		{
			const int boneIdx = static_cast<int>(i);
			if (!IsDescendantOf(bind, boneIdx, handIndex)) continue;
			const std::wstring& name = bind.boneNames[i];
			if (!ContainsIgnoreCaseW(name, fingerKeyword)) continue;
			if (ContainsIgnoreCaseW(name, L"metacarpal")) continue;
			if (ContainsIgnoreCaseW(name, L"_end") || ContainsIgnoreCaseW(name, L"end")) continue;

			const int segNum = ExtractSegmentNumberAfterKeyword(name, fingerKeyword);
			if (segNum >= 1 && segNum <= 3 && outSegments[segNum - 1] < 0)
			{
				outSegments[segNum - 1] = boneIdx;
			}
		}

		// Fill any missed distal segment by walking unique non-metacarpal child bones down the finger chain.
		for (int seg = 1; seg < 3; ++seg)
		{
			if (outSegments[seg] >= 0 || outSegments[seg - 1] < 0) continue;
			int candidate = -1;
			int candidateCount = 0;
			for (size_t i = 0; i < bind.boneNames.size(); ++i)
			{
				if (bind.parentIndices[i] != outSegments[seg - 1]) continue;
				if (!ContainsIgnoreCaseW(bind.boneNames[i], fingerKeyword)) continue;
				if (ContainsIgnoreCaseW(bind.boneNames[i], L"metacarpal")) continue;
				candidate = static_cast<int>(i);
				++candidateCount;
			}
			if (candidateCount == 1)
			{
				outSegments[seg] = candidate;
			}
		}
	}

	static int ResolveDeformableHumanoidBone(const SkeletonBindPose& bind, const SkeletonProfile& profile, HumanoidBone bone)
	{
		const std::wstring& boneName = profile.GetBone(bone);
		int idx = FindBoneIndexExact(bind.boneNames, boneName);
		if (idx < 0) return -1;

		// Leaf end-effector bones named *_End (such as Mixamo toe tips) should map through their deformable parent ball joint when distinct from the foot.
		if ((bone == HumanoidBone::LeftToe || bone == HumanoidBone::RightToe) &&
			boneName.size() >= 4 &&
			EqualsIgnoreCaseW(boneName.substr(boneName.size() - 4), L"_End"))
		{
			const int parentIdx = bind.parentIndices[static_cast<size_t>(idx)];
			const HumanoidBone footEnum = (bone == HumanoidBone::LeftToe) ? HumanoidBone::LeftFoot : HumanoidBone::RightFoot;
			const int footIdx = FindBoneIndexExact(bind.boneNames, profile.GetBone(footEnum));
			if (parentIdx >= 0 && parentIdx != footIdx)
			{
				return parentIdx;
			}
		}
		return idx;
	}

	static int FindMiddleFingerChild(const SkeletonBindPose& bind, int handIndex)
	{
		if (handIndex < 0 || static_cast<size_t>(handIndex) >= bind.boneNames.size()) return -1;
		for (size_t i = 0; i < bind.boneNames.size(); ++i)
		{
			if (bind.parentIndices[i] != handIndex) continue;
			const std::wstring& name = bind.boneNames[i];
			if (!ContainsIgnoreCaseW(name, L"middle")) continue;
			if (ContainsIgnoreCaseW(name, L"metacarpal")) continue;
			if (ContainsIgnoreCaseW(name, L"01") || ContainsIgnoreCaseW(name, L"1"))
			{
				return static_cast<int>(i);
			}
		}
		// UE5 skeletons insert middle_metacarpal_* between hand and middle_01_*, so check grandchildren as a generic fallback.
		for (size_t i = 0; i < bind.boneNames.size(); ++i)
		{
			if (bind.parentIndices[i] != handIndex) continue;
			if (!ContainsIgnoreCaseW(bind.boneNames[i], L"middle") || !ContainsIgnoreCaseW(bind.boneNames[i], L"metacarpal"))
			{
				continue;
			}
			for (size_t c = 0; c < bind.boneNames.size(); ++c)
			{
				if (bind.parentIndices[c] == static_cast<int>(i) && ContainsIgnoreCaseW(bind.boneNames[c], L"01"))
				{
					return static_cast<int>(c);
				}
			}
			return static_cast<int>(i);
		}
		return -1;
	}

	void SkeletonBindPose::ComputeModelSpaceBindPose()
	{
		const size_t count = boneNames.size();
		bindModelPositions.assign(count, DirectX::SimpleMath::Vector3::Zero);
		bindModelRotations.assign(count, DirectX::SimpleMath::Quaternion::Identity);
		rootBoneIndex = -1;
		pelvisBoneIndex = -1;
		if (count == 0) return;

		std::vector<int> topoOrder;
		BuildTopologicalOrder(parentIndices, topoOrder);
		std::vector<DirectX::XMMATRIX> modelMatrices(count, DirectX::XMMatrixIdentity());

		for (const int idx : topoOrder)
		{
			const size_t uIdx = static_cast<size_t>(idx);
			const DirectX::XMVECTOR s = DirectX::XMLoadFloat3(&bindScales[uIdx]);
			const DirectX::XMVECTOR r = DirectX::XMQuaternionNormalize(DirectX::XMLoadFloat4(&bindRotations[uIdx]));
			const DirectX::XMVECTOR t = DirectX::XMLoadFloat3(&bindTranslations[uIdx]);
			DirectX::XMMATRIX localMat =
				DirectX::XMMatrixScalingFromVector(s) *
				DirectX::XMMatrixRotationQuaternion(r) *
				DirectX::XMMatrixTranslationFromVector(t);

			const int parentIdx = parentIndices[uIdx];
			if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < count)
			{
				modelMatrices[uIdx] = DirectX::XMMatrixMultiply(localMat, modelMatrices[static_cast<size_t>(parentIdx)]);
			}
			else
			{
				modelMatrices[uIdx] = localMat;
			}

			DirectX::XMVECTOR mScale, mRot, mPos;
			if (DirectX::XMMatrixDecompose(&mScale, &mRot, &mPos, modelMatrices[uIdx]))
			{
				DirectX::XMStoreFloat3(&bindModelPositions[uIdx], mPos);
				DirectX::XMStoreFloat4(&bindModelRotations[uIdx], DirectX::XMQuaternionNormalize(mRot));
			}
			else
			{
				DirectX::XMStoreFloat3(&bindModelPositions[uIdx], modelMatrices[uIdx].r[3]);
			}
		}

		const wchar_t* rootCandidates[] = { L"root", L"mixamorig:Hips", L"mixamorigHips", L"Hips", L"pelvis" };
		for (const wchar_t* cand : rootCandidates)
		{
			for (size_t i = 0; i < count; ++i)
			{
				if (_wcsicmp(boneNames[i].c_str(), cand) == 0)
				{
					rootBoneIndex = static_cast<int>(i);
					break;
				}
			}
			if (rootBoneIndex >= 0) break;
		}
		if (rootBoneIndex < 0)
		{
			for (const wchar_t* cand : rootCandidates)
			{
				for (size_t i = 0; i < count; ++i)
				{
					if (ContainsIgnoreCaseW(boneNames[i], cand))
					{
						rootBoneIndex = static_cast<int>(i);
						break;
					}
				}
				if (rootBoneIndex >= 0) break;
			}
		}
		if (rootBoneIndex < 0)
		{
			for (size_t i = 0; i < count; ++i)
			{
				if (parentIndices[i] < 0)
				{
					rootBoneIndex = static_cast<int>(i);
					break;
				}
			}
		}

		if (rootBoneIndex >= 0)
		{
			for (size_t i = 0; i < count; ++i)
			{
				if (static_cast<int>(i) == rootBoneIndex) continue;
				if (parentIndices[i] != rootBoneIndex) continue;
				if (_wcsicmp(boneNames[i].c_str(), L"pelvis") == 0 ||
					_wcsicmp(boneNames[i].c_str(), L"hips") == 0)
				{
					pelvisBoneIndex = static_cast<int>(i);
					break;
				}
			}
		}
	}

	std::shared_ptr<const SkeletonBindPose> SkeletonRetargeter::LoadBindPoseFromSDKMESH(const std::wstring& modelPath)
	{
		if (modelPath.empty()) return nullptr;

		static std::unordered_map<std::wstring, std::weak_ptr<const SkeletonBindPose>> s_cache;
		std::wstring normalizedKey = modelPath;
		for (wchar_t& ch : normalizedKey)
		{
			if (ch == L'/') ch = L'\\';
			ch = std::towlower(ch);
		}
		if (auto cached = s_cache[normalizedKey].lock())
		{
			return cached;
		}

		std::wstring cleanPath = modelPath;
		for (wchar_t& ch : cleanPath)
		{
			if (ch == L'/') ch = L'\\';
		}

		const std::wstring resolvedPath = AssetRegistry::ResolvePathW(modelPath);
		std::ifstream file(resolvedPath, std::ios::in | std::ios::binary | std::ios::ate);
		if (!file.is_open() && resolvedPath != cleanPath)
		{
			file.open(cleanPath, std::ios::in | std::ios::binary | std::ios::ate);
		}
		if (!file.is_open()) return nullptr;

		const std::streampos fileSizePos = file.tellg();
		if (fileSizePos <= 0) return nullptr;
		const size_t fileSize = static_cast<size_t>(fileSizePos);
		if (fileSize < sizeof(SdkMeshBinaryHeader)) return nullptr;

		file.seekg(0, std::ios::beg);
		std::vector<uint8_t> bytes(fileSize);
		file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(fileSize));
		if (!file) return nullptr;

		const auto* header = reinterpret_cast<const SdkMeshBinaryHeader*>(bytes.data());
		if (header->Version != 101 || header->IsBigEndian != 0 || header->NumFrames == 0)
		{
			return nullptr;
		}
		const uint64_t framesEnd = header->FrameDataOffset + static_cast<uint64_t>(header->NumFrames) * sizeof(SdkMeshBinaryFrame);
		if (framesEnd > static_cast<uint64_t>(fileSize))
		{
			return nullptr;
		}

		auto bindPose = std::make_shared<SkeletonBindPose>();
		const size_t frameCount = static_cast<size_t>(header->NumFrames);
		bindPose->boneNames.resize(frameCount);
		bindPose->parentIndices.resize(frameCount, -1);
		bindPose->bindTranslations.resize(frameCount, DirectX::SimpleMath::Vector3::Zero);
		bindPose->bindRotations.resize(frameCount, DirectX::SimpleMath::Quaternion::Identity);
		bindPose->bindScales.resize(frameCount, DirectX::SimpleMath::Vector3::One);

		const auto* frames = reinterpret_cast<const SdkMeshBinaryFrame*>(bytes.data() + header->FrameDataOffset);
		for (size_t i = 0; i < frameCount; ++i)
		{
			const size_t nameLen = strnlen(frames[i].Name, sizeof(frames[i].Name));
			bindPose->boneNames[i] = StringUtils::ToWString(std::string_view(frames[i].Name, nameLen));
			bindPose->parentIndices[i] = (frames[i].ParentFrame == 0xFFFFFFFFu || frames[i].ParentFrame >= header->NumFrames)
				? -1
				: static_cast<int>(frames[i].ParentFrame);

			const DirectX::XMMATRIX localMat = DirectX::XMLoadFloat4x4(&frames[i].Matrix);
			DirectX::XMVECTOR scale, rot, trans;
			if (DirectX::XMMatrixDecompose(&scale, &rot, &trans, localMat))
			{
				DirectX::XMStoreFloat3(&bindPose->bindScales[i], scale);
				DirectX::XMStoreFloat4(&bindPose->bindRotations[i], DirectX::XMQuaternionNormalize(rot));
				DirectX::XMStoreFloat3(&bindPose->bindTranslations[i], trans);
			}
			else
			{
				DirectX::XMStoreFloat3(&bindPose->bindTranslations[i], localMat.r[3]);
			}
		}

		bindPose->ComputeModelSpaceBindPose();
		s_cache[normalizedKey] = bindPose;
		return bindPose;
	}

	SkeletonBindPose SkeletonRetargeter::BuildBindPoseFromModel(const DirectX::Model& model)
	{
		SkeletonBindPose bindPose;
		const size_t boneCount = model.bones.size();
		bindPose.boneNames.resize(boneCount);
		bindPose.parentIndices.resize(boneCount, -1);
		bindPose.bindTranslations.resize(boneCount, DirectX::SimpleMath::Vector3::Zero);
		bindPose.bindRotations.resize(boneCount, DirectX::SimpleMath::Quaternion::Identity);
		bindPose.bindScales.resize(boneCount, DirectX::SimpleMath::Vector3::One);

		for (size_t i = 0; i < boneCount; ++i)
		{
			bindPose.boneNames[i] = model.bones[i].name;
			const uint32_t parent = model.bones[i].parentIndex;
			bindPose.parentIndices[i] = (parent == DirectX::ModelBone::c_Invalid || parent >= boneCount)
				? -1
				: static_cast<int>(parent);

			DirectX::XMVECTOR scale, rot, trans;
			if (DirectX::XMMatrixDecompose(&scale, &rot, &trans, model.boneMatrices[i]))
			{
				DirectX::XMStoreFloat3(&bindPose.bindScales[i], scale);
				DirectX::XMStoreFloat4(&bindPose.bindRotations[i], DirectX::XMQuaternionNormalize(rot));
				DirectX::XMStoreFloat3(&bindPose.bindTranslations[i], trans);
			}
			else
			{
				DirectX::XMStoreFloat3(&bindPose.bindTranslations[i], model.boneMatrices[i].r[3]);
			}
		}

		bindPose.ComputeModelSpaceBindPose();
		return bindPose;
	}

	bool SkeletonRetargeter::Build(
		const SkeletonBindPose& sourceBind,
		const SkeletonBindPose& targetBind,
		const SkeletonProfile& sourceProfile,
		const SkeletonProfile& targetProfile
	)
	{
		m_sourceBind = sourceBind;
		m_targetBind = targetBind;
		if (m_sourceBind.bindModelPositions.size() != m_sourceBind.boneNames.size())
		{
			m_sourceBind.ComputeModelSpaceBindPose();
		}
		if (m_targetBind.bindModelPositions.size() != m_targetBind.boneNames.size())
		{
			m_targetBind.ComputeModelSpaceBindPose();
		}

		BuildTopologicalOrder(m_sourceBind.parentIndices, m_sourceTopoOrder);
		BuildTopologicalOrder(m_targetBind.parentIndices, m_targetTopoOrder);

		m_mappings.clear();
		m_targetToMappingIndex.assign(m_targetBind.boneNames.size(), -1);
		m_hipHeightScale = 1.0f;
		m_sourceRootIndex = m_sourceBind.rootBoneIndex;
		m_sourcePelvisIndex = m_sourceBind.pelvisBoneIndex;
		m_targetRootIndex = m_targetBind.rootBoneIndex;
		m_targetPelvisIndex = m_targetBind.pelvisBoneIndex;
		m_stripSourceGroundRoot = false;

		struct HumanoidChildRule
		{
			HumanoidBone bone;
			HumanoidBone childBone;
			bool hasChild;
		};

		static const HumanoidChildRule s_coreBones[] =
		{
			{ HumanoidBone::Hips, HumanoidBone::Spine, false },
			{ HumanoidBone::Spine, HumanoidBone::Spine1, false },
			{ HumanoidBone::Spine1, HumanoidBone::Spine2, false },
			{ HumanoidBone::Spine2, HumanoidBone::Neck, false },
			{ HumanoidBone::Neck, HumanoidBone::Head, false },
			{ HumanoidBone::Head, HumanoidBone::HeadTop, false },
			{ HumanoidBone::LeftShoulder, HumanoidBone::LeftArm, true },
			{ HumanoidBone::LeftArm, HumanoidBone::LeftForeArm, true },
			{ HumanoidBone::LeftForeArm, HumanoidBone::LeftHand, true },
			{ HumanoidBone::LeftHand, HumanoidBone::LeftHand, false },
			{ HumanoidBone::RightShoulder, HumanoidBone::RightArm, true },
			{ HumanoidBone::RightArm, HumanoidBone::RightForeArm, true },
			{ HumanoidBone::RightForeArm, HumanoidBone::RightHand, true },
			{ HumanoidBone::RightHand, HumanoidBone::RightHand, false },
			{ HumanoidBone::LeftUpLeg, HumanoidBone::LeftLeg, true },
			{ HumanoidBone::LeftLeg, HumanoidBone::LeftFoot, true },
			{ HumanoidBone::LeftFoot, HumanoidBone::LeftToe, true },
			{ HumanoidBone::LeftToe, HumanoidBone::LeftToe, false },
			{ HumanoidBone::RightUpLeg, HumanoidBone::RightLeg, true },
			{ HumanoidBone::RightLeg, HumanoidBone::RightFoot, true },
			{ HumanoidBone::RightFoot, HumanoidBone::RightToe, true },
			{ HumanoidBone::RightToe, HumanoidBone::RightToe, false }
		};

		static constexpr size_t NUM_HUMANOID_SLOTS = 24;
		int srcByEnum[NUM_HUMANOID_SLOTS];
		int dstByEnum[NUM_HUMANOID_SLOTS];
		DirectX::XMVECTOR alignQuats[NUM_HUMANOID_SLOTS];
		for (size_t i = 0; i < NUM_HUMANOID_SLOTS; ++i)
		{
			srcByEnum[i] = -1;
			dstByEnum[i] = -1;
			alignQuats[i] = DirectX::XMQuaternionIdentity();
		}

		for (const HumanoidChildRule& rule : s_coreBones)
		{
			const size_t enumIdx = static_cast<size_t>(rule.bone);
			srcByEnum[enumIdx] = ResolveDeformableHumanoidBone(m_sourceBind, sourceProfile, rule.bone);
			dstByEnum[enumIdx] = ResolveDeformableHumanoidBone(m_targetBind, targetProfile, rule.bone);
		}

		const int srcHips = srcByEnum[static_cast<size_t>(HumanoidBone::Hips)];
		const int dstHips = dstByEnum[static_cast<size_t>(HumanoidBone::Hips)];
		if (srcHips < 0 || dstHips < 0)
		{
			return false;
		}
		if (m_sourcePelvisIndex < 0)
		{
			m_sourcePelvisIndex = srcHips;
		}
		// RetargetPose maps srcPelvis->dstPelvis while GetRootTranslation/RotationAtTime forward srcRoot, so always strip srcRoot here to avoid root duplication.
		m_stripSourceGroundRoot = (m_sourcePelvisIndex >= 0 && m_sourcePelvisIndex != m_sourceRootIndex);

		const float srcHipY = std::abs(m_sourceBind.bindModelPositions[static_cast<size_t>(srcHips)].y);
		const float dstHipY = std::abs(m_targetBind.bindModelPositions[static_cast<size_t>(dstHips)].y);
		if (srcHipY > 0.001f && dstHipY > 0.001f)
		{
			m_hipHeightScale = std::clamp(dstHipY / srcHipY, 0.25f, 4.0f);
		}

		bool sideHasPalmNormal[2] = { false, false };
		DirectX::XMVECTOR dstPalmNormals[2] = { DirectX::XMVectorZero(), DirectX::XMVectorZero() };
		DirectX::XMVECTOR srcPalmNormals[2] = { DirectX::XMVectorZero(), DirectX::XMVectorZero() };

		// Compute limb direction and plane alignment so T-pose targets cleanly match A-pose sources without manual offsets or twist errors.
		for (const HumanoidChildRule& rule : s_coreBones)
		{
			const size_t enumIdx = static_cast<size_t>(rule.bone);
			const int sIdx = srcByEnum[enumIdx];
			const int dIdx = dstByEnum[enumIdx];
			if (sIdx < 0 || dIdx < 0) continue;

			if (rule.hasChild)
			{
				const size_t childEnumIdx = static_cast<size_t>(rule.childBone);
				const int sChild = srcByEnum[childEnumIdx];
				const int dChild = dstByEnum[childEnumIdx];
				if (sChild >= 0 && dChild >= 0)
				{
					const DirectX::XMVECTOR srcDir = DirectX::XMVectorSubtract(
						DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sChild)]),
						DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sIdx)])
					);
					const DirectX::XMVECTOR dstDir = DirectX::XMVectorSubtract(
						DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dChild)]),
						DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dIdx)])
					);
					if (rule.bone == HumanoidBone::LeftFoot || rule.bone == HumanoidBone::RightFoot)
					{
						// Keep foot soles flat on the ground: align only horizontal XZ yaw and ignore ankle-height pitch proportion differences.
						const DirectX::XMVECTOR worldUp = DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
						const DirectX::XMVECTOR srcXZ = DirectX::XMVectorSetY(srcDir, 0.0f);
						const DirectX::XMVECTOR dstXZ = DirectX::XMVectorSetY(dstDir, 0.0f);
						if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(srcXZ)) > 1e-6f &&
							DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(dstXZ)) > 1e-6f)
						{
							alignQuats[enumIdx] = ComputeFrameAlignQuat(dstXZ, worldUp, srcXZ, worldUp);
						}
					}
					else if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(srcDir)) > 1e-6f &&
						DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(dstDir)) > 1e-6f)
					{
						alignQuats[enumIdx] = ComputeMinArcQuat(dstDir, srcDir);
					}
				}
			}
			else if (rule.bone == HumanoidBone::LeftHand || rule.bone == HumanoidBone::RightHand)
			{
				const int sideIdx = (rule.bone == HumanoidBone::LeftHand) ? 0 : 1;
				int sMidChain[3], dMidChain[3], sThumbChain[3], dThumbChain[3];
				FindFingerChain(m_sourceBind, sIdx, L"middle", sMidChain);
				FindFingerChain(m_targetBind, dIdx, L"middle", dMidChain);
				FindFingerChain(m_sourceBind, sIdx, L"thumb", sThumbChain);
				FindFingerChain(m_targetBind, dIdx, L"thumb", dThumbChain);

				const int sMid = (sMidChain[0] >= 0) ? sMidChain[0] : FindMiddleFingerChild(m_sourceBind, sIdx);
				const int dMid = (dMidChain[0] >= 0) ? dMidChain[0] : FindMiddleFingerChild(m_targetBind, dIdx);
				const int sThumb = sThumbChain[0];
				const int dThumb = dThumbChain[0];

				if (sMid >= 0 && dMid >= 0)
				{
					const DirectX::XMVECTOR srcMidDir = DirectX::XMVectorSubtract(
						DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sMid)]),
						DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sIdx)])
					);
					const DirectX::XMVECTOR dstMidDir = DirectX::XMVectorSubtract(
						DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dMid)]),
						DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dIdx)])
					);
					if (sThumb >= 0 && dThumb >= 0)
					{
						const DirectX::XMVECTOR srcThumbDir = DirectX::XMVectorSubtract(
							DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sThumb)]),
							DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sIdx)])
						);
						const DirectX::XMVECTOR dstThumbDir = DirectX::XMVectorSubtract(
							DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dThumb)]),
							DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dIdx)])
						);
						alignQuats[enumIdx] = ComputeFrameAlignQuat(dstMidDir, dstThumbDir, srcMidDir, srcThumbDir);
						const DirectX::XMVECTOR dPalm = DirectX::XMVector3Cross(dstMidDir, dstThumbDir);
						const DirectX::XMVECTOR sPalm = DirectX::XMVector3Cross(srcMidDir, srcThumbDir);
						if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(dPalm)) > 1e-6f &&
							DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(sPalm)) > 1e-6f)
						{
							dstPalmNormals[sideIdx] = DirectX::XMVector3Normalize(dPalm);
							srcPalmNormals[sideIdx] = DirectX::XMVector3Normalize(sPalm);
							sideHasPalmNormal[sideIdx] = true;
						}
					}
					else if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(srcMidDir)) > 1e-6f &&
						DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(dstMidDir)) > 1e-6f)
					{
						alignQuats[enumIdx] = ComputeMinArcQuat(dstMidDir, srcMidDir);
					}
				}
				else
				{
					const HumanoidBone foreBone = (rule.bone == HumanoidBone::LeftHand)
						? HumanoidBone::LeftForeArm
						: HumanoidBone::RightForeArm;
					alignQuats[enumIdx] = alignQuats[static_cast<size_t>(foreBone)];
				}
			}
			else if (rule.bone == HumanoidBone::LeftToe || rule.bone == HumanoidBone::RightToe)
			{
				const HumanoidBone footBone = (rule.bone == HumanoidBone::LeftToe)
					? HumanoidBone::LeftFoot
					: HumanoidBone::RightFoot;
				alignQuats[enumIdx] = alignQuats[static_cast<size_t>(footBone)];
			}
		}

		// Upgrade upper arm and forearm to two-axis elbow bend-plane alignment so arms never pick up roll twist.
		struct ArmSidePair
		{
			HumanoidBone arm;
			HumanoidBone foreArm;
			HumanoidBone hand;
		};
		static const ArmSidePair s_armSides[] =
		{
			{ HumanoidBone::LeftArm, HumanoidBone::LeftForeArm, HumanoidBone::LeftHand },
			{ HumanoidBone::RightArm, HumanoidBone::RightForeArm, HumanoidBone::RightHand }
		};
		for (const ArmSidePair& side : s_armSides)
		{
			const size_t armSlot = static_cast<size_t>(side.arm);
			const size_t foreSlot = static_cast<size_t>(side.foreArm);
			const size_t handSlot = static_cast<size_t>(side.hand);
			if (srcByEnum[armSlot] < 0 || dstByEnum[armSlot] < 0 ||
				srcByEnum[foreSlot] < 0 || dstByEnum[foreSlot] < 0 ||
				srcByEnum[handSlot] < 0 || dstByEnum[handSlot] < 0)
			{
				continue;
			}
			const DirectX::XMVECTOR srcUa = DirectX::XMVector3Normalize(DirectX::XMVectorSubtract(
				DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(srcByEnum[foreSlot])]),
				DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(srcByEnum[armSlot])])
			));
			const DirectX::XMVECTOR srcFa = DirectX::XMVector3Normalize(DirectX::XMVectorSubtract(
				DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(srcByEnum[handSlot])]),
				DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(srcByEnum[foreSlot])])
			));
			const DirectX::XMVECTOR dstUa = DirectX::XMVector3Normalize(DirectX::XMVectorSubtract(
				DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dstByEnum[foreSlot])]),
				DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dstByEnum[armSlot])])
			));
			const DirectX::XMVECTOR dstFa = DirectX::XMVector3Normalize(DirectX::XMVectorSubtract(
				DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dstByEnum[handSlot])]),
				DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dstByEnum[foreSlot])])
			));
			const DirectX::XMVECTOR srcElb = ComputeElbowBendNormal(srcUa, srcFa);
			const DirectX::XMVECTOR dstElb = ComputeElbowBendNormal(dstUa, dstFa);
			alignQuats[armSlot] = ComputeFrameAlignQuat(dstUa, dstElb, srcUa, srcElb);
			alignQuats[foreSlot] = ComputeFrameAlignQuat(dstFa, dstElb, srcFa, srcElb);
		}

		for (const HumanoidChildRule& rule : s_coreBones)
		{
			const size_t enumIdx = static_cast<size_t>(rule.bone);
			const int sIdx = srcByEnum[enumIdx];
			const int dIdx = dstByEnum[enumIdx];
			if (sIdx < 0 || dIdx < 0) continue;
			if (m_targetToMappingIndex[static_cast<size_t>(dIdx)] >= 0) continue;

			// Precompute Q_const = Q_dst_bind_model * Q_poseAlign * Q_src_bind_model^-1 in DirectXMath row-vector order.
			const DirectX::XMVECTOR qDstBind = DirectX::XMQuaternionNormalize(
				DirectX::XMLoadFloat4(&m_targetBind.bindModelRotations[static_cast<size_t>(dIdx)])
			);
			const DirectX::XMVECTOR qSrcBind = DirectX::XMQuaternionNormalize(
				DirectX::XMLoadFloat4(&m_sourceBind.bindModelRotations[static_cast<size_t>(sIdx)])
			);
			const DirectX::XMVECTOR qConst = DirectX::XMQuaternionNormalize(
				DirectX::XMQuaternionMultiply(
					DirectX::XMQuaternionMultiply(qDstBind, alignQuats[enumIdx]),
					DirectX::XMQuaternionInverse(qSrcBind)
				)
			);

			RetargetBoneMapping mapping;
			mapping.targetBoneIndex = dIdx;
			mapping.sourceBoneIndex = sIdx;
			DirectX::XMStoreFloat4(&mapping.modelRotOffset, qConst);
			mapping.isPelvis = (rule.bone == HumanoidBone::Hips);

			m_targetToMappingIndex[static_cast<size_t>(dIdx)] = static_cast<int>(m_mappings.size());
			m_mappings.push_back(mapping);
		}

		// Generically map the 15 standard finger phalanges per hand aligned by finger direction and palm normal.
		static const wchar_t* s_fingerKeywords[] = { L"thumb", L"index", L"middle", L"ring", L"pinky" };
		for (int sideIdx = 0; sideIdx < 2; ++sideIdx)
		{
			const HumanoidBone handEnum = (sideIdx == 0) ? HumanoidBone::LeftHand : HumanoidBone::RightHand;
			const size_t handSlot = static_cast<size_t>(handEnum);
			const int srcHand = srcByEnum[handSlot];
			const int dstHand = dstByEnum[handSlot];
			if (srcHand < 0 || dstHand < 0) continue;

			for (const wchar_t* fingerKey : s_fingerKeywords)
			{
				int sSeg[3];
				int dSeg[3];
				FindFingerChain(m_sourceBind, srcHand, fingerKey, sSeg);
				FindFingerChain(m_targetBind, dstHand, fingerKey, dSeg);

				DirectX::XMVECTOR prevAlign = alignQuats[handSlot];
				for (int seg = 0; seg < 3; ++seg)
				{
					const int sIdx = sSeg[seg];
					const int dIdx = dSeg[seg];
					if (sIdx < 0 || dIdx < 0) continue;
					if (m_targetToMappingIndex[static_cast<size_t>(dIdx)] >= 0) continue;

					DirectX::XMVECTOR segAlign = prevAlign;
					if (seg < 2 && sSeg[seg + 1] >= 0 && dSeg[seg + 1] >= 0)
					{
						const DirectX::XMVECTOR srcSegDir = DirectX::XMVectorSubtract(
							DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sSeg[seg + 1])]),
							DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[static_cast<size_t>(sIdx)])
						);
						const DirectX::XMVECTOR dstSegDir = DirectX::XMVectorSubtract(
							DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dSeg[seg + 1])]),
							DirectX::XMLoadFloat3(&m_targetBind.bindModelPositions[static_cast<size_t>(dIdx)])
						);
						if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(srcSegDir)) > 1e-6f &&
							DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(dstSegDir)) > 1e-6f)
						{
							segAlign = sideHasPalmNormal[sideIdx]
								? ComputeFrameAlignQuat(dstSegDir, dstPalmNormals[sideIdx], srcSegDir, srcPalmNormals[sideIdx])
								: ComputeMinArcQuat(dstSegDir, srcSegDir);
							prevAlign = segAlign;
						}
					}

					const DirectX::XMVECTOR qDstBind = DirectX::XMQuaternionNormalize(
						DirectX::XMLoadFloat4(&m_targetBind.bindModelRotations[static_cast<size_t>(dIdx)])
					);
					const DirectX::XMVECTOR qSrcBind = DirectX::XMQuaternionNormalize(
						DirectX::XMLoadFloat4(&m_sourceBind.bindModelRotations[static_cast<size_t>(sIdx)])
					);
					const DirectX::XMVECTOR qConst = DirectX::XMQuaternionNormalize(
						DirectX::XMQuaternionMultiply(
							DirectX::XMQuaternionMultiply(qDstBind, segAlign),
							DirectX::XMQuaternionInverse(qSrcBind)
						)
					);

					RetargetBoneMapping mapping;
					mapping.targetBoneIndex = dIdx;
					mapping.sourceBoneIndex = sIdx;
					DirectX::XMStoreFloat4(&mapping.modelRotOffset, qConst);
					mapping.isPelvis = false;

					m_targetToMappingIndex[static_cast<size_t>(dIdx)] = static_cast<int>(m_mappings.size());
					m_mappings.push_back(mapping);
				}
			}
		}

		return m_mappings.size() >= 6;
	}

	void SkeletonRetargeter::RetargetPose(
		const DirectX::SimpleMath::Vector3* srcLocalPos,
		const DirectX::SimpleMath::Quaternion* srcLocalRot,
		size_t srcBoneCount,
		size_t targetBoneCount,
		BoneTRS* outTargetLocalPose
	) const
	{
		if (!outTargetLocalPose || targetBoneCount == 0 || m_sourceBind.boneNames.empty())
		{
			return;
		}

		const size_t effectiveSrcCount = m_sourceBind.boneNames.size();
		const size_t effectiveDstCount = (std::min)(targetBoneCount, m_targetBind.boneNames.size());

		static constexpr size_t STACK_CAP = 256;
		DirectX::XMVECTOR srcPosStack[STACK_CAP];
		DirectX::XMVECTOR srcRotStack[STACK_CAP];
		DirectX::XMVECTOR dstRotStack[STACK_CAP];
		std::vector<DirectX::XMVECTOR> srcPosHeap;
		std::vector<DirectX::XMVECTOR> srcRotHeap;
		std::vector<DirectX::XMVECTOR> dstRotHeap;

		DirectX::XMVECTOR* srcModelPos = srcPosStack;
		DirectX::XMVECTOR* srcModelRot = srcRotStack;
		if (effectiveSrcCount > STACK_CAP)
		{
			srcPosHeap.resize(effectiveSrcCount, DirectX::XMVectorZero());
			srcRotHeap.resize(effectiveSrcCount, DirectX::XMQuaternionIdentity());
			srcModelPos = srcPosHeap.data();
			srcModelRot = srcRotHeap.data();
		}

		DirectX::XMVECTOR* dstModelRot = dstRotStack;
		if (m_targetBind.boneNames.size() > STACK_CAP)
		{
			dstRotHeap.resize(m_targetBind.boneNames.size(), DirectX::XMQuaternionIdentity());
			dstModelRot = dstRotHeap.data();
		}

		// Evaluate Source FK into model space so intermediate skipped spine, neck, and twist bones accumulate cleanly.
		for (const int s : m_sourceTopoOrder)
		{
			const size_t uS = static_cast<size_t>(s);
			const bool stripRoot = m_stripSourceGroundRoot && (s == m_sourceRootIndex);
			const DirectX::XMVECTOR localPos = (!stripRoot && srcLocalPos && uS < srcBoneCount)
				? DirectX::XMLoadFloat3(&srcLocalPos[uS])
				: DirectX::XMLoadFloat3(&m_sourceBind.bindTranslations[uS]);
			const DirectX::XMVECTOR localRot = DirectX::XMQuaternionNormalize(
				(!stripRoot && srcLocalRot && uS < srcBoneCount)
				? DirectX::XMLoadFloat4(&srcLocalRot[uS])
				: DirectX::XMLoadFloat4(&m_sourceBind.bindRotations[uS])
			);

			const int parentIdx = m_sourceBind.parentIndices[uS];
			if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < effectiveSrcCount)
			{
				const DirectX::XMVECTOR pRot = srcModelRot[static_cast<size_t>(parentIdx)];
				srcModelRot[uS] = DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(localRot, pRot));
				srcModelPos[uS] = DirectX::XMVectorAdd(
					DirectX::XMVector3Rotate(localPos, pRot),
					srcModelPos[static_cast<size_t>(parentIdx)]
				);
			}
			else
			{
				srcModelRot[uS] = localRot;
				srcModelPos[uS] = localPos;
			}
		}

		for (const int t : m_targetTopoOrder)
		{
			const size_t uT = static_cast<size_t>(t);
			const int mapIdx = (uT < m_targetToMappingIndex.size()) ? m_targetToMappingIndex[uT] : -1;
			const int parentIdx = m_targetBind.parentIndices[uT];
			const DirectX::XMVECTOR parentModelRot = (parentIdx >= 0)
				? dstModelRot[static_cast<size_t>(parentIdx)]
				: DirectX::XMQuaternionIdentity();

			DirectX::XMVECTOR localPos = DirectX::XMLoadFloat3(&m_targetBind.bindTranslations[uT]);
			DirectX::XMVECTOR localRot = DirectX::XMQuaternionNormalize(
				DirectX::XMLoadFloat4(&m_targetBind.bindRotations[uT])
			);

			if (mapIdx >= 0)
			{
				const RetargetBoneMapping& map = m_mappings[static_cast<size_t>(mapIdx)];
				const size_t sIdx = static_cast<size_t>(map.sourceBoneIndex);
				const DirectX::XMVECTOR modelRot = DirectX::XMQuaternionNormalize(
					DirectX::XMQuaternionMultiply(
						DirectX::XMLoadFloat4(&map.modelRotOffset),
						srcModelRot[sIdx]
					)
				);
				dstModelRot[uT] = modelRot;
				localRot = (parentIdx >= 0)
					? DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(modelRot, DirectX::XMQuaternionInverse(parentModelRot)))
					: modelRot;

				if (map.isPelvis)
				{
					const DirectX::XMVECTOR deltaPelvis = DirectX::XMVectorScale(
						DirectX::XMVectorSubtract(
							srcModelPos[sIdx],
							DirectX::XMLoadFloat3(&m_sourceBind.bindModelPositions[sIdx])
						),
						m_hipHeightScale
					);
					const DirectX::XMVECTOR localDelta = (parentIdx >= 0)
						? DirectX::XMVector3Rotate(deltaPelvis, DirectX::XMQuaternionInverse(parentModelRot))
						: deltaPelvis;
					localPos = DirectX::XMVectorAdd(localPos, localDelta);
				}
			}
			else
			{
				dstModelRot[uT] = (parentIdx >= 0)
					? DirectX::XMQuaternionNormalize(DirectX::XMQuaternionMultiply(localRot, parentModelRot))
					: localRot;
			}

			if (uT < effectiveDstCount)
			{
				DirectX::XMStoreFloat3(&outTargetLocalPose[uT].translation, localPos);
				DirectX::XMStoreFloat4(&outTargetLocalPose[uT].rotation, localRot);
				outTargetLocalPose[uT].scale = m_targetBind.bindScales[uT];
			}
		}
	}
}
