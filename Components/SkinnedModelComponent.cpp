#include "pch.h"
#include "SkinnedModelComponent.h"
#include "AnimatorComponent.h"
#include "FogComponent.h"
#include "LightComponent.h"
#include "TransformComponent.h"
#include "Camera/CameraController.h"
#include "Common/ShaderStructures.h"
#include "System/ShadowSystem.h"
#include "System/PostProcessSystem.h"
#include "DebugingTools/EditorUtils.h"
#include "Effect/ReadData.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#include "ImGui/imgui_stdlib.h"
#endif
#include <DirectXPackedVector.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <Windows.h>

std::shared_ptr<DirectX::EffectFactory> HEIN::SkinnedModelComponent::s_fxFactory = nullptr;
std::unordered_map<std::wstring, std::weak_ptr<DirectX::Model>> HEIN::SkinnedModelComponent::s_modelCache;

namespace HEIN
{
	bool TryLoadTexture(
		ID3D11Device* device,
		const std::wstring& dir,
		const wchar_t* name,
		ID3D11ShaderResourceView** textureView
	);

	static ID3D11Device* s_skinnedShaderDevice = nullptr;
	static Microsoft::WRL::ComPtr<ID3D11VertexShader> s_sharedSkinnedVS;
	static Microsoft::WRL::ComPtr<ID3D11PixelShader> s_sharedSkinnedPS;
	static Microsoft::WRL::ComPtr<ID3D11SamplerState> s_sharedSkinnedSampler;
	static std::vector<uint8_t> s_sharedSkinnedVSBytecode;
	static Microsoft::WRL::ComPtr<ID3D11ComputeShader> s_sharedSkinningCS;
	static Microsoft::WRL::ComPtr<ID3D11VertexShader> s_sharedPreSkinnedVS;
	static Microsoft::WRL::ComPtr<ID3D11InputLayout> s_sharedPreSkinnedInputLayout;
	struct CachedBindPoseSRV
	{
		std::weak_ptr<DirectX::Model> ownerModel;
		uint32_t vertexCount = 0;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
	};
	static std::unordered_map<ID3D11Buffer*, CachedBindPoseSRV> s_sharedBindPoseSRVCache;

		struct BindPoseVertex
		{
			DirectX::XMFLOAT3 Pos;
			DirectX::XMFLOAT3 Normal;
			DirectX::XMFLOAT2 TexCoord;
			uint32_t BoneIndices[4];
			float BoneWeights[4];
		};
		static_assert(sizeof(BindPoseVertex) == 64);

		struct CB_Skinning
		{
			uint32_t VertexCount;
			uint32_t Padding[3];
			DirectX::XMMATRIX BoneTransforms[256];
		};

		struct CB_PreSkinnedMatrices
		{
			DirectX::XMMATRIX WorldViewProj;
			DirectX::XMMATRIX World;
			DirectX::XMMATRIX LightViewProj;
		};

	static uint32_t DxgiFormatByteSize(DXGI_FORMAT fmt) noexcept
		{
			switch (fmt)
			{
			case DXGI_FORMAT_R32G32B32A32_FLOAT:
			case DXGI_FORMAT_R32G32B32A32_UINT:
			case DXGI_FORMAT_R32G32B32A32_SINT:
				return 16;
			case DXGI_FORMAT_R32G32B32_FLOAT:
			case DXGI_FORMAT_R32G32B32_UINT:
			case DXGI_FORMAT_R32G32B32_SINT:
				return 12;
			case DXGI_FORMAT_R32G32_FLOAT:
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
			case DXGI_FORMAT_R16G16B16A16_UINT:
			case DXGI_FORMAT_R16G16B16A16_UNORM:
				return 8;
			case DXGI_FORMAT_R8G8B8A8_UINT:
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_SNORM:
			case DXGI_FORMAT_R10G10B10A2_UNORM:
			case DXGI_FORMAT_R16G16_FLOAT:
			case DXGI_FORMAT_R16G16_UNORM:
			case DXGI_FORMAT_R32_FLOAT:
			case DXGI_FORMAT_R32_UINT:
				return 4;
			default:
				return 0;
			}
		}

	static bool ReadFloat3Attribute(
			const uint8_t* vertexPtr,
			uint32_t offset,
			uint32_t stride,
			DXGI_FORMAT fmt,
			DirectX::XMFLOAT3& outVal) noexcept
		{
			const uint32_t size = DxgiFormatByteSize(fmt);
			if (size == 0 || offset + size > stride) return false;
			const uint8_t* src = vertexPtr + offset;
			if (fmt == DXGI_FORMAT_R32G32B32_FLOAT || fmt == DXGI_FORMAT_R32G32B32A32_FLOAT)
			{
				memcpy(&outVal, src, sizeof(DirectX::XMFLOAT3));
				return true;
			}
			if (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT)
			{
				const DirectX::PackedVector::HALF* h = reinterpret_cast<const DirectX::PackedVector::HALF*>(src);
				outVal = DirectX::XMFLOAT3(
					DirectX::PackedVector::XMConvertHalfToFloat(h[0]),
					DirectX::PackedVector::XMConvertHalfToFloat(h[1]),
					DirectX::PackedVector::XMConvertHalfToFloat(h[2]));
				return true;
			}
			if (fmt == DXGI_FORMAT_R8G8B8A8_SNORM)
			{
				const int8_t* s = reinterpret_cast<const int8_t*>(src);
				outVal = DirectX::XMFLOAT3(
					static_cast<float>(s[0]) / 127.0f,
					static_cast<float>(s[1]) / 127.0f,
					static_cast<float>(s[2]) / 127.0f);
				return true;
			}
			return false;
		}

	static bool ReadFloat2Attribute(
			const uint8_t* vertexPtr,
			uint32_t offset,
			uint32_t stride,
			DXGI_FORMAT fmt,
			DirectX::XMFLOAT2& outVal) noexcept
		{
			const uint32_t size = DxgiFormatByteSize(fmt);
			if (size == 0 || offset + size > stride) return false;
			const uint8_t* src = vertexPtr + offset;
			if (fmt == DXGI_FORMAT_R32G32_FLOAT || fmt == DXGI_FORMAT_R32G32B32_FLOAT || fmt == DXGI_FORMAT_R32G32B32A32_FLOAT)
			{
				memcpy(&outVal, src, sizeof(DirectX::XMFLOAT2));
				return true;
			}
			if (fmt == DXGI_FORMAT_R16G16_FLOAT)
			{
				const DirectX::PackedVector::HALF* h = reinterpret_cast<const DirectX::PackedVector::HALF*>(src);
				outVal = DirectX::XMFLOAT2(
					DirectX::PackedVector::XMConvertHalfToFloat(h[0]),
					DirectX::PackedVector::XMConvertHalfToFloat(h[1]));
				return true;
			}
			return false;
		}

	static bool ReadBoneIndicesAttribute(
			const uint8_t* vertexPtr,
			uint32_t offset,
			uint32_t stride,
			DXGI_FORMAT fmt,
			uint32_t (&outIndices)[4]) noexcept
		{
			const uint32_t size = DxgiFormatByteSize(fmt);
			if (size == 0 || offset + size > stride) return false;
			const uint8_t* src = vertexPtr + offset;
			if (fmt == DXGI_FORMAT_R8G8B8A8_UINT)
			{
				for (int k = 0; k < 4; ++k) outIndices[k] = src[k];
				return true;
			}
			if (fmt == DXGI_FORMAT_R16G16B16A16_UINT)
			{
				const uint16_t* u16 = reinterpret_cast<const uint16_t*>(src);
				for (int k = 0; k < 4; ++k) outIndices[k] = (std::min)(static_cast<uint32_t>(u16[k]), 255u);
				return true;
			}
			if (fmt == DXGI_FORMAT_R32G32B32A32_UINT)
			{
				const uint32_t* u32 = reinterpret_cast<const uint32_t*>(src);
				for (int k = 0; k < 4; ++k) outIndices[k] = (std::min)(u32[k], 255u);
				return true;
			}
			return false;
		}

	static bool ReadBoneWeightsAttribute(
			const uint8_t* vertexPtr,
			uint32_t offset,
			uint32_t stride,
			DXGI_FORMAT fmt,
			float (&outWeights)[4]) noexcept
		{
			const uint32_t size = DxgiFormatByteSize(fmt);
			if (size == 0 || offset + size > stride) return false;
			const uint8_t* src = vertexPtr + offset;
			if (fmt == DXGI_FORMAT_R8G8B8A8_UNORM)
			{
				for (int k = 0; k < 4; ++k) outWeights[k] = static_cast<float>(src[k]) / 255.0f;
				return true;
			}
			if (fmt == DXGI_FORMAT_B8G8R8A8_UNORM)
			{
				outWeights[0] = static_cast<float>(src[2]) / 255.0f;
				outWeights[1] = static_cast<float>(src[1]) / 255.0f;
				outWeights[2] = static_cast<float>(src[0]) / 255.0f;
				outWeights[3] = static_cast<float>(src[3]) / 255.0f;
				return true;
			}
			if (fmt == DXGI_FORMAT_R16G16B16A16_UNORM)
			{
				const uint16_t* u16 = reinterpret_cast<const uint16_t*>(src);
				for (int k = 0; k < 4; ++k) outWeights[k] = static_cast<float>(u16[k]) / 65535.0f;
				return true;
			}
			if (fmt == DXGI_FORMAT_R32G32B32A32_FLOAT)
			{
				memcpy(outWeights, src, sizeof(float) * 4);
				return true;
			}
			return false;
		}

