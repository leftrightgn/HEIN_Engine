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
		// Initialize skin/draw buffers and cache parent indices for zero-alloc bone mask building.
		for (size_t i = 0; i < boneCount; ++i)
		{
			m_drawBones[i] = DirectX::SimpleMath::Matrix::Identity;
			m_skinBones[i] = DirectX::SimpleMath::Matrix::Identity;
			m_composedLocalBones[i] = m_model->boneMatrices[i];
			m_cachedParentIndices[i] = m_model->bones[i].parentIndex;
		}
		ResizePoseBuffers(boneCount);
		m_inertializer.Reset();
		m_boneMasks.clear();
		m_maskNameToSlot.clear();
		++m_maskVersion;
		m_hasEvaluatedPose = false;
		m_overlayMaskDirty = true;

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

	
	int SkinnedModelComponent::GetRootBoneIndex() const
	{
		if (!m_model || m_model->bones.empty()) return -1;

		// Explicitly configured root bone name
		if (!m_rootBoneName.empty())
		{
			for (size_t i = 0; i < m_model->bones.size(); ++i)
			{
				if (m_model->bones[i].name.find(m_rootBoneName) != std::wstring::npos)
				{
					return static_cast<int>(i);
				}
			}
		}

		// Search common root bone naming conventions
		const wchar_t* commonNames[] = {
			L"mixamorig:Hips",
			L"Hips",
			L"hips",
			L"Root",
			L"root",
			L"Pelvis",
			L"pelvis",
			L"Bip01"
		};
		for (const wchar_t* name : commonNames)
		{
			for (size_t i = 0; i < m_model->bones.size(); ++i)
			{
				if (m_model->bones[i].name.find(name) != std::wstring::npos)
				{
					return static_cast<int>(i);
				}
			}
		}

		// Fallback: bone without parent (parentIndex == ModelBone::c_Invalid)
		for (size_t i = 0; i < m_model->bones.size(); ++i)
		{
			if (m_model->bones[i].parentIndex == DirectX::ModelBone::c_Invalid)
			{
				return static_cast<int>(i);
			}
		}

		// Default fallback: bone 0
		return 0;
	}

	bool SkinnedModelComponent::ShouldLockAndExtractRootMotion(const DX::AnimationSDKMESH* anim) const
	{
		if (!m_enableRootMotion || !anim)
		{
			return false;
		}
		const double duration = anim->GetEndTime();
		if (duration <= 0.0001)
		{
			return false;
		}

		float scaleXZ = 1.0f;
		if (m_owner != nullptr)
		{
			if (auto* transform = m_owner->GetComponent<TransformComponent>())
			{
				const DirectX::SimpleMath::Vector3 scale = transform->GetScale();
				const float maxAxis = std::max(std::abs(scale.x), std::abs(scale.z));
				if (maxAxis > 0.0001f)
				{
					scaleXZ = maxAxis;
				}
			}
		}

		// Looping clips use net start-to-end travel so idle hip sway never locks hips;
		// one-shot clips use peak excursion so lunge-and-return moves still drive the capsule.
		const float modelDisp = anim->IsLooping()
			? anim->GetScaledRootNetHorizDisplacement()
			: anim->GetScaledRootHorizSpan();
		const float worldSpeed = (modelDisp * scaleXZ) / static_cast<float>(duration);
		return worldSpeed >= m_rootMotionMinSpeed;
	}

	DirectX::SimpleMath::Vector3 SkinnedModelComponent::ExtractClipRootMotionDelta(
		DX::AnimationSDKMESH* anim,
		int rootIdx,
		double& inOutPrevTime,
		bool& inOutHasPrev
	)
	{
		if (!anim || rootIdx < 0) return DirectX::SimpleMath::Vector3::Zero;

		double currentAnimTime = anim->GetAnimTime();
		double clipDuration = anim->GetEndTime();

		if (clipDuration <= 0.0001)
		{
			return DirectX::SimpleMath::Vector3::Zero;
		}

		uint32_t numKeys = anim->GetNumAnimationKeys();
		if (numKeys == 0) return DirectX::SimpleMath::Vector3::Zero;

		if (!inOutHasPrev)
		{
			inOutHasPrev = true;
			inOutPrevTime = currentAnimTime;
			return DirectX::SimpleMath::Vector3::Zero;
		}

		double prevAnimTime = inOutPrevTime;
		inOutPrevTime = currentAnimTime;

		DirectX::SimpleMath::Vector3 startPos = anim->GetRootTranslationAtKey(rootIdx, 0);
		// Use the extrapolated cycle end for looping clips so wrap deltas match the continuous stride.
		DirectX::SimpleMath::Vector3 endPos = anim->IsLooping()
			? anim->GetRootTranslationAtTime(rootIdx, clipDuration)
			: anim->GetRootTranslationAtKey(rootIdx, numKeys - 1);
		DirectX::SimpleMath::Vector3 cycleDisplacement = endPos - startPos;

		DirectX::SimpleMath::Vector3 rawDelta = DirectX::SimpleMath::Vector3::Zero;

		if (!anim->IsLooping())
		{
			double tPrev = (prevAnimTime < 0.0) ? 0.0 : ((prevAnimTime > clipDuration) ? clipDuration : prevAnimTime);
			double tCurr = (currentAnimTime < 0.0) ? 0.0 : ((currentAnimTime > clipDuration) ? clipDuration : currentAnimTime);
			if (tCurr >= tPrev)
			{
				DirectX::SimpleMath::Vector3 pPrev = anim->GetRootTranslationAtTime(rootIdx, tPrev);
				DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
				rawDelta = pCurr - pPrev;
			}
			else
			{
				DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
				rawDelta = pCurr - startPos;
			}

			if (!m_rootMotionExtractY)
			{
				rawDelta.y = 0.0f;
			}

			return rawDelta;
		}

		int prevCycle = static_cast<int>(std::floor(prevAnimTime / clipDuration));
		int currentCycle = static_cast<int>(std::floor(currentAnimTime / clipDuration));

		if (currentCycle == prevCycle)
		{
			double tPrev = prevAnimTime - prevCycle * clipDuration;
			double tCurr = currentAnimTime - currentCycle * clipDuration;
			DirectX::SimpleMath::Vector3 pPrev = anim->GetRootTranslationAtTime(rootIdx, tPrev);
			DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
			rawDelta = pCurr - pPrev;
		}
		else if (currentCycle > prevCycle)
		{
			double tPrev = prevAnimTime - prevCycle * clipDuration;
			double tCurr = currentAnimTime - currentCycle * clipDuration;

			DirectX::SimpleMath::Vector3 pPrev = anim->GetRootTranslationAtTime(rootIdx, tPrev);
			DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);

			DirectX::SimpleMath::Vector3 deltaFromPrevToEnd = endPos - pPrev;
			int fullCycles = (currentCycle - prevCycle) - 1;
			DirectX::SimpleMath::Vector3 fullCyclesDelta = cycleDisplacement * static_cast<float>(fullCycles > 0 ? fullCycles : 0);
			DirectX::SimpleMath::Vector3 deltaFromStartToCurr = pCurr - startPos;

			rawDelta = deltaFromPrevToEnd + fullCyclesDelta + deltaFromStartToCurr;
		}
		else
		{
			// animTime jumped backwards (e.g. animation restarted)
			double tCurr = currentAnimTime - currentCycle * clipDuration;
			DirectX::SimpleMath::Vector3 pCurr = anim->GetRootTranslationAtTime(rootIdx, tCurr);
			rawDelta = pCurr - startPos;
		}

		if (!m_rootMotionExtractY)
		{
			rawDelta.y = 0.0f;
		}

		return rawDelta;
	}

	void SkinnedModelComponent::LockRootBoneTRS(
		AnimationPose& pose,
		int rootIdx,
		const DirectX::SimpleMath::Vector3& initialPos
	)
	{
		if (rootIdx < 0 || static_cast<size_t>(rootIdx) >= pose.BoneCount()) return;

		DirectX::SimpleMath::Vector3& rootTrans = pose.localBones[static_cast<size_t>(rootIdx)].translation;
		if (m_rootMotionExtractY)
		{
			rootTrans = initialPos;
			m_rootBoneLocalDeltaY = 0.0f;
		}
		else
		{
			// Preserve vertical Y translation so hip bobbing / dips stay on the mesh
			m_rootBoneLocalDeltaY = rootTrans.y - initialPos.y;
			rootTrans.x = initialPos.x;
			rootTrans.z = initialPos.z;
		}
	}

	void SkinnedModelComponent::ResizePoseBuffers(size_t boneCount)
	{
		m_basePose.Resize(boneCount);
		m_targetPose.Resize(boneCount);
		m_snapshotPose.Resize(boneCount);
		m_overlayPose.Resize(boneCount);
		m_overlaySnapshotPose.Resize(boneCount);
		m_overlayBlendPose.Resize(boneCount);
		m_additivePose.Resize(boneCount);
		m_additiveRefPose.Resize(boneCount);
		m_additiveDeltaPose.Resize(boneCount);
		m_poseLayerSamplePose.Resize(boneCount);
		m_poseLayerRefPose.Resize(boneCount);
		m_poseLayerDeltaPose.Resize(boneCount);
		m_finalPose.Resize(boneCount);
		m_inertializer.Resize(boneCount);
	}

	void SkinnedModelComponent::CaptureFinalPoseSnapshot(AnimationPose& outPose) const
	{
		if (!m_model || m_model->bones.empty()) return;
		const size_t boneCount = m_model->bones.size();
		if (m_hasEvaluatedPose && m_finalPose.BoneCount() == boneCount)
		{
			outPose.localBones = m_finalPose.localBones;
			return;
		}
		if (outPose.BoneCount() != boneCount)
		{
			outPose.Resize(boneCount);
		}
		if (m_currentAnimation != nullptr)
		{
			m_currentAnimation->SampleLocalTRS(*m_model, boneCount, outPose.localBones.data());
		}
		else
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				outPose.localBones[i] = BoneTRS::FromMatrix(m_model->boneMatrices[i]);
			}
		}
	}

	void SkinnedModelComponent::ApplyRootMotionDeltaToWorld(const DirectX::SimpleMath::Vector3& localDelta, float deltaTime)
	{
		// If animation time-scale is frozen (0.0f wind-up pause or hitstop), hold position with zero velocity
		// while keeping m_hasActiveRootMotion latched so the character stays planted in place.
		if (m_owner != nullptr && m_owner->GetEffectiveTimeScale() <= 0.0001f)
		{
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
			if (m_isVisible && m_enableRootMotion && m_currentAnimation != nullptr)
			{
				m_hasActiveRootMotion = true;
			}
			return;
		}

		DirectX::SimpleMath::Vector3 worldDelta = DirectX::SimpleMath::Vector3::Zero;
		if (m_owner != nullptr)
		{
			auto* transform = m_owner->GetComponent<TransformComponent>();
			if (transform != nullptr)
			{
				DirectX::SimpleMath::Vector3 scaledDelta = localDelta * transform->GetScale();
				worldDelta = DirectX::SimpleMath::Vector3::Transform(scaledDelta, transform->GetRotation());
			}
		}

		m_rootMotionDelta = worldDelta;

		// Divide by unscaled frame deltaTime so slow-motion time-scales proportionally reduce velocity
		// instead of canceling out in (worldDelta / scaledDt).
		float rawDt = (m_owner != nullptr && m_owner->GetUnscaledDeltaTime() > 0.0001f)
			? m_owner->GetUnscaledDeltaTime()
			: ((deltaTime > 0.0001f) ? deltaTime : 0.016f);

		float deadzone = 0.0001f * (m_owner != nullptr ? std::max(0.01f, m_owner->GetEffectiveTimeScale()) : 1.0f);
		if (m_isVisible && worldDelta.LengthSquared() > deadzone)
		{
			m_hasActiveRootMotion = true;
			DirectX::SimpleMath::Vector3 computedVel = worldDelta / rawDt;

			float speedSq = computedVel.LengthSquared();
			constexpr float MAX_ROOT_SPEED = 60.0f; // Sane limit prevents velocity explosions
			if (speedSq > MAX_ROOT_SPEED * MAX_ROOT_SPEED)
			{
				computedVel = (computedVel / std::sqrt(speedSq)) * MAX_ROOT_SPEED;
			}

			m_rootMotionVelocity = computedVel;
		}
		else
		{
			m_hasActiveRootMotion = false;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
		}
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
		if (!m_model) return;
		const size_t boneCount = m_model->bones.size();
		if (boneCount == 0) return;

		// Let AnimatorComponent evaluate its active IPoseSource right before clip sampling so zero 1-frame lag occurs.
		if (m_owner != nullptr && m_isVisible)
		{
			if (auto* animator = m_owner->GetComponent<AnimatorComponent>())
			{
				animator->DriveModel(this, deltaTime);
			}
		}

		m_hasComposedLocalBones = false;

		int rootIdx = m_enableRootMotion ? GetRootBoneIndex() : -1;
		m_isLockingRootXZ = false;
		if (!m_enableRootMotion || rootIdx < 0 || m_currentAnimation == nullptr)
		{
			m_hasActiveRootMotion = false;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
			m_rootMotionVelocity = DirectX::SimpleMath::Vector3::Zero;
		}

		const bool hasOverlay = (m_overlayActive || m_overlayWeight > 0.001f) && m_overlayAnimation != nullptr;
		const bool hasAdditive = m_additiveAnimation != nullptr && m_additiveWeight > 0.0001f;
		const bool hasPoseLayers = !m_poseLayers.empty();
		if (m_currentAnimation == nullptr && !m_isBlending && !hasOverlay && !hasAdditive && !hasPoseLayers)
		{
			return;
		}

		if (m_basePose.BoneCount() != boneCount)
		{
			ResizePoseBuffers(boneCount);
		}

		if (m_isBlending)
		{
			if (m_useInertialization || (!m_blendFromSnapshot && m_currentAnimation == m_targetAnimation) || m_targetAnimation == nullptr)
			{
				m_isBlending = false;
				m_blendFromSnapshot = false;
				m_targetAnimation = nullptr;
			}
		}

		if (!m_useInertialization && m_isBlending && m_currentAnimation != nullptr && m_targetAnimation != nullptr)
		{
			m_blendTimer += deltaTime;
			float rawFactor = (m_blendDuration > 0.0001f) ? std::clamp(m_blendTimer / m_blendDuration, 0.0f, 1.0f) : 1.0f;
			float blendFactor = rawFactor * rawFactor * (3.0f - 2.0f * rawFactor);

			if (rawFactor >= 1.0f)
			{
				m_currentAnimation = m_targetAnimation;
				m_targetAnimation = nullptr;
				m_isBlending = false;
				m_blendFromSnapshot = false;

				// Transfer target tracking state to active tracking state
				m_prevAnimTime = m_targetPrevAnimTime;
				m_initialRootTranslation = m_targetInitialRootTranslation;
				m_hasPrevRootTranslation = m_targetHasPrevRootTranslation;
				m_targetHasPrevRootTranslation = false;

				m_currentAnimation->Update(deltaTime);
				m_currentAnimation->SampleLocalTRS(*m_model, boneCount, m_basePose.localBones.data());

				const bool extractCurrent = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_currentAnimation);
				if (extractCurrent)
				{
					DirectX::SimpleMath::Vector3 localDelta = ExtractClipRootMotionDelta(
						m_currentAnimation, rootIdx,
						m_prevAnimTime, m_hasPrevRootTranslation
					);
					LockRootBoneTRS(m_basePose, rootIdx, m_initialRootTranslation);
					ApplyRootMotionDeltaToWorld(localDelta, deltaTime);
					m_isLockingRootXZ = true;
				}
				else if (m_enableRootMotion && rootIdx >= 0)
				{
					// Keep Hips XZ unlocked on stationary clips so natural hip sway prevents foot skating.
					m_hasPrevRootTranslation = false;
					m_rootBoneLocalDeltaY = 0.0f;
					ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
				}
				m_finalPose.localBones = m_basePose.localBones;
			}
			else
			{
				if (m_blendFromSnapshot)
				{
					m_targetAnimation->Update(deltaTime);
					m_targetAnimation->SampleLocalTRS(*m_model, boneCount, m_targetPose.localBones.data());

					const bool extractTarget = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_targetAnimation);
					if (extractTarget)
					{
						DirectX::SimpleMath::Vector3 deltaB = ExtractClipRootMotionDelta(
							m_targetAnimation, rootIdx,
							m_targetPrevAnimTime, m_targetHasPrevRootTranslation
						);
						LockRootBoneTRS(m_targetPose, rootIdx, m_targetInitialRootTranslation);
						ApplyRootMotionDeltaToWorld(deltaB, deltaTime);
						m_isLockingRootXZ = true;
					}
					else if (m_enableRootMotion && rootIdx >= 0)
					{
						m_targetHasPrevRootTranslation = false;
						m_rootBoneLocalDeltaY = 0.0f;
						ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
					}
					PoseBlender::BlendPose(m_snapshotPose, m_targetPose, blendFactor, m_finalPose);
				}
				else
				{
					m_currentAnimation->Update(deltaTime);
					m_targetAnimation->Update(deltaTime);
					m_currentAnimation->SampleLocalTRS(*m_model, boneCount, m_basePose.localBones.data());
					m_targetAnimation->SampleLocalTRS(*m_model, boneCount, m_targetPose.localBones.data());

					const bool extractA = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_currentAnimation);
					const bool extractB = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_targetAnimation);
					if (extractA || extractB)
					{
						DirectX::SimpleMath::Vector3 deltaA = DirectX::SimpleMath::Vector3::Zero;
						if (extractA)
						{
							deltaA = ExtractClipRootMotionDelta(
								m_currentAnimation, rootIdx,
								m_prevAnimTime, m_hasPrevRootTranslation
							);
							LockRootBoneTRS(m_basePose, rootIdx, m_initialRootTranslation);
						}
						else if (m_enableRootMotion && rootIdx >= 0)
						{
							m_hasPrevRootTranslation = false;
						}

						DirectX::SimpleMath::Vector3 deltaB = DirectX::SimpleMath::Vector3::Zero;
						if (extractB)
						{
							deltaB = ExtractClipRootMotionDelta(
								m_targetAnimation, rootIdx,
								m_targetPrevAnimTime, m_targetHasPrevRootTranslation
							);
							LockRootBoneTRS(m_targetPose, rootIdx, m_targetInitialRootTranslation);
						}
						else if (m_enableRootMotion && rootIdx >= 0)
						{
							m_targetHasPrevRootTranslation = false;
						}

						DirectX::SimpleMath::Vector3 blendedDelta = DirectX::SimpleMath::Vector3::Lerp(deltaA, deltaB, blendFactor);
						ApplyRootMotionDeltaToWorld(blendedDelta, deltaTime);
						m_isLockingRootXZ = true;
					}
					else if (m_enableRootMotion && rootIdx >= 0)
					{
						m_hasPrevRootTranslation = false;
						m_targetHasPrevRootTranslation = false;
						m_rootBoneLocalDeltaY = 0.0f;
						ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
					}
					PoseBlender::BlendPose(m_basePose, m_targetPose, blendFactor, m_finalPose);
				}
			}
		}
		else if (m_currentAnimation != nullptr)
		{
			m_currentAnimation->Update(deltaTime);
			m_currentAnimation->SampleLocalTRS(*m_model, boneCount, m_basePose.localBones.data());

			// Extract and lock root XZ only on clips with real horizontal travel; stationary clips keep natural hip sway.
			const bool extractCurrent = (rootIdx >= 0) && ShouldLockAndExtractRootMotion(m_currentAnimation);
			if (extractCurrent)
			{
				if (!m_hasPrevRootTranslation)
				{
					m_initialRootTranslation = m_currentAnimation->GetRootTranslationAtKey(rootIdx, 0);
				}
				DirectX::SimpleMath::Vector3 localDelta = ExtractClipRootMotionDelta(
					m_currentAnimation, rootIdx,
					m_prevAnimTime, m_hasPrevRootTranslation
				);
				LockRootBoneTRS(m_basePose, rootIdx, m_initialRootTranslation);
				ApplyRootMotionDeltaToWorld(localDelta, deltaTime);
				m_isLockingRootXZ = true;
			}
			else if (m_enableRootMotion && rootIdx >= 0)
			{
				m_hasPrevRootTranslation = false;
				m_rootBoneLocalDeltaY = 0.0f;
				m_allowRootXZInertialize = true;
				ApplyRootMotionDeltaToWorld(DirectX::SimpleMath::Vector3::Zero, deltaTime);
			}

			if (m_useInertialization)
			{
				// Let XZ hip offsets spring smoothly when entering or leaving an unlocked stationary clip.
				const int inertialLockRootIdx = (extractCurrent && !m_allowRootXZInertialize) ? rootIdx : -1;
				m_inertializer.Update(
					deltaTime,
					m_basePose,
					m_finalPose,
					inertialLockRootIdx,
					!m_rootMotionExtractY
				);
				if (extractCurrent && !m_inertializer.IsActive())
				{
					m_allowRootXZInertialize = false;
				}
			}
			else
			{
				m_finalPose.localBones = m_basePose.localBones;
			}
		}
		else
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				m_basePose.localBones[i] = BoneTRS::FromMatrix(m_model->boneMatrices[i]);
			}
			m_finalPose.localBones = m_basePose.localBones;
			m_rootMotionDelta = DirectX::SimpleMath::Vector3::Zero;
		}

		// Evaluate persistent named masked pose layers (e.g., weapon stances and draw/sheathe transitions) in ascending priority.
		if (hasPoseLayers)
		{
			for (size_t li = 0; li < m_poseLayers.size(); ++li)
			{
				PoseLayer& layer = m_poseLayers[li];
				if (layer.clip == nullptr)
				{
					layer.currentWeight = 0.0f;
					layer.targetWeight = 0.0f;
					continue;
				}

				const double endTime = layer.clip->GetEndTime();
				if (deltaTime > 0.0f && endTime > 0.0001)
				{
					layer.playbackTime += static_cast<double>(deltaTime);
					if (layer.looping)
					{
						layer.playbackTime = std::fmod(layer.playbackTime, endTime);
						if (layer.playbackTime < 0.0)
						{
							layer.playbackTime += endTime;
						}
					}
					else if (layer.playbackTime > endTime)
					{
						layer.playbackTime = endTime;
					}
				}

				const float maxStep = std::max(0.001f, layer.blendSpeed) * std::max(0.0f, deltaTime);
				if (layer.currentWeight < layer.targetWeight)
				{
					layer.currentWeight = std::min(layer.targetWeight, layer.currentWeight + maxStep);
				}
				else if (layer.currentWeight > layer.targetWeight)
				{
					layer.currentWeight = std::max(layer.targetWeight, layer.currentWeight - maxStep);
				}

				if (layer.currentWeight <= 0.0001f)
				{
					continue;
				}

				const BoneMaskAsset* activeMask = nullptr;
				if (!layer.maskName.empty())
				{
					activeMask = ResolveBoneMask(GetMaskHandle(layer.maskName));
				}
				if (activeMask == nullptr)
				{
					if (layer.maskDirty || layer.maskAsset.boneWeights.size() != boneCount)
					{
						BuildSubtreeMaskAsset(layer.splitBone, layer.layerName + "_Mask", layer.maskAsset);
						layer.maskDirty = false;
					}
					activeMask = &layer.maskAsset;
				}

				// Sample at the layer's independent clock so base locomotion clips never mutate shared clip cursors.
				layer.clip->SampleLocalTRSAtTime(*m_model, layer.playbackTime, layer.looping, boneCount, m_poseLayerSamplePose.localBones.data());
				if (layer.isAdditive)
				{
					layer.clip->SampleLocalTRSAtTime(*m_model, 0.0, false, boneCount, m_poseLayerRefPose.localBones.data());
					PoseBlender::ComputeAdditiveDelta(
						m_poseLayerSamplePose,
						m_poseLayerRefPose,
						GetRootBoneIndex(),
						layer.rotationOnlyChildren,
						m_poseLayerDeltaPose
					);
					PoseBlender::ApplyAdditive(m_finalPose, m_poseLayerDeltaPose, activeMask, layer.currentWeight);
				}
				else
				{
					PoseBlender::BlendMaskedOverride(m_finalPose, m_poseLayerSamplePose, *activeMask, layer.currentWeight);
				}

				// Apply optional live per-bone local Euler tweaks scaled by this layer's active blend weight.
				for (const BoneRotationOffset& offset : layer.boneOffsets)
				{
					if (offset.rotationDeg.LengthSquared() <= 1e-6f) continue;
					const int boneIdx = GetBoneIndexConst(m_skeletonProfile.GetBone(offset.bone));
					if (boneIdx < 0 || static_cast<size_t>(boneIdx) >= boneCount) continue;

					const DirectX::XMVECTOR deltaQ = DirectX::XMQuaternionRotationRollPitchYaw(
						DirectX::XMConvertToRadians(offset.rotationDeg.x),
						DirectX::XMConvertToRadians(offset.rotationDeg.y),
						DirectX::XMConvertToRadians(offset.rotationDeg.z)
					);
					// Slerp from identity so bone tweaks fade smoothly to zero when this layer blends out.
					const DirectX::XMVECTOR scaledDelta = DirectX::XMQuaternionSlerp(
						DirectX::XMQuaternionIdentity(),
						deltaQ,
						layer.currentWeight
					);
					const DirectX::XMVECTOR baseQ = DirectX::XMQuaternionNormalize(
						DirectX::XMLoadFloat4(&m_finalPose.localBones[boneIdx].rotation)
					);
					const DirectX::XMVECTOR finalQ = DirectX::XMQuaternionNormalize(
						DirectX::XMQuaternionMultiply(scaledDelta, baseQ)
					);
					DirectX::XMStoreFloat4(&m_finalPose.localBones[boneIdx].rotation, finalQ);
				}
			}

			// Drop inactive layers once their fade-out reaches zero.
			for (size_t li = 0; li < m_poseLayers.size();)
			{
				if (m_poseLayers[li].targetWeight <= 0.0001f && m_poseLayers[li].currentWeight <= 0.0001f)
				{
					m_poseLayers.erase(m_poseLayers.begin() + static_cast<ptrdiff_t>(li));
				}
				else
				{
					++li;
				}
			}
		}

		// Transient upper-body action overlay layer composed in pure TRS space.
		if (hasOverlay)
		{
			if (m_overlayMaskDirty || m_overlayMaskAsset.boneWeights.size() != boneCount)
			{
				RebuildOverlayMask(m_overlaySplitBone);
			}

			if (m_overlayActive)
			{
				// Skip ticking the overlay clip when it is also the base or crossfade target
				if (m_overlayAnimation != m_currentAnimation && m_overlayAnimation != m_targetAnimation)
				{
					m_overlayAnimation->Update(deltaTime);
				}
				m_overlayAnimation->SampleLocalTRS(*m_model, boneCount, m_overlayPose.localBones.data());

				float blendAlpha = 1.0f;
				if (m_overlayHasBlend)
				{
					m_overlayBlendTimer += deltaTime;
					float rawOverlayT = (m_overlayBlendDuration > 0.0001f)
						? std::clamp(m_overlayBlendTimer / m_overlayBlendDuration, 0.0f, 1.0f)
						: 1.0f;
					blendAlpha = rawOverlayT * rawOverlayT * (3.0f - 2.0f * rawOverlayT);
					if (rawOverlayT >= 1.0f)
					{
						m_overlayHasBlend = false;
					}
				}

				const AnimationPose& srcOverlay = (m_overlayHasBlend && m_overlaySnapshotPose.BoneCount() == boneCount)
					? (PoseBlender::BlendPose(m_overlaySnapshotPose, m_overlayPose, blendAlpha, m_overlayBlendPose), m_overlayBlendPose)
					: m_overlayPose;

				PoseBlender::BlendMaskedOverride(m_finalPose, srcOverlay, m_overlayMaskAsset, 1.0f);
			}
			else
			{
				m_overlayBlendTimer += deltaTime;
				float rawFadeT = (m_overlayBlendDuration > 0.0001f)
					? std::clamp(m_overlayBlendTimer / m_overlayBlendDuration, 0.0f, 1.0f)
					: 1.0f;
				float fadeT = rawFadeT * rawFadeT * (3.0f - 2.0f * rawFadeT);
				m_overlayWeight = 1.0f - fadeT;

				if (rawFadeT >= 1.0f || m_overlaySnapshotPose.BoneCount() != boneCount)
				{
					m_overlayWeight = 0.0f;
					m_overlayHasBlend = false;
					m_overlayAnimation = nullptr;
					m_overlayAnimationName.clear();
				}
				else
				{
					PoseBlender::BlendMaskedOverride(m_finalPose, m_overlaySnapshotPose, m_overlayMaskAsset, m_overlayWeight);
				}
			}
		}

		// Optional additive layer computed against frame 0 and layered on top of moving base/overlay poses.
		if (hasAdditive)
		{
			if (m_additiveAnimation != m_currentAnimation &&
				m_additiveAnimation != m_targetAnimation &&
				m_additiveAnimation != m_overlayAnimation)
			{
				m_additiveAnimation->Update(deltaTime);
			}
			m_additiveAnimation->SampleLocalTRS(*m_model, boneCount, m_additivePose.localBones.data());
			m_additiveAnimation->SampleLocalTRSAtTime(*m_model, 0.0, false, boneCount, m_additiveRefPose.localBones.data());
			PoseBlender::ComputeAdditiveDelta(
				m_additivePose,
				m_additiveRefPose,
				GetRootBoneIndex(),
				m_additiveRotationOnlyChildren,
				m_additiveDeltaPose
			);
			PoseBlender::ApplyAdditive(
				m_finalPose,
				m_additiveDeltaPose,
				ResolveBoneMask(m_additiveMaskHandle),
				m_additiveWeight
			);
		}

		PoseBlender::ConvertTRSToMatrices(m_finalPose, m_composedLocalBones.get(), boneCount);
		m_hasComposedLocalBones = true;
		m_hasEvaluatedPose = true;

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

				const HEIN::CachedLightingEnvironment* cachedEnv = gameContext.actorManager ? &gameContext.actorManager->GetCachedLighting() : nullptr;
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

				if (activeLight)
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
			: DirectX::SimpleMath::Matrix::Identity;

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

	void SkinnedModelComponent::LoadAnimationInternal(const std::string& name, const wchar_t* animPath, bool isBaseSetClip)
	{
		if (!m_model || !animPath || animPath[0] == L'\0') return;
		m_hasComposedLocalBones = false;

		try
		{
			// The Animation loader strictly requires backslashes in the file path or loading will fail.
			std::wstring safePath = animPath;
			for (wchar_t& c : safePath)
			{
				if (c == L'/') c = L'\\';
			}

			std::unique_ptr<DX::AnimationSDKMESH> newAnim = std::make_unique<DX::AnimationSDKMESH>();
			DX::ThrowIfFailed(newAnim->Load(safePath.c_str()));
			newAnim->Bind(*m_model, m_translationRetargetMode, GetRootBoneIndex());

			bool wasCurrent = (m_currentAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_currentAnimation == m_animations[name].get());
			bool wasTarget = (m_targetAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_targetAnimation == m_animations[name].get());
			bool wasOverlay = (m_overlayAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_overlayAnimation == m_animations[name].get());
			bool wasAdditive = (m_additiveAnimation != nullptr && m_animations.find(name) != m_animations.end() && m_additiveAnimation == m_animations[name].get());

			m_animations[name] = std::move(newAnim);
			if (isBaseSetClip)
			{
				m_baseAnimationPaths[name] = animPath;
			}
			else
			{
				m_animationPaths[name] = animPath;
			}

			if (m_currentAnimation == nullptr || wasCurrent)
			{
				m_currentAnimation = m_animations[name].get();
			}
			if (wasTarget)
			{
				m_targetAnimation = m_animations[name].get();
			}
			if (wasOverlay)
			{
				m_overlayAnimation = m_animations[name].get();
			}
			if (wasAdditive)
			{
				m_additiveAnimation = m_animations[name].get();
			}
			RebuildClipSlots();
		}
		catch (const std::exception& e)
		{
			char buffer[512];
			sprintf_s(buffer, "Failed to load animation '%s' (%ls): %s\n", name.c_str(), animPath, e.what());
			m_lastError = buffer;
			OutputDebugStringA(buffer);
		}
	}

	void SkinnedModelComponent::LoadAnimation(const std::string& name, const wchar_t* animPath)
	{
		LoadAnimationInternal(name, animPath, false);
	}

	void SkinnedModelComponent::LoadBaseAnimSet(const std::string& animSetPath)
	{
		m_baseAnimationPaths.clear();
		if (animSetPath.empty() || !m_model) return;

		const std::vector<std::string> candidates = {
			animSetPath,
			"Dual/" + animSetPath,
			"../" + animSetPath,
			"../Dual/" + animSetPath
		};

		std::ifstream file;
		for (const std::string& candidate : candidates)
		{
			file.open(candidate);
			if (file.is_open()) break;
		}
		if (!file.is_open())
		{
			OutputDebugStringA(("Failed to open BaseAnimSet file: " + animSetPath + "\n").c_str());
			return;
		}

		try
		{
			nlohmann::json setData;
			file >> setData;
			const char* arrayKey = setData.contains("animations") ? "animations" : (setData.contains("Animations") ? "Animations" : nullptr);
			if (arrayKey && setData[arrayKey].is_array())
			{
				for (const auto& entry : setData[arrayKey])
				{
					if (!entry.is_object()) continue;
					std::string animName = entry.value("Name", entry.value("name", std::string()));
					std::string animRelPath = entry.value("Path", entry.value("path", std::string()));
					if (!animName.empty() && !animRelPath.empty())
					{
						LoadAnimationInternal(animName, StringUtils::ToWString(animRelPath).c_str(), true);
					}
				}
			}
		}
		catch (const std::exception& e)
		{
			OutputDebugStringA(("Failed to parse BaseAnimSet JSON '" + animSetPath + "': " + e.what() + "\n").c_str());
		}
	}

	void SkinnedModelComponent::ReloadAllAnimations()
	{
		// Remove non-overridden clips from the previous base set before loading the new base set + actor overrides
		for (const auto& kv : m_baseAnimationPaths)
		{
			if (m_animationPaths.find(kv.first) != m_animationPaths.end()) continue;
			auto animIt = m_animations.find(kv.first);
			if (animIt != m_animations.end())
			{
				if (m_currentAnimation == animIt->second.get()) m_currentAnimation = nullptr;
				if (m_targetAnimation == animIt->second.get())
				{
					m_targetAnimation = nullptr;
					m_isBlending = false;
					m_blendFromSnapshot = false;
				}
				if (m_overlayAnimation == animIt->second.get())
				{
					m_overlayAnimation = nullptr;
					m_overlayAnimationName.clear();
					m_overlayActive = false;
					m_overlayHasBlend = false;
					m_overlayWeight = 0.0f;
				}
				if (m_additiveAnimation == animIt->second.get())
				{
					m_additiveAnimation = nullptr;
					m_additiveAnimationName.clear();
					m_additiveWeight = 0.0f;
				}
				for (auto& layer : m_poseLayers)
				{
					if (layer.clip == animIt->second.get())
					{
						layer.clip = nullptr;
					}
				}
				m_animations.erase(animIt);
			}
		}
		m_baseAnimationPaths.clear();

		if (!m_model)
		{
			RebuildClipSlots();
			return;
		}

		// Load shared base set first so per-actor overrides applied afterward always take precedence
		if (!m_baseAnimSetPath.empty())
		{
			LoadBaseAnimSet(m_baseAnimSetPath);
		}
		for (const auto& pair : m_animationPaths)
		{
			LoadAnimationInternal(pair.first, pair.second.c_str(), false);
		}

		if (m_currentAnimation == nullptr)
		{
			auto idleIt = m_animations.find("Idle");
			if (idleIt != m_animations.end())
			{
				m_currentAnimation = idleIt->second.get();
			}
			else if (!m_animations.empty())
			{
				m_currentAnimation = m_animations.begin()->second.get();
			}
		}
		RebuildClipSlots();
		for (auto& layer : m_poseLayers)
		{
			layer.clip = FindAnimationWithPrefix(layer.clipName);
			layer.maskDirty = true;
		}
		m_inertializer.Reset();
		m_hasEvaluatedPose = false;
		ResetRootMotionTracking();
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::SetBaseAnimSetPath(const std::string& path)
	{
		m_baseAnimSetPath = path;
		if (m_model)
		{
			ReloadAllAnimations();
		}
	}

	void SkinnedModelComponent::SetTranslationRetargetMode(DX::TranslationRetargetMode mode)
	{
		if (m_translationRetargetMode == mode) return;
		m_translationRetargetMode = mode;
		for (auto& pair : m_animations)
		{
			if (pair.second)
			{
				pair.second->SetTranslationRetargetMode(mode);
			}
		}
		ResetRootMotionTracking();
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::RemoveAnimation(const std::string& name)
	{
		m_animationPaths.erase(name);

		// If the clip exists in the loaded BaseAnimSet, restore the base clip instead of deleting it completely
		auto baseIt = m_baseAnimationPaths.find(name);
		if (baseIt != m_baseAnimationPaths.end() && m_model)
		{
			LoadAnimationInternal(name, baseIt->second.c_str(), true);
			return;
		}

		auto it = m_animations.find(name);
		if (it != m_animations.end())
		{
			if (m_currentAnimation == it->second.get())
			{
				m_currentAnimation = nullptr;
			}
			if (m_targetAnimation == it->second.get())
			{
				m_targetAnimation = nullptr;
				m_isBlending = false;
				m_blendFromSnapshot = false;
			}
			if (m_overlayAnimation == it->second.get())
			{
				m_overlayAnimation = nullptr;
				m_overlayAnimationName.clear();
				m_overlayActive = false;
				m_overlayHasBlend = false;
				m_overlayWeight = 0.0f;
			}
			if (m_additiveAnimation == it->second.get())
			{
				m_additiveAnimation = nullptr;
				m_additiveAnimationName.clear();
				m_additiveWeight = 0.0f;
			}
			for (auto& layer : m_poseLayers)
			{
				if (layer.clip == it->second.get())
				{
					layer.clip = nullptr;
					layer.targetWeight = 0.0f;
				}
			}
			m_animations.erase(it);
		}

		if (m_currentAnimation == nullptr && !m_animations.empty())
		{
			m_currentAnimation = m_animations.begin()->second.get();
		}
		RebuildClipSlots();
	}

	void SkinnedModelComponent::RebuildClipSlots()
	{
		m_clipSlots.clear();
		m_clipSlotNames.clear();
		m_clipNameToSlot.clear();
		m_clipSlots.reserve(m_animations.size());
		m_clipSlotNames.reserve(m_animations.size());
		for (const auto& pair : m_animations)
		{
			if (!pair.second) continue;
			if (m_clipSlots.size() >= ClipHandle::INVALID) break;
			const uint16_t slot = static_cast<uint16_t>(m_clipSlots.size());
			m_clipSlots.push_back(pair.second.get());
			m_clipSlotNames.push_back(pair.first);
			m_clipNameToSlot[pair.first] = slot;
		}
		++m_animSetVersion;
	}

	void SkinnedModelComponent::ChangeAnimation(const std::string& name)
	{
		DX::AnimationSDKMESH* anim = FindAnimationWithPrefix(name);
		if (anim != nullptr)
		{
			m_currentAnimation = anim;
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			m_inertializer.Reset();
			ResetRootMotionTracking();
			if (m_enableRootMotion && m_currentAnimation)
			{
				int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetRootTranslationAtKey(rootIdx, 0);
				}
			}
			m_skinningDirty = true;
		}
	}

	void SkinnedModelComponent::CrossfadeAnimationInternal(
		DX::AnimationSDKMESH* requestedAnim,
		float duration,
		bool forceRestart
	)
	{
		if (!requestedAnim) return;

		if (m_currentAnimation == nullptr || duration <= 0.0001f)
		{
			m_currentAnimation = requestedAnim;
			m_currentAnimation->SetLooping(!forceRestart);
			if (forceRestart)
			{
				m_currentAnimation->SetAnimTime(0.0f);
			}
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			m_inertializer.Reset();
			ResetRootMotionTracking();
			if (m_enableRootMotion && m_currentAnimation)
			{
				int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetRootTranslationAtKey(rootIdx, 0);
				}
			}
			m_skinningDirty = true;
			return;
		}

		// Avoid interrupting active same-clip playback unless caller requested a restart.
		if (m_currentAnimation == requestedAnim)
		{
			if (!m_isBlending && !forceRestart)
			{
				return;
			}
			if (m_isBlending && m_targetAnimation == requestedAnim && !forceRestart)
			{
				return;
			}
		}
		else if (m_isBlending && m_targetAnimation == requestedAnim && !forceRestart)
		{
			return;
		}

		if (m_useInertialization)
		{
			// Cut directly to target clip and decay pose offset via critically damped springs.
			m_currentAnimation = requestedAnim;
			m_currentAnimation->SetLooping(!forceRestart);
			if (forceRestart)
			{
				m_currentAnimation->SetAnimTime(0.0);
			}
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			// Anchor root-motion tracking at the clip's entry time so the first frame after a transition never drops velocity to zero.
			m_prevAnimTime = std::max(0.0, m_currentAnimation->GetAnimTime());
			m_hasPrevRootTranslation = true;
			m_targetHasPrevRootTranslation = false;
			m_targetPrevAnimTime = 0.0;
			if (m_enableRootMotion && m_currentAnimation)
			{
				int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetRootTranslationAtKey(rootIdx, 0);
				}
			}
			m_inertializer.RequestTransition(duration);
			m_skinningDirty = true;
			return;
		}

		// Classic TRS crossfade fallback when inertialization is disabled in the inspector.
		bool useSnapshot = m_isBlending || (m_currentAnimation == requestedAnim);
		if (m_model && useSnapshot)
		{
			CaptureFinalPoseSnapshot(m_snapshotPose);
		}

		m_isBlending = true;
		m_blendFromSnapshot = useSnapshot;
		m_blendTimer = 0.0f;
		m_blendDuration = duration;
		m_skinningDirty = true;

		m_targetAnimation = requestedAnim;
		m_targetAnimation->SetLooping(!forceRestart);
		if (forceRestart)
		{
			m_targetAnimation->SetAnimTime(0.0f);
		}

		m_targetHasPrevRootTranslation = false;
		m_targetPrevAnimTime = m_targetAnimation->GetAnimTime();
		if (m_enableRootMotion && m_targetAnimation)
		{
			int rootIdx = GetRootBoneIndex();
			if (rootIdx >= 0)
			{
				m_targetInitialRootTranslation = m_targetAnimation->GetRootTranslationAtKey(rootIdx, 0);
			}
		}
	}

	void SkinnedModelComponent::CrossfadeAnimation(const std::string& name, float duration, bool forceRestart)
	{
		DX::AnimationSDKMESH* anim = FindAnimationWithPrefix(name);
		if (anim == nullptr) return;
		CrossfadeAnimationInternal(anim, duration, forceRestart);
	}

	void SkinnedModelComponent::CrossfadeAnimation(ClipHandle handle, float duration, bool forceRestart)
	{
		if (!handle.IsValid() || handle.version != m_animSetVersion) return;
		if (handle.index >= m_clipSlots.size()) return;
		CrossfadeAnimationInternal(m_clipSlots[handle.index], duration, forceRestart);
	}

	void SkinnedModelComponent::ApplyPoseSourceCommand(const PoseSourceCommand& command)
	{
		if (!command.hasCommand || !command.clip.IsValid()) return;
		if (command.clip.version != m_animSetVersion) return;
		if (command.clip.index >= m_clipSlots.size()) return;

		DX::AnimationSDKMESH* requestedAnim = m_clipSlots[command.clip.index];
		if (!requestedAnim) return;

		if (command.seekTime >= 0.0f)
		{
			const bool clipChanged = (m_currentAnimation != requestedAnim);
			m_currentAnimation = requestedAnim;
			m_currentAnimation->SetLooping(!command.forceRestart);
			m_currentAnimation->SetAnimTime(static_cast<double>(command.seekTime));
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
			// Anchor root-motion tracking at the seek timestamp so the first frame after a seek never drops velocity to zero.
			m_prevAnimTime = std::max(0.0, m_currentAnimation->GetAnimTime());
			m_hasPrevRootTranslation = true;
			m_targetHasPrevRootTranslation = false;
			m_targetPrevAnimTime = 0.0;
			if (m_enableRootMotion && m_currentAnimation)
			{
				const int rootIdx = GetRootBoneIndex();
				if (rootIdx >= 0)
				{
					m_initialRootTranslation = m_currentAnimation->GetRootTranslationAtKey(rootIdx, 0);
				}
			}
			if (m_useInertialization && (clipChanged || command.blendDuration > 0.0001f))
			{
				m_inertializer.RequestTransition(command.blendDuration > 0.0f ? command.blendDuration : 0.14f);
			}
			m_skinningDirty = true;
			return;
		}

		CrossfadeAnimationInternal(requestedAnim, command.blendDuration, command.forceRestart);
	}

	ClipHandle SkinnedModelComponent::GetClipHandle(const std::string& name) const
	{
		std::string resolvedName;
		if (FindAnimationWithPrefix(name, &resolvedName) == nullptr) return ClipHandle{};
		const auto it = m_clipNameToSlot.find(resolvedName);
		if (it == m_clipNameToSlot.end()) return ClipHandle{};
		return ClipHandle{ it->second, m_animSetVersion };
	}

	std::string SkinnedModelComponent::GetClipName(ClipHandle handle) const
	{
		if (!handle.IsValid() || handle.version != m_animSetVersion) return {};
		if (handle.index >= m_clipSlotNames.size()) return {};
		return m_clipSlotNames[handle.index];
	}

	ClipHandle SkinnedModelComponent::GetCurrentClipHandle() const
	{
		if (!m_currentAnimation) return ClipHandle{};
		for (size_t i = 0; i < m_clipSlots.size(); ++i)
		{
			if (m_clipSlots[i] == m_currentAnimation)
			{
				return ClipHandle{ static_cast<uint16_t>(i), m_animSetVersion };
			}
		}
		return ClipHandle{};
	}

	float SkinnedModelComponent::GetClipDuration(ClipHandle handle) const
	{
		if (!handle.IsValid() || handle.version != m_animSetVersion) return 0.0f;
		if (handle.index >= m_clipSlots.size()) return 0.0f;
		const DX::AnimationSDKMESH* anim = m_clipSlots[handle.index];
		return anim ? static_cast<float>(anim->GetEndTime()) : 0.0f;
	}

	bool SkinnedModelComponent::SampleClipLocalTRS(
		ClipHandle handle,
		double time,
		bool looping,
		AnimationPose& outPose
	) const
	{
		if (!m_model || m_model->bones.empty()) return false;
		if (!handle.IsValid() || handle.version != m_animSetVersion) return false;
		if (handle.index >= m_clipSlots.size()) return false;
		const DX::AnimationSDKMESH* anim = m_clipSlots[handle.index];
		if (!anim) return false;

		const size_t boneCount = m_model->bones.size();
		if (outPose.BoneCount() != boneCount)
		{
			outPose.Resize(boneCount);
		}
		anim->SampleLocalTRSAtTime(*m_model, time, looping, boneCount, outPose.localBones.data());
		return true;
	}

	bool SkinnedModelComponent::GetClipRootTranslationAtTime(
		ClipHandle handle,
		double time,
		DirectX::SimpleMath::Vector3& outPos
	) const
	{
		if (!m_model || m_model->bones.empty()) return false;
		if (!handle.IsValid() || handle.version != m_animSetVersion) return false;
		if (handle.index >= m_clipSlots.size()) return false;
		const DX::AnimationSDKMESH* anim = m_clipSlots[handle.index];
		if (!anim) return false;

		const int rootIdx = GetRootBoneIndex();
		if (rootIdx < 0) return false;

		outPos = anim->GetRootTranslationAtTime(rootIdx, time);
		return true;
	}

	MaskHandle SkinnedModelComponent::RegisterBoneMask(const std::string& name, const BoneMaskAsset& mask)
	{
		if (name.empty()) return MaskHandle{};
		const auto it = m_maskNameToSlot.find(name);
		if (it != m_maskNameToSlot.end())
		{
			m_boneMasks[it->second] = mask;
			m_boneMasks[it->second].name = name;
			return MaskHandle{ it->second, m_maskVersion };
		}
		if (m_boneMasks.size() >= MaskHandle::INVALID) return MaskHandle{};
		const uint16_t slot = static_cast<uint16_t>(m_boneMasks.size());
		m_boneMasks.push_back(mask);
		m_boneMasks.back().name = name;
		m_maskNameToSlot[name] = slot;
		return MaskHandle{ slot, m_maskVersion };
	}

	MaskHandle SkinnedModelComponent::RegisterSubtreeBoneMask(
		const std::string& name,
		int rootBoneIndex,
		float weight
	)
	{
		if (!m_model || m_model->bones.empty()) return MaskHandle{};
		if (m_cachedParentIndices.size() != m_model->bones.size())
		{
			m_cachedParentIndices.resize(m_model->bones.size(), -1);
			for (size_t i = 0; i < m_model->bones.size(); ++i)
			{
				m_cachedParentIndices[i] = m_model->bones[i].parentIndex;
			}
		}
		BoneMaskAsset mask = BoneMaskAsset::BuildFromSubtreeIndices(
			name,
			m_model->bones.size(),
			m_cachedParentIndices.data(),
			rootBoneIndex,
			weight
		);
		return RegisterBoneMask(name, mask);
	}

	MaskHandle SkinnedModelComponent::GetMaskHandle(const std::string& name) const
	{
		const auto it = m_maskNameToSlot.find(name);
		if (it == m_maskNameToSlot.end()) return MaskHandle{};
		return MaskHandle{ it->second, m_maskVersion };
	}

	const BoneMaskAsset* SkinnedModelComponent::ResolveBoneMask(MaskHandle handle) const
	{
		if (!handle.IsValid() || handle.version != m_maskVersion) return nullptr;
		if (handle.index >= m_boneMasks.size()) return nullptr;
		return &m_boneMasks[handle.index];
	}

	void SkinnedModelComponent::SetUseInertialization(bool enable)
	{
		if (m_useInertialization == enable) return;
		m_useInertialization = enable;
		m_inertializer.Reset();
		if (enable && m_isBlending && m_targetAnimation != nullptr)
		{
			m_currentAnimation = m_targetAnimation;
			m_targetAnimation = nullptr;
			m_isBlending = false;
			m_blendFromSnapshot = false;
		}
		m_skinningDirty = true;
	}

	float SkinnedModelComponent::GetAnimationDuration(const std::string& name) const
	{
		if (const DX::AnimationSDKMESH* anim = FindAnimationWithPrefix(name))
		{
			return static_cast<float>(anim->GetEndTime());
		}
		return 0.0f;
	}

	void SkinnedModelComponent::BuildSubtreeMaskAsset(
		HumanoidBone splitBone,
		const std::string& maskAssetName,
		BoneMaskAsset& outMask
	) const
	{
		if (!m_model || m_model->bones.empty())
		{
			outMask.name = maskAssetName;
			outMask.boneWeights.clear();
			return;
		}

		const std::wstring& rootName = m_skeletonProfile.GetBone(splitBone);
		int splitIdx = -1;
		for (size_t i = 0; i < m_model->bones.size(); ++i)
		{
			if (_wcsicmp(m_model->bones[i].name.c_str(), rootName.c_str()) == 0)
			{
				splitIdx = static_cast<int>(i);
				break;
			}
		}

		// Ensure parent cache exists without mutating logical state in const callers
		std::vector<int> localParents;
		const int* parentPtr = nullptr;
		if (m_cachedParentIndices.size() == m_model->bones.size())
		{
			parentPtr = m_cachedParentIndices.data();
		}
		else
		{
			localParents.resize(m_model->bones.size(), -1);
			for (size_t i = 0; i < m_model->bones.size(); ++i)
			{
				localParents[i] = m_model->bones[i].parentIndex;
			}
			parentPtr = localParents.data();
		}

		outMask = BoneMaskAsset::BuildFromSubtreeIndices(
			maskAssetName,
			m_model->bones.size(),
			parentPtr,
			splitIdx,
			1.0f
		);
	}

	void SkinnedModelComponent::RebuildOverlayMask(HumanoidBone splitBone)
	{
		m_overlaySplitBone = splitBone;
		m_overlayMaskDirty = false;
		if (m_model && !m_model->bones.empty() && m_cachedParentIndices.size() != m_model->bones.size())
		{
			m_cachedParentIndices.resize(m_model->bones.size(), -1);
			for (size_t i = 0; i < m_model->bones.size(); ++i)
			{
				m_cachedParentIndices[i] = m_model->bones[i].parentIndex;
			}
		}
		BuildSubtreeMaskAsset(splitBone, "OverlayMask", m_overlayMaskAsset);
	}

	void SkinnedModelComponent::SetOverlayAnimation(
		const std::string& name,
		float blendDuration,
		bool looping,
		HumanoidBone splitBone,
		bool forceRestart)
	{
		DX::AnimationSDKMESH* requested = FindAnimationWithPrefix(name);
		if (requested == nullptr)
		{
			ClearOverlayAnimation(blendDuration);
			return;
		}
		if (m_overlayActive && m_overlayAnimation == requested && m_overlaySplitBone == splitBone && !forceRestart)
		{
			requested->SetLooping(looping);
			return;
		}

		if (splitBone != m_overlaySplitBone || m_overlayMaskDirty || (m_model && m_overlayMaskAsset.boneWeights.size() != m_model->bones.size()))
		{
			RebuildOverlayMask(splitBone);
		}

		if (m_model && blendDuration > 0.0001f)
		{
			CaptureFinalPoseSnapshot(m_overlaySnapshotPose);
		}

		m_overlayAnimation = requested;
		m_overlayAnimationName = name;
		m_overlayActive = true;
		m_overlayWeight = 1.0f;
		requested->SetLooping(looping);
		if (forceRestart || !looping)
		{
			requested->SetAnimTime(0.0);
		}

		if (blendDuration > 0.0001f)
		{
			m_overlayHasBlend = true;
			m_overlayBlendTimer = 0.0f;
			m_overlayBlendDuration = blendDuration;
		}
		else
		{
			m_overlayHasBlend = false;
		}
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::ClearOverlayAnimation(float blendDuration)
	{
		if (!m_overlayActive && m_overlayWeight <= 0.001f)
		{
			m_overlayAnimation = nullptr;
			m_overlayAnimationName.clear();
			m_overlayHasBlend = false;
			return;
		}

		if (blendDuration <= 0.0001f || !m_model)
		{
			m_overlayActive = false;
			m_overlayHasBlend = false;
			m_overlayWeight = 0.0f;
			m_overlayAnimation = nullptr;
			m_overlayAnimationName.clear();
			m_skinningDirty = true;
			return;
		}

		if (m_overlayActive)
		{
			CaptureFinalPoseSnapshot(m_overlaySnapshotPose);
			m_overlayActive = false;
			m_overlayHasBlend = true;
			m_overlayBlendTimer = 0.0f;
			m_overlayBlendDuration = blendDuration;
			m_overlayWeight = 1.0f;
		}
		else
		{
			m_overlayBlendDuration = blendDuration;
		}
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::SetAdditiveAnimation(
		const std::string& name,
		float weight,
		bool looping,
		const std::string& maskName,
		bool rotationOnlyChildren
	)
	{
		if (weight <= 0.0001f)
		{
			ClearAdditiveAnimation();
			return;
		}

		DX::AnimationSDKMESH* requested = FindAnimationWithPrefix(name);
		if (requested == nullptr)
		{
			ClearAdditiveAnimation();
			return;
		}

		DX::AnimationSDKMESH* prev = m_additiveAnimation;
		m_additiveAnimation = requested;
		m_additiveAnimationName = name;
		m_additiveWeight = std::clamp(weight, 0.0f, 1.0f);
		m_additiveMaskHandle = maskName.empty() ? MaskHandle{} : GetMaskHandle(maskName);
		m_additiveRotationOnlyChildren = rotationOnlyChildren;
		m_additiveAnimation->SetLooping(looping);
		if (prev != m_additiveAnimation && !looping)
		{
			m_additiveAnimation->SetAnimTime(0.0);
		}
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::ClearAdditiveAnimation()
	{
		if (m_additiveAnimation == nullptr && m_additiveWeight <= 0.0001f) return;
		m_additiveAnimation = nullptr;
		m_additiveAnimationName.clear();
		m_additiveMaskHandle = MaskHandle{};
		m_additiveWeight = 0.0f;
		m_skinningDirty = true;
	}

	DX::AnimationSDKMESH* SkinnedModelComponent::FindAnimationWithPrefix(
		const std::string& name,
		std::string* outResolvedName
	) const
	{
		if (name.empty()) return nullptr;
		// Check prefix variant first so weapon/mode prefixes override shared clip names cleanly.
		if (!m_animPrefix.empty())
		{
			const std::string prefixed = m_animPrefix + name;
			auto pIt = m_animations.find(prefixed);
			if (pIt != m_animations.end() && pIt->second)
			{
				if (outResolvedName) *outResolvedName = prefixed;
				return pIt->second.get();
			}
		}
		auto it = m_animations.find(name);
		if (it != m_animations.end() && it->second)
		{
			if (outResolvedName) *outResolvedName = name;
			return it->second.get();
		}
		return nullptr;
	}

	void SkinnedModelComponent::SetAnimPrefix(const std::string& prefix)
	{
		if (m_animPrefix == prefix) return;
		m_animPrefix = prefix;
		for (auto& layer : m_poseLayers)
		{
			layer.clip = FindAnimationWithPrefix(layer.clipName);
		}
	}

	void SkinnedModelComponent::SetPoseLayer(
		const std::string& layerName,
		const std::string& clipName,
		float targetWeight,
		float blendDuration,
		bool looping,
		HumanoidBone splitBone,
		int priority,
		bool isAdditive,
		bool forceRestart,
		const std::string& maskName,
		bool rotationOnlyChildren
	)
	{
		if (layerName.empty()) return;
		DX::AnimationSDKMESH* resolvedClip = FindAnimationWithPrefix(clipName);
		if (resolvedClip == nullptr || targetWeight <= 0.0001f)
		{
			ClearPoseLayer(layerName, blendDuration);
			return;
		}

		const float safeWeight = std::clamp(targetWeight, 0.0f, 1.0f);
		const float blendSpeed = (blendDuration > 0.0001f) ? (1.0f / blendDuration) : 1000.0f;

		for (auto& existing : m_poseLayers)
		{
			if (existing.layerName == layerName)
			{
				const bool clipChanged = (existing.clip != resolvedClip);
				const bool maskChanged = (existing.splitBone != splitBone) || (existing.maskName != maskName);
				existing.clipName = clipName;
				existing.clip = resolvedClip;
				existing.looping = looping;
				existing.isAdditive = isAdditive;
				existing.rotationOnlyChildren = rotationOnlyChildren;
				existing.targetWeight = safeWeight;
				existing.blendSpeed = blendSpeed;
				if (blendDuration <= 0.0001f)
				{
					existing.currentWeight = safeWeight;
				}
				if (maskChanged)
				{
					existing.splitBone = splitBone;
					existing.maskName = maskName;
					existing.maskDirty = true;
				}
				if (clipChanged || forceRestart)
				{
					existing.playbackTime = 0.0;
				}
				if (existing.priority != priority)
				{
					existing.priority = priority;
					std::sort(m_poseLayers.begin(), m_poseLayers.end(), [](const PoseLayer& a, const PoseLayer& b)
					{
						return a.priority < b.priority;
					});
				}
				m_skinningDirty = true;
				return;
			}
		}

		PoseLayer added;
		added.layerName = layerName;
		added.clipName = clipName;
		added.clip = resolvedClip;
		added.splitBone = splitBone;
		added.maskName = maskName;
		added.maskDirty = true;
		added.looping = looping;
		added.isAdditive = isAdditive;
		added.rotationOnlyChildren = rotationOnlyChildren;
		added.priority = priority;
		added.targetWeight = safeWeight;
		added.blendSpeed = blendSpeed;
		added.currentWeight = (blendDuration <= 0.0001f) ? safeWeight : 0.0f;
		added.playbackTime = 0.0;
		m_poseLayers.push_back(std::move(added));
		std::sort(m_poseLayers.begin(), m_poseLayers.end(), [](const PoseLayer& a, const PoseLayer& b)
		{
			return a.priority < b.priority;
		});
		m_skinningDirty = true;
	}

	void SkinnedModelComponent::ClearPoseLayer(const std::string& layerName, float blendDuration)
	{
		for (size_t i = 0; i < m_poseLayers.size(); ++i)
		{
			if (m_poseLayers[i].layerName == layerName)
			{
				if (blendDuration <= 0.0001f)
				{
					m_poseLayers.erase(m_poseLayers.begin() + static_cast<ptrdiff_t>(i));
				}
				else
				{
					m_poseLayers[i].targetWeight = 0.0f;
					m_poseLayers[i].blendSpeed = 1.0f / blendDuration;
				}
				m_skinningDirty = true;
				return;
			}
		}
	}

	void SkinnedModelComponent::SetPoseLayerWeight(const std::string& layerName, float targetWeight, float blendDuration)
	{
		for (size_t i = 0; i < m_poseLayers.size(); ++i)
		{
			if (m_poseLayers[i].layerName == layerName)
			{
				const float clamped = std::clamp(targetWeight, 0.0f, 1.0f);
				m_poseLayers[i].targetWeight = clamped;
				m_poseLayers[i].blendSpeed = (blendDuration > 0.0001f) ? (1.0f / blendDuration) : 1000.0f;
				if (blendDuration <= 0.0001f)
				{
					m_poseLayers[i].currentWeight = clamped;
					if (clamped <= 0.0001f)
					{
						m_poseLayers.erase(m_poseLayers.begin() + static_cast<ptrdiff_t>(i));
					}
				}
				m_skinningDirty = true;
				return;
			}
		}
	}

	void SkinnedModelComponent::SetPoseLayerBoneOffsets(const std::string& layerName, const std::vector<BoneRotationOffset>& offsets)
	{
		for (auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (layer.boneOffsets != offsets)
				{
					layer.boneOffsets = offsets;
					m_skinningDirty = true;
				}
				return;
			}
		}
	}

	bool SkinnedModelComponent::HasActivePoseLayer(const std::string& layerName) const
	{
		for (const auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				return layer.targetWeight > 0.0001f || layer.currentWeight > 0.0001f;
			}
		}
		return false;
	}

	float SkinnedModelComponent::GetPoseLayerNormalizedTime(const std::string& layerName) const
	{
		for (const auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (!layer.clip) return 1.0f;
				const double endTime = layer.clip->GetEndTime();
				if (endTime <= 0.0001) return 1.0f;
				return std::clamp(static_cast<float>(layer.playbackTime / endTime), 0.0f, 1.0f);
			}
		}
		return 1.0f;
	}

	bool SkinnedModelComponent::IsPoseLayerFinished(const std::string& layerName) const
	{
		for (const auto& layer : m_poseLayers)
		{
			if (layer.layerName == layerName)
			{
				if (!layer.clip) return true;
				if (layer.looping) return false;
				return layer.playbackTime >= (layer.clip->GetEndTime() - 0.001);
			}
		}
		return true;
	}

	bool SkinnedModelComponent::IsCurrentClipRootMotionDriven() const
	{
		return m_enableRootMotion &&
			(m_isLockingRootXZ || (m_currentAnimation != nullptr && ShouldLockAndExtractRootMotion(m_currentAnimation)));
	}

	bool SkinnedModelComponent::HasAnimation(const std::string& name) const
	{
		return FindAnimationWithPrefix(name) != nullptr;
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
			bool useInertial = m_useInertialization;
			if (ImGui::Checkbox("Use Inertialization Blending", &useInertial))
			{
				SetUseInertialization(useInertial);
			}

			ImGui::Separator();
			ImGui::Text("Root Motion Settings:");
			ImGui::Checkbox("Enable Root Motion", &m_enableRootMotion);
			ImGui::Checkbox("Extract Vertical (Y) Motion", &m_rootMotionExtractY);
			ImGui::DragFloat("Min Root Motion Speed", &m_rootMotionMinSpeed, 0.05f, 0.0f, 10.0f, "%.2f u/s");

			char rootBoneBuf[128] = { 0 };
			std::string narrowRootBone = StringUtils::ToString(m_rootBoneName);
			strncpy_s(rootBoneBuf, narrowRootBone.c_str(), sizeof(rootBoneBuf) - 1);
			if (ImGui::InputText("Root Bone Name", rootBoneBuf, sizeof(rootBoneBuf)))
			{
				m_rootBoneName = StringUtils::ToWString(rootBoneBuf);
			}

			int rootIndex = GetRootBoneIndex();
			std::string detectedName = GetBoneName(rootIndex);
			ImGui::Text("Detected Root Bone: [%d] %s", rootIndex, detectedName.c_str());
			ImGui::Text("Root Motion Delta: (%.3f, %.3f, %.3f)", m_rootMotionDelta.x, m_rootMotionDelta.y, m_rootMotionDelta.z);
			ImGui::Text("Root XZ Lock: %s", m_isLockingRootXZ ? "Active (Translating)" : "Unlocked (Stationary)");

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
				else
				{
					if (ImGui::Button("Toggle Root Motion (Key: M)"))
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

			ImGui::Separator();
			ImGui::Text("Shared AnimSet & Proportion Retargeting:");
			if (ImGui::InputText("Base AnimSet Path", &m_baseAnimSetPath))
			{
				ReloadAllAnimations();
			}
			ImGui::SameLine();
			if (ImGui::Button("Browse##AnimSet"))
			{
				std::wstring file = HEIN::EditorUtils::OpenFileDialog(L"AnimSet JSON\0*.json\0All Files\0*.*\0", windowHandle);
				if (!file.empty())
				{
					SetBaseAnimSetPath(StringUtils::ToString(HEIN::EditorUtils::MakeRelativePath(file)));
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Reload##AnimSet"))
			{
				ReloadAllAnimations();
			}

			int retargetModeInt = static_cast<int>(m_translationRetargetMode);
			const char* retargetModeLabels[] = { "Animation (Raw)", "SkeletonScaledRoot (Proportion-Safe)" };
			if (ImGui::Combo("Translation Retarget", &retargetModeInt, retargetModeLabels, 2))
			{
				SetTranslationRetargetMode(static_cast<DX::TranslationRetargetMode>(retargetModeInt));
			}

			ImGui::Separator();
			ImGui::Text("Loaded Animations:");

			std::string animToRemove = "";
			for (auto& pair : m_animations)
			{
				const bool isOverride = m_animationPaths.find(pair.first) != m_animationPaths.end();
				const bool isBase = m_baseAnimationPaths.find(pair.first) != m_baseAnimationPaths.end();
				const char* originTag = isOverride ? "[Override]" : (isBase ? "[Base]" : "[Direct]");

				ImGui::PushID(pair.first.c_str());
				if (ImGui::Button("Play"))
				{
					CrossfadeAnimation(pair.first, 0.2f, true);
				}
				ImGui::SameLine();
				ImGui::Text("%s %s", pair.first.c_str(), originTag);
				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.2f, 0.2f, 0.8f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.9f, 0.3f, 0.3f, 1.0f));
				if (ImGui::Button(isOverride && isBase ? "Revert" : "Remove"))
				{
					animToRemove = pair.first;
				}
				ImGui::PopStyleColor(2);
				ImGui::PopID();
			}

			if (!animToRemove.empty())
			{
				RemoveAnimation(animToRemove);
			}

			ImGui::Separator();
			ImGui::Text("Load New Animation:");
			
			static std::string newAnimName = "";
			ImGui::InputText("Anim Name", &newAnimName);
			
			if (ImGui::Button("Browse Animation..."))
			{
				std::wstring file = HEIN::EditorUtils::OpenFileDialog(L"Animation Files\0*.sdkmesh_anim\0All Files\0*.*\0", windowHandle);
				if (!file.empty())
				{
					std::string name = newAnimName;
					if (name.empty()) name = "Anim" + std::to_string(m_animations.size());
					LoadAnimation(name, HEIN::EditorUtils::MakeRelativePath(file).c_str());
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
				ReloadAllAnimations();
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
    data["EnableRootMotion"] = m_enableRootMotion;
    data["RootMotionExtractY"] = m_rootMotionExtractY;
    data["RootMotionMinSpeed"] = m_rootMotionMinSpeed;
    data["RootBoneName"] = StringUtils::ToString(m_rootBoneName);
    data["IsVisible"] = m_isVisible;
    data["UseInertialization"] = m_useInertialization;
    data["BaseAnimSetPath"] = m_baseAnimSetPath;
    data["AnimPrefix"] = m_animPrefix;
    data["TranslationRetargetMode"] = static_cast<int>(m_translationRetargetMode);

    nlohmann::json animsArray = nlohmann::json::array();
    for (const auto& pair : m_animationPaths)
    {
        // Only write overrides that are absent from or differ from the loaded base AnimSet
        auto baseIt = m_baseAnimationPaths.find(pair.first);
        if (baseIt != m_baseAnimationPaths.end() && baseIt->second == pair.second)
        {
            continue;
        }
        nlohmann::json animData;
        animData["Name"] = pair.first;
        animData["Path"] = StringUtils::ToString(pair.second);
        animsArray.push_back(animData);
    }
    data["Animations"] = animsArray;

    return data;
}

void SkinnedModelComponent::Deserialize(const nlohmann::json& data)
{
    IComponent::Deserialize(data);
    m_baseAnimSetPath.clear();
    m_baseAnimationPaths.clear();
    m_animationPaths.clear();
    m_translationRetargetMode = DX::TranslationRetargetMode::Animation;

    if (data.contains("EnableRootMotion")) m_enableRootMotion = data["EnableRootMotion"];
    if (data.contains("RootMotionExtractY")) m_rootMotionExtractY = data["RootMotionExtractY"];
    m_rootMotionMinSpeed = std::max(0.0f, data.value("RootMotionMinSpeed", 0.5f));
    if (data.contains("RootBoneName"))
    {
        m_rootBoneName = StringUtils::ToWString(data["RootBoneName"].get<std::string>());
    }
    if (data.contains("IsVisible")) m_isVisible = data["IsVisible"];
    m_useInertialization = data.value("UseInertialization", true);
    if (data.contains("ModelPath"))
    {
        m_modelPath = StringUtils::ToWString(data["ModelPath"].get<std::string>());
    }
    if (data.contains("TextureDir"))
    {
        m_textureDir = StringUtils::ToWString(data["TextureDir"].get<std::string>());
    }
    if (data.contains("BaseAnimSetPath"))
    {
        m_baseAnimSetPath = data["BaseAnimSetPath"].get<std::string>();
    }
    m_animPrefix = data.value("AnimPrefix", std::string(""));
    if (data.contains("TranslationRetargetMode"))
    {
        const int modeInt = data["TranslationRetargetMode"].get<int>();
        m_translationRetargetMode = (modeInt == static_cast<int>(DX::TranslationRetargetMode::SkeletonScaledRoot))
            ? DX::TranslationRetargetMode::SkeletonScaledRoot
            : DX::TranslationRetargetMode::Animation;
    }
    else if (!m_baseAnimSetPath.empty())
    {
        m_translationRetargetMode = DX::TranslationRetargetMode::SkeletonScaledRoot;
    }
    m_overlayMaskDirty = true;
    if (data.contains("Animations"))
    {
        for (const auto& animData : data["Animations"])
        {
            std::string name = animData["Name"];
            m_animationPaths[name] = StringUtils::ToWString(animData["Path"].get<std::string>());
        }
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
        ReloadAllAnimations();
    }
}

void SkinnedModelComponent::OverrideBones(const DirectX::SimpleMath::Matrix* localBones)
{
	if (!m_model || !localBones) return;

	const size_t boneCount = m_model->bones.size();
	if (boneCount == 0) return;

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
} // namespace HEIN