	static bool UnpackBindPoseVertices(
			ID3D11Device* device,
			ID3D11DeviceContext* context,
			const DirectX::ModelMeshPart& part,
			std::vector<BindPoseVertex>& outVertices)
		{
			if (!device || !context || !part.vertexBuffer || !part.vbDecl || part.vertexStride == 0)
			{
				return false;
			}

			D3D11_BUFFER_DESC srcDesc = {};
			part.vertexBuffer->GetDesc(&srcDesc);
			const uint32_t vertexCount = srcDesc.ByteWidth / part.vertexStride;
			if (vertexCount == 0) return false;

			bool hasPos = false;
			bool hasNorm = false;
			bool hasUV = false;
			bool hasIdx = false;
			bool hasWeight = false;
			uint32_t posOffset = 0, normOffset = 0, uvOffset = 0, idxOffset = 0, weightOffset = 0;
			DXGI_FORMAT posFmt = DXGI_FORMAT_UNKNOWN, normFmt = DXGI_FORMAT_UNKNOWN, uvFmt = DXGI_FORMAT_UNKNOWN;
			DXGI_FORMAT idxFmt = DXGI_FORMAT_UNKNOWN, weightFmt = DXGI_FORMAT_UNKNOWN;

			uint32_t runningOffset = 0;
			for (const auto& elem : *part.vbDecl)
			{
				if (elem.InputSlot != 0 || !elem.SemanticName) continue;
				const uint32_t elemOffset = (elem.AlignedByteOffset == D3D11_APPEND_ALIGNED_ELEMENT)
					? runningOffset
					: elem.AlignedByteOffset;
				const uint32_t elemSize = DxgiFormatByteSize(elem.Format);
				runningOffset = elemOffset + elemSize;

				if (elem.SemanticIndex != 0) continue;

				if (_stricmp(elem.SemanticName, "POSITION") == 0 || _stricmp(elem.SemanticName, "SV_Position") == 0)
				{
					hasPos = true;
					posOffset = elemOffset;
					posFmt = elem.Format;
				}
				else if (_stricmp(elem.SemanticName, "NORMAL") == 0)
				{
					hasNorm = true;
					normOffset = elemOffset;
					normFmt = elem.Format;
				}
				else if (_stricmp(elem.SemanticName, "TEXCOORD") == 0)
				{
					hasUV = true;
					uvOffset = elemOffset;
					uvFmt = elem.Format;
				}
				else if (_stricmp(elem.SemanticName, "BLENDINDICES") == 0)
				{
					hasIdx = true;
					idxOffset = elemOffset;
					idxFmt = elem.Format;
				}
				else if (_stricmp(elem.SemanticName, "BLENDWEIGHT") == 0)
				{
					hasWeight = true;
					weightOffset = elemOffset;
					weightFmt = elem.Format;
				}
			}

			if (!hasPos) return false;

			D3D11_BUFFER_DESC stagingDesc = {};
			stagingDesc.ByteWidth = srcDesc.ByteWidth;
			stagingDesc.Usage = D3D11_USAGE_STAGING;
			stagingDesc.BindFlags = 0;
			stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			stagingDesc.MiscFlags = 0;

			Microsoft::WRL::ComPtr<ID3D11Buffer> stagingVB;
			if (FAILED(device->CreateBuffer(&stagingDesc, nullptr, stagingVB.GetAddressOf())))
			{
				return false;
			}

			context->CopyResource(stagingVB.Get(), part.vertexBuffer.Get());

			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (FAILED(context->Map(stagingVB.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
			{
				return false;
			}

			outVertices.resize(vertexCount);
			const uint8_t* rawBase = static_cast<const uint8_t*>(mapped.pData);
			for (uint32_t i = 0; i < vertexCount; ++i)
			{
				const uint8_t* vPtr = rawBase + static_cast<size_t>(i) * part.vertexStride;
				BindPoseVertex& dst = outVertices[i];
				dst.Pos = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
				dst.Normal = DirectX::XMFLOAT3(0.0f, 1.0f, 0.0f);
				dst.TexCoord = DirectX::XMFLOAT2(0.0f, 0.0f);
				dst.BoneIndices[0] = dst.BoneIndices[1] = dst.BoneIndices[2] = dst.BoneIndices[3] = 0;
				dst.BoneWeights[0] = 1.0f;
				dst.BoneWeights[1] = dst.BoneWeights[2] = dst.BoneWeights[3] = 0.0f;

				ReadFloat3Attribute(vPtr, posOffset, part.vertexStride, posFmt, dst.Pos);
				if (hasNorm) ReadFloat3Attribute(vPtr, normOffset, part.vertexStride, normFmt, dst.Normal);
				if (hasUV) ReadFloat2Attribute(vPtr, uvOffset, part.vertexStride, uvFmt, dst.TexCoord);
				if (hasIdx) ReadBoneIndicesAttribute(vPtr, idxOffset, part.vertexStride, idxFmt, dst.BoneIndices);
				if (hasWeight) ReadBoneWeightsAttribute(vPtr, weightOffset, part.vertexStride, weightFmt, dst.BoneWeights);
			}

			context->Unmap(stagingVB.Get(), 0);
			return true;
		}

	static bool LoadShaderBytecode(
			const wchar_t* csoName,
			const wchar_t* hlslRelName,
			const char* entryPoint,
			const char* target,
			std::vector<uint8_t>& outBytecode)
		{
			const std::wstring resPath = std::wstring(L"Resources/Shaders/") + csoName;
			try
			{
				outBytecode = DX::ReadData(resPath.c_str());
				return !outBytecode.empty();
			}
			catch (...)
			{
				try
				{
					outBytecode = DX::ReadData(csoName);
					return !outBytecode.empty();
				}
				catch (...)
				{
					outBytecode.clear();
				}
			}

			Microsoft::WRL::ComPtr<ID3DBlob> blob;
			Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
			const std::wstring parentRelPath = std::wstring(L"../External/Engine/Shaders/") + hlslRelName;
			HRESULT hr = D3DCompileFromFile(
				parentRelPath.c_str(),
				nullptr,
				D3D_COMPILE_STANDARD_FILE_INCLUDE,
				entryPoint,
				target,
				0,
				0,
				blob.GetAddressOf(),
				errorBlob.GetAddressOf());
			if (FAILED(hr))
			{
				errorBlob.Reset();
				const std::wstring directRelPath = std::wstring(L"External/Engine/Shaders/") + hlslRelName;
				hr = D3DCompileFromFile(
					directRelPath.c_str(),
					nullptr,
					D3D_COMPILE_STANDARD_FILE_INCLUDE,
					entryPoint,
					target,
					0,
					0,
					blob.GetAddressOf(),
					errorBlob.GetAddressOf());
			}

			if (FAILED(hr) || !blob)
			{
				if (errorBlob)
				{
					OutputDebugStringA(static_cast<const char*>(errorBlob->GetBufferPointer()));
				}
				return false;
			}

			const uint8_t* ptr = static_cast<const uint8_t*>(blob->GetBufferPointer());
			outBytecode.assign(ptr, ptr + blob->GetBufferSize());
			return !outBytecode.empty();
		}

	static void UnbindVertexBufferSlot0(ID3D11DeviceContext* context) noexcept
		{
			if (!context) return;
			ID3D11Buffer* nullVB = nullptr;
			UINT zeroStride = 0;
			UINT zeroOffset = 0;
			context->IASetVertexBuffers(0, 1, &nullVB, &zeroStride, &zeroOffset);
		}

	static void UpdatePreSkinnedMatrices(
			ID3D11DeviceContext* context,
			ID3D11Buffer* cbBuffer,
			const DirectX::XMMATRIX& world,
			const DirectX::XMMATRIX& worldViewProj,
			const DirectX::XMMATRIX& lightViewProj) noexcept
		{
			if (!context || !cbBuffer) return;
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			if (SUCCEEDED(context->Map(cbBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			{
				CB_PreSkinnedMatrices* cb = static_cast<CB_PreSkinnedMatrices*>(mapped.pData);
				cb->WorldViewProj = DirectX::XMMatrixTranspose(worldViewProj);
				cb->World = DirectX::XMMatrixTranspose(world);
				cb->LightViewProj = DirectX::XMMatrixTranspose(lightViewProj);
				context->Unmap(cbBuffer, 0);
			}
		}

		class SkinnedEffectFactory : public DirectX::EffectFactory
		{
		private:
			ID3D11Device* m_pDevice;
			std::wstring m_dir;

		public:
			SkinnedEffectFactory(ID3D11Device* device)
				: DirectX::EffectFactory(device), m_pDevice(device)
			{
				SetSharing(true);
			}

			ID3D11Device* GetDevice() const { return m_pDevice; }

			void SetDirectory(const wchar_t* path)
			{
				m_dir = path ? path : L"";
				DirectX::EffectFactory::SetDirectory(path);
			}

			std::shared_ptr<DirectX::IEffect> CreateEffect(
				const EffectInfo& info,
				ID3D11DeviceContext* deviceContext
			) override
			{
				// CustomSkinned_PS.hlsl only samples DiffuseMap (t0) and ShadowMap (t4).
				// Strip unused normal/specular/emissive texture references so DirectXTK
				// does not load 4K normal/specular DDS maps that the shader never reads.
				EffectInfo strippedInfo = info;
				strippedInfo.normalTexture = nullptr;
				strippedInfo.specularTexture = nullptr;
				strippedInfo.emissiveTexture = nullptr;
				strippedInfo.enableNormalMaps = false;
				return DirectX::EffectFactory::CreateEffect(strippedInfo, deviceContext);
			}

			void CreateTexture(
				const wchar_t* name,
				ID3D11DeviceContext* /*deviceContext*/,
				ID3D11ShaderResourceView** textureView
			) override
			{
				TryLoadTexture(m_pDevice, m_dir, name, textureView);
			}
		};

	void SkinnedModelComponent::PruneModelCache()
	{
		for (auto it = s_modelCache.begin(); it != s_modelCache.end(); )
		{
			if (it->second.expired())
				it = s_modelCache.erase(it);
			else
				++it;
		}
		for (auto it = s_sharedBindPoseSRVCache.begin(); it != s_sharedBindPoseSRVCache.end(); )
		{
			if (it->second.ownerModel.expired() || !it->second.srv)
				it = s_sharedBindPoseSRVCache.erase(it);
			else
				++it;
		}
		if (s_fxFactory)
		{
			s_fxFactory->ReleaseCache();
		}
	}

	SkinnedModelComponent::SkinnedModelComponent(Actor* owner)
		: IComponent(owner)
	{
	}

	void SkinnedModelComponent::Initialize(
		GameContext& gameContext,
		const wchar_t* modelPath,
		const wchar_t* textureDir
	)
	{
		m_modelPath = modelPath;
		m_textureDir = textureDir;
		
		ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();

		if (s_skinnedShaderDevice != device)
		{
			s_sharedSkinnedVS.Reset();
			s_sharedSkinnedPS.Reset();
			s_sharedSkinnedSampler.Reset();
			s_sharedSkinnedVSBytecode.clear();
			s_sharedSkinningCS.Reset();
			s_sharedPreSkinnedVS.Reset();
			s_sharedPreSkinnedInputLayout.Reset();
			s_sharedBindPoseSRVCache.clear();
			s_fxFactory.reset();
			s_skinnedShaderDevice = device;
		}

		auto skinnedFactory = std::dynamic_pointer_cast<SkinnedEffectFactory>(s_fxFactory);
		if (!skinnedFactory || skinnedFactory->GetDevice() != device)
		{
			skinnedFactory = std::make_shared<SkinnedEffectFactory>(device);
			s_fxFactory = skinnedFactory;
		}
		skinnedFactory->SetDirectory(textureDir);
	
		std::wstring key = modelPath;

		std::shared_ptr<DirectX::Model> cachedModel = s_modelCache[key].lock();

		if (cachedModel != nullptr)
		{
			m_model = cachedModel;
		}
		else
		{
			try
			{
				m_model = DirectX::Model::CreateFromSDKMESH(
					device,
					modelPath,
					*skinnedFactory,
					static_cast<DirectX::ModelLoaderFlags>
					(
						DirectX::ModelLoader_Clockwise |
						DirectX::ModelLoader_IncludeBones
						)
				);
				s_modelCache[key] = m_model;
			}
			catch (const std::exception&)
			{
				// Model file not found or invalid
				m_model = nullptr;
			}
		}

		if (m_model == nullptr)
		{
			m_localBounds = DirectX::BoundingSphere(DirectX::SimpleMath::Vector3::Zero, 3.0f);
			return; // Do not initialize bones if the model failed to load
		}

		bool hasBounds = false;
		for (const auto& mesh : m_model->meshes)
		{
			if (!mesh) continue;
			if (!hasBounds)
			{
				m_localBounds = mesh->boundingSphere;
				hasBounds = true;
			}
			else
			{
				DirectX::BoundingSphere::CreateMerged(m_localBounds, m_localBounds, mesh->boundingSphere);
			}
		}
		if (!hasBounds)
		{
			m_localBounds = DirectX::BoundingSphere(DirectX::SimpleMath::Vector3::Zero, 3.0f);
		}
		else
		{
			m_localBounds.Radius = (std::max)(m_localBounds.Radius * 1.5f, 3.0f);
		}

		const size_t boneCount = m_model->bones.size();
		m_drawBones = DirectX::ModelBone::MakeArray(boneCount);
		m_skinBones = DirectX::ModelBone::MakeArray(boneCount);
		m_composedLocalBones = DirectX::ModelBone::MakeArray(boneCount);

		m_cachedParentIndices.resize(boneCount, -1);
		// Initialize bind-pose local/draw/skin matrices and cache parent indices for AnimatorComponent mask/pose queries.
		for (size_t i = 0; i < boneCount; ++i)
		{
			m_composedLocalBones[i] = m_model->boneMatrices[i];
			m_cachedParentIndices[i] = m_model->bones[i].parentIndex;
		}
		m_model->CopyAbsoluteBoneTransforms(boneCount, m_composedLocalBones.get(), m_drawBones.get());
		if (m_model->invBindPoseMatrices)
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_skinBones[i] = DirectX::XMMatrixMultiply(m_model->invBindPoseMatrices[i], m_drawBones[i]);
			}
		}
		else
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_skinBones[i] = m_drawBones[i];
			}
		}
		m_hasComposedLocalBones = false;
		++m_modelVersion;

		// Load Shaders once and share across all SkinnedModelComponent instances
		if (!s_sharedSkinnedVS || !s_sharedSkinnedPS || s_sharedSkinnedVSBytecode.empty())
		{
			std::vector<uint8_t> vsData;
			std::vector<uint8_t> psData;
			bool loadedCso = false;
			try
			{
				vsData = DX::ReadData(L"Resources/Shaders/CustomSkinned_VS.cso");
				psData = DX::ReadData(L"Resources/Shaders/CustomSkinned_PS.cso");
				loadedCso = true;
			}
			catch (...)
			{
				try
				{
					vsData = DX::ReadData(L"CustomSkinned_VS.cso");
					psData = DX::ReadData(L"CustomSkinned_PS.cso");
					loadedCso = true;
				}
				catch (...)
				{
					loadedCso = false;
				}
			}

			Microsoft::WRL::ComPtr<ID3DBlob> vsBlob, psBlob, errorBlob;
			const void* vsBytecode = nullptr;
			size_t vsBytecodeSize = 0;
			const void* psBytecode = nullptr;
			size_t psBytecodeSize = 0;

			if (loadedCso)
			{
				vsBytecode = vsData.data();
				vsBytecodeSize = vsData.size();
				psBytecode = psData.data();
				psBytecodeSize = psData.size();
			}
			else
			{
				HRESULT hr = D3DCompileFromFile(L"../External/Engine/Shaders/CustomSkinned_VS.hlsl", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsBlob, &errorBlob);
				if (FAILED(hr))
				{
					hr = D3DCompileFromFile(L"External/Engine/Shaders/CustomSkinned_VS.hlsl", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsBlob, &errorBlob);
				}
				if (FAILED(hr))
				{
					if (errorBlob) OutputDebugStringA((char*)errorBlob->GetBufferPointer());
					return; // Gracefully fail
				}

				hr = D3DCompileFromFile(L"../External/Engine/Shaders/CustomSkinned_PS.hlsl", nullptr, nullptr, "main", "ps_5_0", 0, 0, &psBlob, &errorBlob);
				if (FAILED(hr))
				{
					hr = D3DCompileFromFile(L"External/Engine/Shaders/CustomSkinned_PS.hlsl", nullptr, nullptr, "main", "ps_5_0", 0, 0, &psBlob, &errorBlob);
				}
				if (FAILED(hr))
				{
					if (errorBlob) OutputDebugStringA((char*)errorBlob->GetBufferPointer());
					return; // Gracefully fail
				}

				vsBytecode = vsBlob->GetBufferPointer();
				vsBytecodeSize = vsBlob->GetBufferSize();
				psBytecode = psBlob->GetBufferPointer();
				psBytecodeSize = psBlob->GetBufferSize();
			}

			s_sharedSkinnedVSBytecode.assign((const uint8_t*)vsBytecode, (const uint8_t*)vsBytecode + vsBytecodeSize);
			device->CreateVertexShader(vsBytecode, vsBytecodeSize, nullptr, s_sharedSkinnedVS.ReleaseAndGetAddressOf());
			device->CreatePixelShader(psBytecode, psBytecodeSize, nullptr, s_sharedSkinnedPS.ReleaseAndGetAddressOf());
		}

		if (!s_sharedSkinnedSampler)
		{
			D3D11_SAMPLER_DESC sampDesc = {};
			sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
			sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
			sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
			sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
			sampDesc.MaxAnisotropy = 16;
			sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sampDesc.MinLOD = 0.0f;
			sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
			device->CreateSamplerState(&sampDesc, s_sharedSkinnedSampler.ReleaseAndGetAddressOf());
		}

		m_vertexShader = s_sharedSkinnedVS;
		m_pixelShader = s_sharedSkinnedPS;
		m_samplerState = s_sharedSkinnedSampler;

		// Create Constant Buffers 
		if (!m_cbMatrices)
		{
			D3D11_BUFFER_DESC cbDesc = {};
			cbDesc.Usage = D3D11_USAGE_DYNAMIC;
			cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			cbDesc.ByteWidth = sizeof(CB_Matrices);
			device->CreateBuffer(&cbDesc, nullptr, m_cbMatrices.ReleaseAndGetAddressOf());
		}

		if (!m_cbLighting)
		{
			D3D11_BUFFER_DESC cbDesc = {};
			cbDesc.Usage = D3D11_USAGE_DYNAMIC;
			cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			cbDesc.ByteWidth = sizeof(CB_Lighting);
			device->CreateBuffer(&cbDesc, nullptr, m_cbLighting.ReleaseAndGetAddressOf());
		}

		// Create Input Layout explicitly to match CustomSkinned_VS.hlsl shader using the actual vertex declaration from the model.
		bool layoutCreated = false;
		if (!m_model->meshes.empty() && !s_sharedSkinnedVSBytecode.empty())
		{
			for (const auto& mesh : m_model->meshes)
			{
				for (const auto& part : mesh->meshParts)
				{
					if (dynamic_cast<DirectX::IEffectSkinning*>(part->effect.get()))
					{
						auto& decl = part->vbDecl;
						if (decl)
						{
							std::vector<D3D11_INPUT_ELEMENT_DESC> modifiedDecl = *decl;
							for (auto& element : modifiedDecl)
							{
								if (strcmp(element.SemanticName, "SV_Position") == 0 || strcmp(element.SemanticName, "SV_POSITION") == 0)
								{
									element.SemanticName = "POSITION";
								}
							}

							HRESULT hrLayout = device->CreateInputLayout(
								modifiedDecl.data(),
								(UINT)modifiedDecl.size(),
								s_sharedSkinnedVSBytecode.data(),
								s_sharedSkinnedVSBytecode.size(),
								m_inputLayout.ReleaseAndGetAddressOf()
							);
							if (SUCCEEDED(hrLayout))
							{
								layoutCreated = true;
								break;
							}
						}
					}
				}
				if (layoutCreated) break;
			}
		}

		InitializeComputeSkinningResources(device, gameContext.deviceResources.GetD3DDeviceContext());
		m_skinningDirty = true;
		if (m_owner != nullptr)
		{
			if (auto* animator = m_owner->GetComponent<AnimatorComponent>())
			{
				animator->NotifyModelChanged();
			}
		}
	}

	void SkinnedModelComponent::InitializeComputeSkinningResources(ID3D11Device* device, ID3D11DeviceContext* context)
	{
		m_skinnedPartResources.clear();
		if (!m_model || !device || !context) return;

		if (!s_sharedSkinningCS)
		{
			std::vector<uint8_t> csBytecode;
			if (!LoadShaderBytecode(L"CS_Skinning.cso", L"CS_Skinning.hlsl", "main", "cs_5_0", csBytecode))
			{
				return;
			}
			if (FAILED(device->CreateComputeShader(
				csBytecode.data(),
				csBytecode.size(),
				nullptr,
				s_sharedSkinningCS.ReleaseAndGetAddressOf())))
			{
				return;
			}
		}

		if (!s_sharedPreSkinnedVS || !s_sharedPreSkinnedInputLayout)
		{
			std::vector<uint8_t> vsBytecode;
			if (!LoadShaderBytecode(L"StaticModel_VS.cso", L"StaticModel_VS.hlsl", "main", "vs_5_0", vsBytecode))
			{
				return;
			}
			if (!s_sharedPreSkinnedVS)
			{
				if (FAILED(device->CreateVertexShader(
					vsBytecode.data(),
					vsBytecode.size(),
					nullptr,
					s_sharedPreSkinnedVS.ReleaseAndGetAddressOf())))
				{
					return;
				}
			}
			if (!s_sharedPreSkinnedInputLayout)
			{
				const D3D11_INPUT_ELEMENT_DESC preSkinnedLayout[] =
				{
					{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
					{ "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
					{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				};
				if (FAILED(device->CreateInputLayout(
					preSkinnedLayout,
					ARRAYSIZE(preSkinnedLayout),
					vsBytecode.data(),
					vsBytecode.size(),
					s_sharedPreSkinnedInputLayout.ReleaseAndGetAddressOf())))
				{
					return;
				}
			}
		}

		if (!m_cbSkinning)
		{
			D3D11_BUFFER_DESC cbDesc = {};
			cbDesc.ByteWidth = sizeof(CB_Skinning);
			cbDesc.Usage = D3D11_USAGE_DYNAMIC;
			cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if (FAILED(device->CreateBuffer(&cbDesc, nullptr, m_cbSkinning.ReleaseAndGetAddressOf())))
			{
				return;
			}
		}

		if (!m_cbStaticMatrices)
		{
			D3D11_BUFFER_DESC cbDesc = {};
			cbDesc.ByteWidth = sizeof(CB_PreSkinnedMatrices);
			cbDesc.Usage = D3D11_USAGE_DYNAMIC;
			cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if (FAILED(device->CreateBuffer(&cbDesc, nullptr, m_cbStaticMatrices.ReleaseAndGetAddressOf())))
			{
				return;
			}
		}

		for (const auto& mesh : m_model->meshes)
		{
			if (!mesh) continue;
			for (const auto& part : mesh->meshParts)
			{
				if (!part || !part->vertexBuffer || part->vertexStride == 0) continue;
				if (dynamic_cast<DirectX::IEffectSkinning*>(part->effect.get()) == nullptr) continue;

				D3D11_BUFFER_DESC srcDesc = {};
				part->vertexBuffer->GetDesc(&srcDesc);
				const uint32_t vertexCount = srcDesc.ByteWidth / part->vertexStride;
				if (vertexCount == 0) continue;

				Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> bindPoseSRV;
				auto cacheIt = s_sharedBindPoseSRVCache.find(part->vertexBuffer.Get());
				if (cacheIt != s_sharedBindPoseSRVCache.end())
				{
					auto cachedOwner = cacheIt->second.ownerModel.lock();
					if (cachedOwner && cachedOwner == m_model && cacheIt->second.vertexCount == vertexCount && cacheIt->second.srv)
					{
						bindPoseSRV = cacheIt->second.srv;
					}
					else if (!cachedOwner || !cacheIt->second.srv)
					{
						s_sharedBindPoseSRVCache.erase(cacheIt);
					}
				}
				if (!bindPoseSRV)
				{
					std::vector<BindPoseVertex> bindVerts;
					if (!UnpackBindPoseVertices(device, context, *part, bindVerts) || bindVerts.empty())
					{
						continue;
					}

					D3D11_BUFFER_DESC sbDesc = {};
					sbDesc.ByteWidth = static_cast<UINT>(bindVerts.size() * sizeof(BindPoseVertex));
					sbDesc.Usage = D3D11_USAGE_IMMUTABLE;
					sbDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
					sbDesc.CPUAccessFlags = 0;
					sbDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
					sbDesc.StructureByteStride = sizeof(BindPoseVertex);

					D3D11_SUBRESOURCE_DATA initData = {};
					initData.pSysMem = bindVerts.data();

					Microsoft::WRL::ComPtr<ID3D11Buffer> bindPoseBuffer;
					if (FAILED(device->CreateBuffer(&sbDesc, &initData, bindPoseBuffer.GetAddressOf())))
					{
						continue;
					}

					D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
					srvDesc.Format = DXGI_FORMAT_UNKNOWN;
					srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
					srvDesc.Buffer.FirstElement = 0;
					srvDesc.Buffer.NumElements = static_cast<UINT>(bindVerts.size());

					if (FAILED(device->CreateShaderResourceView(bindPoseBuffer.Get(), &srvDesc, bindPoseSRV.GetAddressOf())))
					{
						continue;
					}

					CachedBindPoseSRV cachedEntry;
					cachedEntry.ownerModel = m_model;
					cachedEntry.vertexCount = vertexCount;
					cachedEntry.srv = bindPoseSRV;
					s_sharedBindPoseSRVCache[part->vertexBuffer.Get()] = std::move(cachedEntry);
				}

				D3D11_BUFFER_DESC outDesc = {};
				outDesc.ByteWidth = vertexCount * 32u;
				outDesc.Usage = D3D11_USAGE_DEFAULT;
				outDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_UNORDERED_ACCESS;
				outDesc.CPUAccessFlags = 0;
				outDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
				outDesc.StructureByteStride = 0;

				Microsoft::WRL::ComPtr<ID3D11Buffer> outputVB;
				if (FAILED(device->CreateBuffer(&outDesc, nullptr, outputVB.GetAddressOf())))
				{
					continue;
				}

				D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
				uavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
				uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
				uavDesc.Buffer.FirstElement = 0;
				uavDesc.Buffer.NumElements = vertexCount * 8u;
				uavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;

				Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> outputUAV;
				if (FAILED(device->CreateUnorderedAccessView(outputVB.Get(), &uavDesc, outputUAV.GetAddressOf())))
				{
					continue;
				}

				SkinnedPartComputeResources res;
				res.bindPoseSRV = bindPoseSRV;
				res.outputVB = outputVB;
				res.outputUAV = outputUAV;
				res.vertexCount = vertexCount;
				m_skinnedPartResources[part.get()] = std::move(res);
			}
		}
	}

	void SkinnedModelComponent::PopulateMeshBonePalette(const DirectX::ModelMesh& mesh, DirectX::XMMATRIX* outBones) const
	{
		for (size_t i = 0; i < 256; ++i)
		{
			outBones[i] = DirectX::XMMatrixIdentity();
		}

		if (!m_model || !m_skinBones) return;

		if (!mesh.boneInfluences.empty())
		{
			for (size_t i = 0; i < mesh.boneInfluences.size() && i < 256; ++i)
			{
				const uint32_t globalBoneIndex = mesh.boneInfluences[i];
				if (globalBoneIndex < m_model->bones.size())
				{
					outBones[i] = DirectX::XMMatrixTranspose(m_skinBones[globalBoneIndex]);
				}
			}
		}
		else
		{
			for (size_t i = 0; i < m_model->bones.size() && i < 256; ++i)
			{
				outBones[i] = DirectX::XMMatrixTranspose(m_skinBones[i]);
			}
		}
	}

	const SkinnedModelComponent::SkinnedPartComputeResources* SkinnedModelComponent::FindComputePartResources(
		const DirectX::ModelMeshPart& part) const
	{
		const auto it = m_skinnedPartResources.find(const_cast<DirectX::ModelMeshPart*>(&part));
		if (it == m_skinnedPartResources.end())
		{
			return nullptr;
		}
		if (!it->second.bindPoseSRV || !it->second.outputVB || !it->second.outputUAV || it->second.vertexCount == 0)
		{
			return nullptr;
		}
		return &it->second;
	}

	void SkinnedModelComponent::BindPreSkinnedOutputBuffer(
		ID3D11DeviceContext* context,
		const SkinnedPartComputeResources& res,
		const DirectX::ModelMeshPart& part) const
	{
		UINT stride = 32u;
		UINT offset = 0u;
		context->IASetVertexBuffers(0, 1, res.outputVB.GetAddressOf(), &stride, &offset);
		context->IASetIndexBuffer(part.indexBuffer.Get(), part.indexFormat, 0);
		context->IASetPrimitiveTopology(part.primitiveType);
		context->IASetInputLayout(s_sharedPreSkinnedInputLayout.Get());
	}

	void SkinnedModelComponent::DispatchSkinning(GameContext& gameContext)
	{
		if (!m_model || !m_isVisible || !m_useComputeSkinning || !m_skinningDirty) return;
		if (!s_sharedSkinningCS || !m_cbSkinning || m_skinnedPartResources.empty()) return;

		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!context) return;

		UnbindVertexBufferSlot0(context);

		context->CSSetShader(s_sharedSkinningCS.Get(), nullptr, 0);
		context->CSSetConstantBuffers(0, 1, m_cbSkinning.GetAddressOf());

		DirectX::XMMATRIX meshBones[256];
		for (const auto& mesh : m_model->meshes)
		{
			if (!mesh) continue;
			bool palettePopulated = false;

			for (const auto& part : mesh->meshParts)
			{
				if (!part) continue;
				const SkinnedPartComputeResources* res = FindComputePartResources(*part);
				if (!res) continue;

				if (!palettePopulated)
				{
					PopulateMeshBonePalette(*mesh, meshBones);
					palettePopulated = true;
				}

				D3D11_MAPPED_SUBRESOURCE mapped = {};
				if (SUCCEEDED(context->Map(m_cbSkinning.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				{
					CB_Skinning* cb = static_cast<CB_Skinning*>(mapped.pData);
					cb->VertexCount = res->vertexCount;
					cb->Padding[0] = cb->Padding[1] = cb->Padding[2] = 0;
					memcpy(cb->BoneTransforms, meshBones, sizeof(meshBones));
					context->Unmap(m_cbSkinning.Get(), 0);
				}

				context->CSSetShaderResources(0, 1, res->bindPoseSRV.GetAddressOf());
				UINT initialCounts = 0;
				context->CSSetUnorderedAccessViews(0, 1, res->outputUAV.GetAddressOf(), &initialCounts);

				const UINT groupsX = (res->vertexCount + 63u) / 64u;
				if (groupsX > 0)
				{
					context->Dispatch(groupsX, 1, 1);
				}
			}
		}

		ID3D11UnorderedAccessView* nullUAV = nullptr;
		UINT nullInitial = 0;
		context->CSSetUnorderedAccessViews(0, 1, &nullUAV, &nullInitial);
		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->CSSetShaderResources(0, 1, &nullSRV);
		ID3D11Buffer* nullCB = nullptr;
		context->CSSetConstantBuffers(0, 1, &nullCB);
		context->CSSetShader(nullptr, nullptr, 0);

		m_skinningDirty = false;
	}

	void SkinnedModelComponent::DrawDepthOnly(
		GameContext& gameContext,
		const DirectX::SimpleMath::Matrix& world,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj)
	{
		bool isGhost = m_isGhostMode;
		if (!m_model || !m_isVisible || isGhost) return;
		if (!m_useComputeSkinning || !s_sharedPreSkinnedVS || !s_sharedPreSkinnedInputLayout || !m_cbStaticMatrices || m_skinnedPartResources.empty())
		{
			return;
		}

		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!context) return;

		DispatchSkinning(gameContext);

		UpdatePreSkinnedMatrices(
			context,
			m_cbStaticMatrices.Get(),
			world,
			world * view * proj,
			DirectX::XMMatrixIdentity());

		context->VSSetShader(s_sharedPreSkinnedVS.Get(), nullptr, 0);
		context->PSSetShader(nullptr, nullptr, 0);
		context->VSSetConstantBuffers(0, 1, m_cbStaticMatrices.GetAddressOf());
		context->RSSetState(gameContext.commonStates.CullNone());
		ID3D11DepthStencilState* prepassDSS = (gameContext.postProcessSystem != nullptr)
			? gameContext.postProcessSystem->GetDepthPrepassDSS()
			: gameContext.commonStates.DepthDefault();
		context->OMSetDepthStencilState(prepassDSS, 0);
		context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

		for (const auto& mesh : m_model->meshes)
		{
			if (!mesh) continue;
			for (const auto& part : mesh->meshParts)
			{
				if (!part || part->isAlpha) continue;
				const SkinnedPartComputeResources* res = FindComputePartResources(*part);
				if (!res) continue;

				BindPreSkinnedOutputBuffer(context, *res, *part);
				context->DrawIndexed(part->indexCount, part->startIndex, part->vertexOffset);
			}
		}

		context->RSSetState(gameContext.commonStates.CullCounterClockwise());
		UnbindVertexBufferSlot0(context);
	}

	
	void SkinnedModelComponent::Update(float deltaTime)
	{
		float rawDt = (m_owner != nullptr && m_owner->GetUnscaledDeltaTime() > 0.0f) ? m_owner->GetUnscaledDeltaTime() : deltaTime;
		m_ghostTime += rawDt;
		if (m_hitFlashTimer > 0.0f)
		{
			m_hitFlashTimer -= rawDt;
			if (m_hitFlashTimer < 0.0f) m_hitFlashTimer = 0.0f;
		}
	}

	static DirectX::SimpleMath::Matrix MakeUnshadowedLightVP() noexcept
	{
		// Force LightSpacePos outside [0, 1] UV bounds so CalculateShadow returns 1.0 when shadow maps are disabled.
		return DirectX::SimpleMath::Matrix(
			0.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 0.0f,
			10.0f, 10.0f, 10.0f, 1.0f
		);
	}

	void SkinnedModelComponent::Draw(
		GameContext& gameContext,
		const DirectX::SimpleMath::Matrix& world,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj
	)
	{
		if (!m_model || !m_isVisible) return;

		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();

		// The Matrix Buffer update has been moved inside the mesh loop

		// Update Lighting Buffer
		if (m_cbLighting)
		{
			D3D11_MAPPED_SUBRESOURCE mapped;
			if (SUCCEEDED(context->Map(m_cbLighting.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			{
				CB_Lighting* cbLight = (CB_Lighting*)mapped.pData;

				const HEIN::CachedLightingEnvironment* cachedEnv = gameContext.lightingOverride
					? gameContext.lightingOverride
					: (gameContext.actorManager ? &gameContext.actorManager->GetCachedLighting() : nullptr);
				HEIN::LightComponent* activeLight = cachedEnv ? cachedEnv->directionalLight : nullptr;
				HEIN::FogComponent* fogComp = cachedEnv ? cachedEnv->fog : nullptr;

				if (cachedEnv)
				{
					cbLight->PointLightCount = cachedEnv->pointLightCount;
					memcpy(cbLight->PointLights, cachedEnv->pointLights, sizeof(cachedEnv->pointLights));
					cbLight->SH_Ar = cachedEnv->SH_Ar;
					cbLight->SH_Ag = cachedEnv->SH_Ag;
					cbLight->SH_Ab = cachedEnv->SH_Ab;
					cbLight->IndirectParams = cachedEnv->indirectParams;
				}
				else
				{
					cbLight->PointLightCount = 0;
					memset(cbLight->PointLights, 0, sizeof(cbLight->PointLights));
					cbLight->SH_Ar = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
					cbLight->SH_Ag = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
					cbLight->SH_Ab = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
					cbLight->IndirectParams = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 0.2f, 0.0f);
				}

				if (cachedEnv && cachedEnv->useDirectOverride)
				{
					cbLight->LightPos = cachedEnv->overrideLightPos;
					cbLight->LightDir = cachedEnv->overrideLightDir;
					if (cbLight->LightDir.LengthSquared() < 0.0001f) cbLight->LightDir = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f);
					cbLight->LightType = 0;
					cbLight->LightColor = cachedEnv->overrideLightColor;
					cbLight->LightIntensity = cachedEnv->overrideLightIntensity;
					cbLight->LightRange = 0.0f;
					cbLight->LightSpotAngle = 0.0f;
					cbLight->GroundAmbientColor = cachedEnv->overrideGroundAmbient;
					cbLight->SkyAmbientColor = cachedEnv->overrideSkyAmbient;
				}
				else if (activeLight)
				{
					HEIN::TransformComponent* lightTrans = activeLight->GetOwner()->GetComponent<HEIN::TransformComponent>();

					cbLight->LightPos = lightTrans ? lightTrans->GetWorldMatrix().Translation() : DirectX::SimpleMath::Vector3::Zero;
					cbLight->LightDir = lightTrans ? lightTrans->GetWorldMatrix().Forward() : DirectX::SimpleMath::Vector3(0, -1, 0);
					if (cbLight->LightDir.LengthSquared() < 0.0001f) cbLight->LightDir = DirectX::SimpleMath::Vector3(0, -1, 0);
					
					cbLight->LightType = 0; // Directional
					cbLight->LightColor = activeLight->GetColor();
					cbLight->LightIntensity = activeLight->GetIntensity();
					cbLight->LightRange = activeLight->GetRange();
					cbLight->LightSpotAngle = DirectX::XMConvertToRadians(activeLight->GetSpotAngle());
					cbLight->GroundAmbientColor = activeLight->GetGroundAmbientColor();
					cbLight->SkyAmbientColor = activeLight->GetSkyAmbientColor();
				}
				else
				{
					// Pure black darkness when no directional light is active
					cbLight->LightPos = DirectX::SimpleMath::Vector3(0, 10, 0);
					cbLight->LightDir = DirectX::SimpleMath::Vector3(0, -1, 0);
					cbLight->LightType = 0;
					cbLight->LightColor = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 1.0f);
					cbLight->LightIntensity = 0.0f;
					cbLight->LightRange = 0.0f;
					cbLight->LightSpotAngle = 0.0f;
					cbLight->GroundAmbientColor = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 1.0f);
					cbLight->SkyAmbientColor = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 1.0f);
				}

				// Fill fog data from global FogComponent
				if (fogComp)
				{
					cbLight->FogStart = fogComp->m_fogStart;
					cbLight->FogEnd = fogComp->m_fogEnd;
					cbLight->FogColor = fogComp->m_fogColor;
				}
				else
				{
					// Default: push fog far away to effectively disable it
					cbLight->FogStart = 100000.0f;
					cbLight->FogEnd = 200000.0f;
					cbLight->FogColor = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
				}

				// Camera position for distance-based fog in the pixel shader
				DirectX::SimpleMath::Matrix viewInv = view.Invert();
				cbLight->CameraPos = viewInv.Translation();
				cbLight->FogPadding = 0.0f;

				// Ghost effect parameters
				bool isGhost = m_isGhostMode;
				cbLight->IsGhost = isGhost ? 1 : 0;
				cbLight->GhostColor = m_ghostColor;
				cbLight->GhostRimPower = m_ghostRimPower;
				cbLight->GhostRimIntensity = m_ghostRimIntensity;
				cbLight->GhostTime = m_ghostTime;

				// Hit flash: strength fades linearly from color.a to 0 over the flash duration
				float flashFade = (m_hitFlashDuration > 0.0f) ? (m_hitFlashTimer / m_hitFlashDuration) : 0.0f;
				cbLight->HitFlashColor = DirectX::SimpleMath::Vector4(
					m_hitFlashColor.x, m_hitFlashColor.y, m_hitFlashColor.z, m_hitFlashColor.w * flashFade);

				context->Unmap(m_cbLighting.Get(), 0);
			}
		}

		// Bind Pipeline
		context->IASetInputLayout(m_inputLayout.Get());
		context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
		context->PSSetShader(nullptr, nullptr, 0);

		ID3D11Buffer* cbs[] = { m_cbMatrices.Get() };
		context->VSSetConstantBuffers(0, 1, cbs);

		ID3D11Buffer* lightCbs[] = { m_cbLighting.Get() };
		context->PSSetConstantBuffers(1, 1, lightCbs);

		ID3D11SamplerState* samplers[] = { m_samplerState.Get() };
		context->PSSetSamplers(0, 1, samplers);

		DispatchSkinning(gameContext);

		const bool canUseComputeModel = m_useComputeSkinning
			&& s_sharedPreSkinnedVS
			&& s_sharedPreSkinnedInputLayout
			&& m_cbStaticMatrices
			&& !m_skinnedPartResources.empty();

		const DirectX::SimpleMath::Matrix lightVP = gameContext.shadowSystem
			? gameContext.shadowSystem->GetLightViewProj()
			: MakeUnshadowedLightVP();

		if (canUseComputeModel)
		{
			UpdatePreSkinnedMatrices(
				context,
				m_cbStaticMatrices.Get(),
				world,
				world * view * proj,
				lightVP);
		}

		// Draw Mesh Parts
		for (const auto& mesh : m_model->meshes)
		{
			if (!mesh) continue;
			bool legacyMeshMatricesUpdated = false;

			for (const auto& part : mesh->meshParts)
			{
				if (!part) continue;

				auto skinnedEffect = dynamic_cast<DirectX::IEffectSkinning*>(part->effect.get());
				const SkinnedPartComputeResources* computeRes = (skinnedEffect && canUseComputeModel)
					? FindComputePartResources(*part)
					: nullptr;

				if (skinnedEffect)
				{
					part->effect->Apply(context);

					if (computeRes)
					{
						BindPreSkinnedOutputBuffer(context, *computeRes, *part);
						context->VSSetShader(s_sharedPreSkinnedVS.Get(), nullptr, 0);
						context->PSSetShader(m_pixelShader.Get(), nullptr, 0);
						context->VSSetConstantBuffers(0, 1, m_cbStaticMatrices.GetAddressOf());
					}
					else
					{
						if (!legacyMeshMatricesUpdated && m_cbMatrices)
						{
							D3D11_MAPPED_SUBRESOURCE mapped;
							if (SUCCEEDED(context->Map(m_cbMatrices.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
							{
								CB_Matrices* cb = static_cast<CB_Matrices*>(mapped.pData);
								cb->World = XMMatrixTranspose(world);
								cb->WorldViewProj = XMMatrixTranspose(world * view * proj);
								cb->LightViewProj = XMMatrixTranspose(lightVP);
								DirectX::XMMATRIX legacyBones[256];
								PopulateMeshBonePalette(*mesh, legacyBones);
								for (size_t i = 0; i < 256; ++i)
								{
									cb->BoneTransforms[i] = legacyBones[i];
								}
								context->Unmap(m_cbMatrices.Get(), 0);
							}
							legacyMeshMatricesUpdated = true;
						}

						UINT stride = part->vertexStride;
						UINT offset = 0;
						context->IASetVertexBuffers(0, 1, part->vertexBuffer.GetAddressOf(), &stride, &offset);
						context->IASetIndexBuffer(part->indexBuffer.Get(), part->indexFormat, 0);
						context->IASetPrimitiveTopology(part->primitiveType);
						context->IASetInputLayout(m_inputLayout.Get());
						context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
						context->PSSetShader(m_pixelShader.Get(), nullptr, 0);
						context->VSSetConstantBuffers(0, 1, m_cbMatrices.GetAddressOf());
					}

					context->PSSetConstantBuffers(1, 1, m_cbLighting.GetAddressOf());
					ID3D11SamplerState* mySamplers[] = { m_samplerState.Get() };
					context->PSSetSamplers(0, 1, mySamplers);

					// Explicitly re-bind shadow map resources to guarantee they aren't clobbered by other actors
					if (gameContext.shadowSystem)
					{
						ID3D11ShaderResourceView* shadowSRV = gameContext.shadowSystem->GetShadowMapSRV();
						context->PSSetShaderResources(4, 1, &shadowSRV);

						ID3D11SamplerState* shadowSampler = gameContext.shadowSystem->GetShadowSampler();
						context->PSSetSamplers(1, 1, &shadowSampler);
					}
				}
				else if (part->effect)
				{
					UINT stride = part->vertexStride;
					UINT offset = 0;
					context->IASetVertexBuffers(0, 1, part->vertexBuffer.GetAddressOf(), &stride, &offset);
					context->IASetIndexBuffer(part->indexBuffer.Get(), part->indexFormat, 0);
					context->IASetPrimitiveTopology(part->primitiveType);

					// For non-skinned parts (like weapons), just use the default effect
					part->effect->Apply(context);

					if (!m_staticInputLayouts[part.get()])
					{
						part->CreateInputLayout(gameContext.deviceResources.GetD3DDevice(), part->effect.get(), m_staticInputLayouts[part.get()].GetAddressOf());
					}
					if (m_staticInputLayouts[part.get()])
					{
						context->IASetInputLayout(m_staticInputLayouts[part.get()].Get());
					}
				}

				// Rasterizer state: CullNone ensures two-sided geometry remains visible
				context->RSSetState(gameContext.commonStates.CullNone());

				bool isGhost = m_isGhostMode;
				bool usePrepassDepth = (computeRes != nullptr)
					&& !isGhost
					&& !part->isAlpha
					&& !gameContext.isSceneViewPass
					&& (gameContext.postProcessSystem != nullptr);

				if (isGhost)
				{
					context->OMSetDepthStencilState(gameContext.commonStates.DepthRead(), 0);
					context->OMSetBlendState(gameContext.commonStates.AlphaBlend(), nullptr, 0xFFFFFFFF);
				}
				else if (usePrepassDepth)
				{
					context->OMSetDepthStencilState(gameContext.postProcessSystem->GetDepthEqualReadOnlyDSS(), 0);
					context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
				}
				else
				{
					context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
					context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
				}

				context->DrawIndexed(part->indexCount, part->startIndex, part->vertexOffset);
			}
		}

		// Restore default pipeline states
		context->RSSetState(gameContext.commonStates.CullCounterClockwise());
		context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
		context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

		if (gameContext.shadowSystem)
		{
			ID3D11ShaderResourceView* nullSRV = nullptr;
			context->PSSetShaderResources(4, 1, &nullSRV);
			ID3D11SamplerState* nullSampler = nullptr;
			context->PSSetSamplers(1, 1, &nullSampler);
		}
		UnbindVertexBufferSlot0(context);
	}


	void SkinnedModelComponent::DrawShadow(GameContext& gameContext, const DirectX::SimpleMath::Matrix& lightViewProj)
	{
		bool isGhost = m_isGhostMode;
		if (!m_model || !m_isVisible || isGhost) return;

		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!context) return;

		TransformComponent* transform = m_owner ? m_owner->GetComponent<TransformComponent>() : nullptr;
		if (!transform) return;
		const DirectX::SimpleMath::Matrix worldMatrix = transform->GetWorldMatrix();

		DispatchSkinning(gameContext);

		const bool canUseComputeModel = m_useComputeSkinning
			&& s_sharedPreSkinnedVS
			&& s_sharedPreSkinnedInputLayout
			&& m_cbStaticMatrices
			&& !m_skinnedPartResources.empty();

		if (canUseComputeModel)
		{
			UpdatePreSkinnedMatrices(
				context,
				m_cbStaticMatrices.Get(),
				worldMatrix,
				worldMatrix * lightViewProj,
				DirectX::XMMatrixIdentity());
		}

		for (const auto& mesh : m_model->meshes)
		{
			if (!mesh) continue;
			bool legacyMeshMatricesUpdated = false;

			for (const auto& part : mesh->meshParts)
			{
				if (!part || part->isAlpha)
				{
					continue; // Skip transparent quads (like blob shadows/auras) in shadow pass
				}

				auto skinnedEffect = dynamic_cast<DirectX::IEffectSkinning*>(part->effect.get());
				if (!skinnedEffect) continue;

				const SkinnedPartComputeResources* computeRes = canUseComputeModel
					? FindComputePartResources(*part)
					: nullptr;

				if (computeRes)
				{
					BindPreSkinnedOutputBuffer(context, *computeRes, *part);
					context->VSSetShader(s_sharedPreSkinnedVS.Get(), nullptr, 0);
					context->PSSetShader(nullptr, nullptr, 0); // DEPTH ONLY PASS
					context->VSSetConstantBuffers(0, 1, m_cbStaticMatrices.GetAddressOf());
				}
				else
				{
					if (!legacyMeshMatricesUpdated && m_cbMatrices)
					{
						D3D11_MAPPED_SUBRESOURCE mapped;
						if (SUCCEEDED(context->Map(m_cbMatrices.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
						{
							CB_Matrices* cb = static_cast<CB_Matrices*>(mapped.pData);
							cb->WorldViewProj = XMMatrixTranspose(worldMatrix * lightViewProj);
							cb->World = DirectX::XMMatrixIdentity();
							cb->LightViewProj = DirectX::XMMatrixIdentity();
							DirectX::XMMATRIX legacyBones[256];
							PopulateMeshBonePalette(*mesh, legacyBones);
							for (size_t i = 0; i < 256; ++i)
							{
								cb->BoneTransforms[i] = legacyBones[i];
							}
							context->Unmap(m_cbMatrices.Get(), 0);
						}
						legacyMeshMatricesUpdated = true;
					}

					UINT stride = part->vertexStride;
					UINT offset = 0;
					context->IASetVertexBuffers(0, 1, part->vertexBuffer.GetAddressOf(), &stride, &offset);
					context->IASetIndexBuffer(part->indexBuffer.Get(), part->indexFormat, 0);
					context->IASetPrimitiveTopology(part->primitiveType);

					// Apply effect to bind textures, then immediately overwrite shaders/buffers with custom shaders and buffers
					part->effect->Apply(context);

					context->IASetInputLayout(m_inputLayout.Get());
					context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
					context->PSSetShader(nullptr, nullptr, 0); // DEPTH ONLY PASS
					context->VSSetConstantBuffers(0, 1, m_cbMatrices.GetAddressOf());
				}

				// Depth-only shadow generation pass: omit pixel shader samplers and lighting constant buffers
				// Force CullNone
				context->RSSetState(gameContext.commonStates.CullNone());

				// Shadows also need depth testing enabled to calculate proper occlusions.
				context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
				context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

				context->DrawIndexed(part->indexCount, part->startIndex, part->vertexOffset);
			}
		}

		context->RSSetState(gameContext.commonStates.CullCounterClockwise());
		UnbindVertexBufferSlot0(context);
	}

	DirectX::SimpleMath::Vector3 SkinnedModelComponent::GetBoneWorldPosition(
		HumanoidBone bone,
		const DirectX::SimpleMath::Matrix& actorWorldMatrix)
	{
		return GetBoneWorldPosition(m_skeletonProfile.GetBone(bone).c_str(), actorWorldMatrix);
	}

	DirectX::SimpleMath::Vector3 SkinnedModelComponent::GetBoneWorldPosition(
		const wchar_t* boneName, 
		const DirectX::SimpleMath::Matrix& actorWorldMatrix)
	{
		if (!m_model) return DirectX::SimpleMath::Vector3::Zero;

		for (size_t i = 0; i < m_model->bones.size(); i++)
		{
			if (m_model->bones[i].name.find(boneName) != std::wstring::npos)
			{
				DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[i];
				DirectX::SimpleMath::Matrix finalWorldMatrix = boneMatrix * actorWorldMatrix;

				return finalWorldMatrix.Translation();
			}
		}

		return DirectX::SimpleMath::Vector3::Zero;
	}

	DirectX::SimpleMath::Vector3 SkinnedModelComponent::GetBoneWorldPosition(
		const int boneNum, 
		const DirectX::SimpleMath::Matrix& actorWorldMatrix
	)
	{
		if (!m_model) return DirectX::SimpleMath::Vector3::Zero;

		DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[boneNum];
		DirectX::SimpleMath::Matrix finalWorldMatrix = boneMatrix * actorWorldMatrix;

		return finalWorldMatrix.Translation();
	}

	DirectX::SimpleMath::Matrix SkinnedModelComponent::GetBoneWorldMatrix(
		const wchar_t* boneName,
		const DirectX::SimpleMath::Matrix& actorWorldMatrix
	)
	{
		if (!m_model) return DirectX::SimpleMath::Matrix::Identity;

		for (size_t i = 0; i < m_model->bones.size(); i++)
		{
			if (m_model->bones[i].name.find(boneName) != std::wstring::npos)
			{
				DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[i];
				DirectX::SimpleMath::Matrix finalWorldMatrix = boneMatrix * actorWorldMatrix;

				return finalWorldMatrix;
			}
		}

		return DirectX::SimpleMath::Matrix::Identity;
	}

	DirectX::SimpleMath::Matrix SkinnedModelComponent::GetBoneWorldMatrix(const int boneNum, const DirectX::SimpleMath::Matrix& actorWorldMatrix)
	{
		if (!m_model) return DirectX::SimpleMath::Matrix::Identity;

		if (boneNum < 0 || static_cast<size_t>(boneNum) >= m_model->bones.size())
		{
			return DirectX::SimpleMath::Matrix::Identity;
		}
		DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[boneNum];
		DirectX::SimpleMath::Matrix finalWorldMatrix = boneMatrix * actorWorldMatrix;

		return finalWorldMatrix;
	}

	int SkinnedModelComponent::GetBoneIndex(const std::wstring boneName)
	{
		return GetBoneIndexConst(boneName);
	}

	int SkinnedModelComponent::GetBoneIndexConst(const std::wstring& boneName) const
	{
		if (!m_model || boneName.empty()) return -1;
		for (size_t i = 0; i < m_model->bones.size(); i++)
		{
			if (m_model->bones[i].name.find(boneName) != std::wstring::npos)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}
#if HEIN_WITH_EDITOR
		
	void SkinnedModelComponent::OnInspectorGUI(GameContext& gameContext)
	{
		if (ImGui::CollapsingHeader("Skinned Model Component", ImGuiTreeNodeFlags_DefaultOpen))
		{
			HWND windowHandle = gameContext.deviceResources.GetWindow();
			if (!m_lastError.empty()) ImGui::TextColored(ImVec4(1, 0, 0, 1), "%s", m_lastError.c_str());
			ImGui::Checkbox("Visible", &m_isVisible);
			if (ImGui::Checkbox("Use Compute Skinning (CS)", &m_useComputeSkinning))
			{
				m_skinningDirty = true;
			}
			ImGui::Text("Bones: %zu", GetBoneCount());

			if (m_owner != nullptr)
			{
				std::vector<SkinnedModelComponent*> allModels = m_owner->GetComponents<SkinnedModelComponent>();
				if (allModels.size() > 1)
				{
					ImGui::Text("Attached Skinned Models: %zu (Active: %d)", allModels.size(), m_owner->GetActiveSkinnedModelIndex());
					if (ImGui::Button("Toggle Active Model (Key: M)"))
					{
						m_owner->ToggleSkinnedModel();
					}
				}
			}

			// Model Path Editor
			std::string modelPathStr = StringUtils::ToString(m_modelPath);
			if (ImGui::InputText("Model Path", &modelPathStr))
			{
				m_modelPath = StringUtils::ToWString(modelPathStr);
				m_needsReload = true;
			}

			ImGui::SameLine();
			if (ImGui::Button("Browse##Model"))
			{
				std::wstring file = HEIN::EditorUtils::OpenFileDialog(L"Model Files\0*.cmo;*.sdkmesh\0All Files\0*.*\0", windowHandle);
				if (!file.empty())
				{
					m_modelPath = HEIN::EditorUtils::MakeRelativePath(file);
					m_needsReload = true;
				}
			}

			// Texture Dir Editor
			std::string texDirStr = StringUtils::ToString(m_textureDir);
			if (ImGui::InputText("Texture Dir", &texDirStr))
			{
				m_textureDir = StringUtils::ToWString(texDirStr);
				m_needsReload = true;
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse##Tex"))
			{
				std::wstring selectedFolder = HEIN::EditorUtils::SelectFolder(windowHandle);
				if (!selectedFolder.empty())
				{
					m_textureDir = HEIN::EditorUtils::MakeRelativePath(selectedFolder);
					// Make sure it ends with a slash if it doesn't already, so the EffectFactory handles it correctly
					if (!m_textureDir.empty() && m_textureDir.back() != L'\\' && m_textureDir.back() != L'/')
					{
						m_textureDir += L'/';
					}
					m_needsReload = true;
				}
			}
		}

		if (m_needsReload)
		{
			m_needsReload = false;
			m_staticInputLayouts.clear();
			m_skinnedPartResources.clear();
			m_inputLayout.Reset();
			if (!m_modelPath.empty())
			{
				if (m_textureDir.empty())
				{
					std::filesystem::path p(m_modelPath);
					m_textureDir = p.parent_path().wstring() + L"/";
					for (wchar_t& c : m_textureDir) if (c == L'\\') c = L'/';
				}
				Initialize(gameContext, m_modelPath.c_str(), m_textureDir.c_str());
			}
		}
	}
#else
	void SkinnedModelComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

	nlohmann::json SkinnedModelComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		data["ModelPath"] = StringUtils::ToString(m_modelPath);
		data["TextureDir"] = StringUtils::ToString(m_textureDir);
		data["IsVisible"] = m_isVisible;
		data["UseComputeSkinning"] = m_useComputeSkinning;
		return data;
	}

	void SkinnedModelComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);
		m_legacyAnimImport = LegacySkinnedAnimationImport{};

		if (data.contains("IsVisible")) m_isVisible = data["IsVisible"];
		if (data.contains("UseComputeSkinning")) m_useComputeSkinning = data["UseComputeSkinning"];
		if (data.contains("ModelPath"))
		{
			m_modelPath = StringUtils::ToWString(data["ModelPath"].get<std::string>());
		}
		if (data.contains("TextureDir"))
		{
			m_textureDir = StringUtils::ToWString(data["TextureDir"].get<std::string>());
		}

		// Preserve legacy animation keys on older scene JSONs so InitializeAfterDeserialize auto-migrates them into AnimatorComponent.
		const bool hasLegacyKeys =
			data.contains("BaseAnimSetPath") ||
			data.contains("Animations") ||
			data.contains("EnableRootMotion") ||
			data.contains("RootMotionExtractY") ||
			data.contains("RootMotionMinSpeed") ||
			data.contains("RootBoneName") ||
			data.contains("UseInertialization") ||
			data.contains("AnimPrefix") ||
			data.contains("TranslationRetargetMode");
		if (hasLegacyKeys)
		{
			if (data.contains("EnableRootMotion")) m_legacyAnimImport.enableRootMotion = data["EnableRootMotion"];
			if (data.contains("RootMotionExtractY")) m_legacyAnimImport.rootMotionExtractY = data["RootMotionExtractY"];
			m_legacyAnimImport.rootMotionMinSpeed = std::max(0.0f, data.value("RootMotionMinSpeed", 0.5f));
			if (data.contains("RootBoneName"))
			{
				m_legacyAnimImport.rootBoneName = StringUtils::ToWString(data["RootBoneName"].get<std::string>());
			}
			m_legacyAnimImport.useInertialization = data.value("UseInertialization", true);
			if (data.contains("BaseAnimSetPath"))
			{
				m_legacyAnimImport.baseAnimSetPath = data["BaseAnimSetPath"].get<std::string>();
			}
			m_legacyAnimImport.animPrefix = data.value("AnimPrefix", std::string(""));
			if (data.contains("TranslationRetargetMode"))
			{
				const int modeInt = data["TranslationRetargetMode"].get<int>();
				m_legacyAnimImport.translationRetargetMode = (modeInt == static_cast<int>(DX::TranslationRetargetMode::SkeletonScaledRoot))
					? DX::TranslationRetargetMode::SkeletonScaledRoot
					: DX::TranslationRetargetMode::Animation;
			}
			else if (!m_legacyAnimImport.baseAnimSetPath.empty())
			{
				m_legacyAnimImport.translationRetargetMode = DX::TranslationRetargetMode::SkeletonScaledRoot;
			}
			if (data.contains("Animations") && data["Animations"].is_array())
			{
				for (const auto& animData : data["Animations"])
				{
					if (!animData.is_object() || !animData.contains("Name") || !animData.contains("Path")) continue;
					std::string name = animData["Name"];
					m_legacyAnimImport.animationPaths[name] = StringUtils::ToWString(animData["Path"].get<std::string>());
				}
			}
			m_legacyAnimImport.hasLegacyData =
				!m_legacyAnimImport.baseAnimSetPath.empty() ||
				!m_legacyAnimImport.animationPaths.empty() ||
				m_legacyAnimImport.enableRootMotion ||
				!m_legacyAnimImport.rootBoneName.empty() ||
				!m_legacyAnimImport.animPrefix.empty();
		}
	}

	void SkinnedModelComponent::InitializeAfterDeserialize(GameContext& gameContext)
	{
		if (!m_modelPath.empty())
		{
			if (m_textureDir.empty())
			{
				std::filesystem::path p(m_modelPath);
				m_textureDir = p.parent_path().wstring() + L"/";
			}
			Initialize(gameContext, m_modelPath.c_str(), m_textureDir.c_str());
		}

		if (m_owner != nullptr && m_legacyAnimImport.hasLegacyData)
		{
			auto* animator = m_owner->GetComponent<AnimatorComponent>();
			if (!animator)
			{
				animator = m_owner->AddComponent<AnimatorComponent>();
			}
			if (animator)
			{
				animator->ImportLegacyAnimationData(m_legacyAnimImport);
			}
			m_legacyAnimImport = LegacySkinnedAnimationImport{};
		}
	}

	void SkinnedModelComponent::ApplyLocalPose(const AnimationPose& finalPose)
	{
		if (!m_model || m_model->bones.empty()) return;
		const size_t boneCount = m_model->bones.size();
		if (finalPose.BoneCount() != boneCount) return;

		PoseBlender::ConvertTRSToMatrices(finalPose, m_composedLocalBones.get(), boneCount);
		m_hasComposedLocalBones = true;

		// Single hierarchy walk and inverse bind multiply per frame.
		m_model->CopyAbsoluteBoneTransforms(boneCount, m_composedLocalBones.get(), m_drawBones.get());
		if (m_model->invBindPoseMatrices)
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_skinBones[i] = DirectX::XMMatrixMultiply(m_model->invBindPoseMatrices[i], m_drawBones[i]);
			}
		}
		else
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_skinBones[i] = m_drawBones[i];
			}
		}
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::OverrideBones(const DirectX::SimpleMath::Matrix* localBones)
	{
		if (!m_model || !localBones) return;

		const size_t boneCount = m_model->bones.size();
		if (boneCount == 0) return;

		if (localBones != reinterpret_cast<const DirectX::SimpleMath::Matrix*>(m_composedLocalBones.get()))
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_composedLocalBones[i] = localBones[i];
			}
		}
		m_hasComposedLocalBones = true;

		// Safely cast the SimpleMath matrix array to the raw XMMATRIX array DirectXTK expects
		const DirectX::XMMATRIX* rawLocalBones = reinterpret_cast<const DirectX::XMMATRIX*>(localBones);

		// Converts local matrices down the hierarchy into absolute world-space bone matrices
		m_model->CopyAbsoluteBoneTransforms(boneCount, rawLocalBones, m_drawBones.get());

		// Apply inverse bind pose directly from the model so IK overrides work independently of clip state.
		if (m_model->invBindPoseMatrices)
		{
			for (size_t i = 0; i < boneCount; i++)
			{
				m_skinBones[i] = DirectX::XMMatrixMultiply(m_model->invBindPoseMatrices[i], m_drawBones[i]);
			}
		}
		else
		{
			for (size_t i = 0; i < boneCount; i++)
			{
				m_skinBones[i] = m_drawBones[i];
			}
		}
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::CaptureBoneSnapshot(BonePoseSnapshot& outSnapshot) const
	{
		outSnapshot.composedLocal.clear();
		outSnapshot.draw.clear();
		outSnapshot.skin.clear();
		outSnapshot.hasComposed = false;
		if (!m_model || m_model->bones.empty()) return;

		const size_t boneCount = m_model->bones.size();
		outSnapshot.composedLocal.resize(boneCount);
		outSnapshot.draw.resize(boneCount);
		outSnapshot.skin.resize(boneCount);
		for (size_t i = 0; i < boneCount; ++i)
		{
			outSnapshot.composedLocal[i] = DirectX::SimpleMath::Matrix(m_composedLocalBones[i]);
			outSnapshot.draw[i] = DirectX::SimpleMath::Matrix(m_drawBones[i]);
			outSnapshot.skin[i] = DirectX::SimpleMath::Matrix(m_skinBones[i]);
		}
		outSnapshot.hasComposed = m_hasComposedLocalBones;
	}

	void SkinnedModelComponent::RestoreBoneSnapshot(const BonePoseSnapshot& snapshot)
	{
		if (!m_model || m_model->bones.empty()) return;
		const size_t boneCount = m_model->bones.size();
		if (snapshot.composedLocal.size() != boneCount ||
			snapshot.draw.size() != boneCount ||
			snapshot.skin.size() != boneCount)
		{
			return;
		}
		for (size_t i = 0; i < boneCount; ++i)
		{
			m_composedLocalBones[i] = snapshot.composedLocal[i];
			m_drawBones[i] = snapshot.draw[i];
			m_skinBones[i] = snapshot.skin[i];
		}
		m_hasComposedLocalBones = snapshot.hasComposed;
		m_skinningDirty = true;
	}
} // namespace HEIN
