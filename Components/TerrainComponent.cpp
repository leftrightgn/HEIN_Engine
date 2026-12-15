#include "pch.h"
#include "TerrainComponent.h"
#include "FogComponent.h"
#include "LightComponent.h"
#include "StaticModelComponent.h"
#include "TransformComponent.h"
#include "Camera/CameraController.h"
#include "System/ShadowSystem.h"
#include "System/PostProcessSystem.h"
#include "DebugingTools/DebugUIManager.h"
#include "DebugingTools/EditorUtils.h"
#include "Effect/ReadData.h"
#include "Assets/AssetRegistry.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui_stdlib.h"
#endif
#include <cstdio>
#include <d3dcompiler.h>


namespace HEIN
{
static FILE* OpenFileWithFallback(const wchar_t* filename, const wchar_t* mode, std::wstring* outResolvedPath = nullptr)
{
	if (!filename || filename[0] == L'\0') return nullptr;

	std::vector<std::wstring> candidates = {
		AssetRegistry::ResolvePathW(filename),
		filename
	};

	std::wstring fnStr = filename;
	size_t dotPos = fnStr.find_last_of(L'.');
	if (dotPos != std::wstring::npos)
	{
		std::wstring base = fnStr.substr(0, dotPos);
		std::wstring ext = fnStr.substr(dotPos);
		if (_wcsicmp(ext.c_str(), L".bmp") == 0)
		{
			candidates.push_back(AssetRegistry::ResolvePathW(base + L".r16"));
			if (base.find(L"_with_road") == std::wstring::npos)
			{
				candidates.push_back(AssetRegistry::ResolvePathW(base + L"_with_road.bmp"));
			}
		}
	}

	for (const auto& candidate : candidates)
	{
		FILE* fp = nullptr;
		if (_wfopen_s(&fp, candidate.c_str(), mode) == 0 && fp != nullptr)
		{
			if (outResolvedPath) *outResolvedPath = candidate;
			return fp;
		}
	}
	return nullptr;
}

HEIN::TerrainComponent::TerrainComponent(Actor* owner)
	: IComponent(owner)
	, m_terrainWidth(0)
	, m_terrainHeight(0)
	, m_heightScale(DEFAULT_HEIGHT_SCALE)
	, m_vertexCount(0)
{
}

bool HEIN::TerrainComponent::Initialize(
	GameContext& gameContext,
	const wchar_t* heightMapFilename, 
	const wchar_t* textureFilename,
	const wchar_t* texture2Filename,
	const wchar_t* alphaMapFilename,
	const wchar_t* colorMapFilename,
	const wchar_t* normalMapFilename,
	float heightScale,
	float textureTiling
)
{
	m_heightMapFilename = heightMapFilename ? heightMapFilename : L"";
	m_textureFilename = textureFilename ? textureFilename : L"";
	m_texture2Filename = texture2Filename ? texture2Filename : L"";
	m_alphaMapFilename = alphaMapFilename ? alphaMapFilename : L"";
	m_colorMapFilename = colorMapFilename ? colorMapFilename : L"";
	m_normalMapFilename = normalMapFilename ? normalMapFilename : L"";
	m_heightScale = heightScale;
	m_texutreTiling = textureTiling;

	ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();

	if (m_heightMapFilename.empty())
	{
		return false;
	}
	// Resolve and detect file extension (.bmp vs .r16 / .raw)
	std::wstring resolvedHeightMapPath = m_heightMapFilename;
	FILE* testFp = OpenFileWithFallback(m_heightMapFilename.c_str(), L"rb", &resolvedHeightMapPath);
	if (testFp)
	{
		fclose(testFp);
	}

	std::wstring ext = resolvedHeightMapPath;
	size_t exPos = ext.find_last_of(L".");
	bool isRaw = false;

	if (exPos != std::wstring::npos)
	{
		std::wstring extension = ext.substr(exPos + 1);
		std::transform(extension.begin(), extension.end(), extension.begin(), towlower);
		if (extension == L"r16" || extension == L"raw") isRaw = true;
	}
	bool success = false;
	if (isRaw) success = LoadRawHeightMap(resolvedHeightMapPath.c_str());
	else success = LoadHeightMap(resolvedHeightMapPath.c_str());

	if (!success)
	{
		OutputDebugStringA("FailedToLoadHeightMapFile");
		return false;
	}

	m_vertexCount = m_terrainWidth * m_terrainHeight;

	if (!m_colorMapFilename.empty())
	{
		LoadColorMap(m_colorMapFilename.c_str());
	}

	CalculateNormals();

	// Build the vertices/ indices and create the GPU Buffer
	if (!InitializeBuffer(device))
	{
		OutputDebugStringA("FailedToCreateBuffer!");
		return false;
	}

	// All terrain textures go through the shared texture cache (handles AssetRegistry resolution
	// and lets multiple terrains share the same SRV instead of loading the file twice).
	m_texture.Reset();
	if (!m_textureFilename.empty())
	{
		HEIN::TryLoadCachedTextureFile(device, m_textureFilename, m_texture.ReleaseAndGetAddressOf());
	}
	m_texture2.Reset();
	if (!m_texture2Filename.empty())
	{
		HEIN::TryLoadCachedTextureFile(device, m_texture2Filename, m_texture2.ReleaseAndGetAddressOf());
	}

	m_alphaTexture.Reset();
	if (!m_alphaMapFilename.empty())
	{
		HEIN::TryLoadCachedTextureFile(device, m_alphaMapFilename, m_alphaTexture.ReleaseAndGetAddressOf());
	}
	m_normalTexture.Reset();
	if (!m_normalMapFilename.empty())
	{
		HEIN::TryLoadCachedTextureFile(device, m_normalMapFilename, m_normalTexture.ReleaseAndGetAddressOf());
	}

	// Load precompiled CSO shaders if available, falling back to dynamic compilation
	std::vector<uint8_t> vsData;
	std::vector<uint8_t> psData;
	bool loadedCso = false;
	try
	{
		vsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"Terrain_VS.cso").c_str());
		psData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"Terrain_PS.cso").c_str());
		loadedCso = true;
	}
	catch (...)
	{
		loadedCso = false;
	}

	Microsoft::WRL::ComPtr<ID3DBlob> vertexShaderBlob;
	Microsoft::WRL::ComPtr<ID3DBlob> pixelShaderBlob;
	Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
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
		// Compile Vertex Shader
		HRESULT hr = D3DCompileFromFile(
			L"../External/Engine/Shaders/Terrain_VS.hlsl",
			nullptr,
			D3D_COMPILE_STANDARD_FILE_INCLUDE,
			"main",
			"vs_5_0",
			D3DCOMPILE_ENABLE_STRICTNESS,
			0,
			&vertexShaderBlob,
			&errorBlob
		);
		if (FAILED(hr))
		{
			hr = D3DCompileFromFile(
				L"External/Engine/Shaders/Terrain_VS.hlsl",
				nullptr,
				D3D_COMPILE_STANDARD_FILE_INCLUDE,
				"main",
				"vs_5_0",
				D3DCOMPILE_ENABLE_STRICTNESS,
				0,
				&vertexShaderBlob,
				&errorBlob
			);
		}
		if (FAILED(hr))
		{
			if (errorBlob) OutputDebugStringA((char*)errorBlob->GetBufferPointer());
			return false;
		}

		// Compile Pixel Shader
		hr = D3DCompileFromFile(
			L"../External/Engine/Shaders/Terrain_PS.hlsl",
			nullptr,
			D3D_COMPILE_STANDARD_FILE_INCLUDE,
			"main",
			"ps_5_0",
			D3DCOMPILE_ENABLE_STRICTNESS,
			0,
			&pixelShaderBlob,
			&errorBlob
		);
		if (FAILED(hr))
		{
			hr = D3DCompileFromFile(
				L"External/Engine/Shaders/Terrain_PS.hlsl",
				nullptr,
				D3D_COMPILE_STANDARD_FILE_INCLUDE,
				"main",
				"ps_5_0",
				D3DCOMPILE_ENABLE_STRICTNESS,
				0,
				&pixelShaderBlob,
				&errorBlob
			);
		}
		if (FAILED(hr))
		{
			if (errorBlob) OutputDebugStringA((char*)errorBlob->GetBufferPointer());
			return false;
		}

		vsBytecode = vertexShaderBlob->GetBufferPointer();
		vsBytecodeSize = vertexShaderBlob->GetBufferSize();
		psBytecode = pixelShaderBlob->GetBufferPointer();
		psBytecodeSize = pixelShaderBlob->GetBufferSize();
	}

	device->CreateVertexShader(
		vsBytecode,
		vsBytecodeSize,
		nullptr,
		m_vertexShader.ReleaseAndGetAddressOf()
	);
	device->CreatePixelShader(
		psBytecode,
		psBytecodeSize,
		nullptr,
		m_pixelShader.ReleaseAndGetAddressOf()
	);

	// Create custom input layout matching TerrainVertexType
	D3D11_INPUT_ELEMENT_DESC polygonLayout[] =
	{
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,                            D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TANGENT",  0, DXGI_FORMAT_R32G32B32_FLOAT,    0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "BINORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 }
	};
	UINT numElements = sizeof(polygonLayout) / sizeof(polygonLayout[0]);

	DX::ThrowIfFailed(
		device->CreateInputLayout(
			polygonLayout,
			numElements,
			vsBytecode,
			vsBytecodeSize,
			m_inputLayout.ReleaseAndGetAddressOf()
		)
	);

	// Create Constant Buffer
	D3D11_BUFFER_DESC matrixBufferDesc = {};
	matrixBufferDesc.Usage = D3D11_USAGE_DYNAMIC;
	matrixBufferDesc.ByteWidth = sizeof(MatrixBufferType);
	matrixBufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	matrixBufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	device->CreateBuffer(&matrixBufferDesc, nullptr, m_matrixBuffer.ReleaseAndGetAddressOf());

	D3D11_BUFFER_DESC lightBufferDesc = {};
	lightBufferDesc.Usage = D3D11_USAGE_DYNAMIC;
	lightBufferDesc.ByteWidth = sizeof(LightBufferType);
	lightBufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	lightBufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	device->CreateBuffer(&lightBufferDesc, nullptr, m_lightBuffer.ReleaseAndGetAddressOf());

	// Creat Sampler State
	D3D11_SAMPLER_DESC samplerDesc = {};
	samplerDesc.Filter = D3D11_FILTER_ANISOTROPIC;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
	samplerDesc.MaxAnisotropy = DEFAULT_MAX_ANISOTROPY;
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
	samplerDesc.MinLOD = DEFAULT_MIN_LOD;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	device->CreateSamplerState(&samplerDesc, m_sampleState.ReleaseAndGetAddressOf());

	m_needsReload = false;
	return true;
}

void HEIN::TerrainComponent::Draw(
	GameContext& gameContext, 
	const DirectX::SimpleMath::Matrix& world,
	const DirectX::SimpleMath::Matrix& view, 
	const DirectX::SimpleMath::Matrix& proj
)
{
	if (m_needsReload)
	{
		Initialize(
			gameContext,
			m_heightMapFilename.c_str(),
			m_textureFilename.c_str(),
			m_texture2Filename.c_str(),
			m_alphaMapFilename.c_str(),
			m_colorMapFilename.c_str(),
			m_normalMapFilename.c_str(),
			m_heightScale,
			m_texutreTiling
		);
		m_needsReload = false;
	}

	if (!m_isVisible || m_cells.empty()) return;

	ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();

	// Apply the world Transform from TransformComponent
	DirectX::SimpleMath::Matrix finalworld = world;

	TransformComponent* transform = m_owner->GetComponent<HEIN::TransformComponent>();
	if (transform)
	{
		finalworld = transform->GetWorldMatrix();
	}
	const bool useDepthEqual = (gameContext.postProcessSystem != nullptr && !gameContext.isSceneViewPass);
	ID3D11DepthStencilState* terrainDSS = useDepthEqual
		? gameContext.postProcessSystem->GetDepthEqualReadOnlyDSS()
		: gameContext.commonStates.DepthDefault();
	context->OMSetDepthStencilState(terrainDSS, 0);
	// If the wireFrame mode is enabled , switch to rasterizer state 
	if (m_isWireFrame) context->RSSetState(gameContext.commonStates.Wireframe());
	else context->RSSetState(gameContext.commonStates.CullCounterClockwise());

	// Set primitive topology and input layout
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->IASetInputLayout(m_inputLayout.Get());

	// Update Matrix Constant Buffer
	D3D11_MAPPED_SUBRESOURCE mappedResource;
	if (SUCCEEDED(context->Map(m_matrixBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResource)))
	{
		MatrixBufferType* dataPtr = (MatrixBufferType*)mappedResource.pData;
		// HLSL requires matrices to be transposed 
		dataPtr->world = finalworld.Transpose();
		dataPtr->view = view.Transpose();
		dataPtr->projection = proj.Transpose();
		dataPtr->lightViewProj = gameContext.shadowSystem->GetLightViewProj().Transpose();
		context->Unmap(m_matrixBuffer.Get(), 0);
	}
	context->VSSetConstantBuffers(0, 1, m_matrixBuffer.GetAddressOf());

	if (SUCCEEDED(context->Map(m_lightBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResource)))
	{
		LightBufferType* dataPtr = (LightBufferType*)mappedResource.pData;

		const HEIN::CachedLightingEnvironment* cachedEnv = gameContext.actorManager ? &gameContext.actorManager->GetCachedLighting() : nullptr;
		HEIN::LightComponent* activeLight = cachedEnv ? cachedEnv->directionalLight : nullptr;

		if (cachedEnv)
		{
			dataPtr->pointLightCount = cachedEnv->pointLightCount;
			for (int i = 0; i < 8; ++i)
			{
				dataPtr->pointLights[i].Position = cachedEnv->pointLights[i].Position;
				dataPtr->pointLights[i].Range = cachedEnv->pointLights[i].Range;
				dataPtr->pointLights[i].ColorAndIntensity = cachedEnv->pointLights[i].ColorAndIntensity;
			}
			dataPtr->SH_Ar = cachedEnv->SH_Ar;
			dataPtr->SH_Ag = cachedEnv->SH_Ag;
			dataPtr->SH_Ab = cachedEnv->SH_Ab;
			dataPtr->indirectParams = cachedEnv->indirectParams;
		}
		else
		{
			dataPtr->pointLightCount = 0;
			memset(dataPtr->pointLights, 0, sizeof(dataPtr->pointLights));
			dataPtr->SH_Ar = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
			dataPtr->SH_Ag = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
			dataPtr->SH_Ab = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
			dataPtr->indirectParams = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 0.2f, 0.0f);
		}

		DirectX::SimpleMath::Vector3 safeLightDir(0.0f, -1.0f, 0.0f);
		DirectX::SimpleMath::Vector4 safeDiffuseColor(0.0f, 0.0f, 0.0f, 1.0f);
		DirectX::SimpleMath::Vector4 groundAmbient(0.0f, 0.0f, 0.0f, 1.0f);
		DirectX::SimpleMath::Vector4 skyAmbient(0.0f, 0.0f, 0.0f, 1.0f);

		if (activeLight)
		{
			auto* trans = activeLight->GetOwner()->GetComponent<HEIN::TransformComponent>();
			safeLightDir = trans ? trans->GetForward() : DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f);
			DirectX::SimpleMath::Vector4 c = activeLight->GetColor();
			safeDiffuseColor = DirectX::SimpleMath::Vector4(c.x, c.y, c.z, 1.0f) * activeLight->GetIntensity();
			groundAmbient = activeLight->GetGroundAmbientColor();
			skyAmbient = activeLight->GetSkyAmbientColor();
		}
		
		safeLightDir.Normalize();

		dataPtr->diffuseColor = safeDiffuseColor;
		dataPtr->lightDirection = safeLightDir;
		dataPtr->groundAmbient = groundAmbient;
		dataPtr->skyAmbient = skyAmbient;
		dataPtr->hasTexture = m_texture ? 1.0f : 0.0f;
		dataPtr->textureTiling = m_texutreTiling;
		dataPtr->hasNormalMap = m_normalTexture ? 1.0f : 0.0f;
		dataPtr->hasAlphaMap = m_alphaTexture ? 1.0f : 0.0f;
		dataPtr->hasTexture2 = m_texture2 ? 1.0f : 0.0f;
		
		if (FogComponent* fog = m_owner->GetComponent<FogComponent>())
		{
			dataPtr->fogStart = fog->m_fogStart;
			dataPtr->fogEnd = fog->m_fogEnd;
			dataPtr->fogColor = fog->m_fogColor;
		}
		else
		{
			// Default fog settings if no FogComponent is attached (disabled)
			dataPtr->fogStart = DISABLED_FOG_START;
			dataPtr->fogEnd = DISABLED_FOG_END;
			dataPtr->fogColor = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
		}
		dataPtr->padding1 = 0.0f;
		dataPtr->padding2 = 0.0f;
		context->Unmap(m_lightBuffer.Get(), 0);
	}
	context->PSSetConstantBuffers(1, 1, m_lightBuffer.GetAddressOf());

	context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
	context->PSSetShader(m_pixelShader.Get(), nullptr, 0);

	// Bind ALL 4 Textures to perfectly match t0, t1, t2, and t3 in the Pixel Shader
	ID3D11ShaderResourceView* textures[4] = {
		m_texture ? m_texture.Get() : nullptr,       // t0: Base Texture (Grass)
		m_normalTexture ? m_normalTexture.Get() : nullptr, // t1: Normal Map
		m_alphaTexture ? m_alphaTexture.Get() : nullptr,   // t2: Alpha Splat Map
		m_texture2 ? m_texture2.Get() : nullptr      // t3: Second Texture (Dirt)
	};
	context->PSSetShaderResources(0, 4, textures);
	context->PSSetSamplers(0, 1, m_sampleState.GetAddressOf());

	// Explicitly re-bind shadow map resources to guarantee they aren't clobbered by other actors
	if (gameContext.shadowSystem)
	{
		ID3D11ShaderResourceView* shadowSRV = gameContext.shadowSystem->GetShadowMapSRV();
		context->PSSetShaderResources(4, 1, &shadowSRV);

		ID3D11SamplerState* shadowSampler = gameContext.shadowSystem->GetShadowSampler();
		context->PSSetSamplers(1, 1, &shadowSampler);
	}

	// Build World-Space Camera Frustum
	DirectX::BoundingFrustum worldFrustum;
	if (m_freezeFrustum)
	{
		worldFrustum = m_frozenFrustum;
	}
	else
	{
		DirectX::SimpleMath::Matrix cullingView = view;
		DirectX::SimpleMath::Matrix cullingProj = proj;

		// Use Main Game Camera's View and Proj for culling
		if (gameContext.mainCamera != nullptr)
		{
			cullingView = gameContext.mainCamera->GetView();

			D3D11_VIEWPORT vp = gameContext.deviceResources.GetScreenViewport();
			float aspect = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : (DEFAULT_VIEWPORT_WIDTH / DEFAULT_VIEWPORT_HEIGHT);
			float fov = gameContext.mainCamera->GetFov();
			if (fov <= 0.0f) fov = DEFAULT_CAMERA_FOV;

			cullingProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(
				fov,
				aspect,
				CULLING_NEAR_PLANE,
				CULLING_FAR_PLANE
			);
		}

		// DirectXTK SimpleMath produces Right-Handed matrices (rhcoords = true)
		DirectX::BoundingFrustum localFrustum(cullingProj, true);

		DirectX::SimpleMath::Matrix camWorld;
		if (std::abs(cullingView.Determinant()) < MATRIX_DETERMINANT_EPSILON)
		{
			camWorld = DirectX::SimpleMath::Matrix::Identity;
		}
		else
		{
			camWorld = cullingView.Invert();
		}

		localFrustum.Transform(worldFrustum, camWorld);

		// Normalize orientation quaternion to guarantee numerical stability
		DirectX::XMVECTOR q = DirectX::XMLoadFloat4(&worldFrustum.Orientation);
		q = DirectX::XMQuaternionNormalize(q);
		DirectX::XMStoreFloat4(&worldFrustum.Orientation, q);

		m_frozenFrustum = worldFrustum;
	}

	m_renderedCellCount = 0;
	int cellIndex = 0;

	// DRAW CELLS (with World-Space Frustum Culling & OBB Visualizer)
	for (const auto& cell : m_cells)
	{
		// If single cell debugging is enabled, only draw that cell
		if (m_debugSingleCell >= 0 && cellIndex != m_debugSingleCell)
		{
			cellIndex++;
			continue;
		}

		DirectX::BoundingOrientedBox localOBB;
		DirectX::BoundingOrientedBox::CreateFromBoundingBox(localOBB, cell->GetBoundingBox());

		DirectX::BoundingOrientedBox worldOBB;
		localOBB.Transform(worldOBB, finalworld);

		DirectX::XMVECTOR qBox = DirectX::XMLoadFloat4(&worldOBB.Orientation);
		qBox = DirectX::XMQuaternionNormalize(qBox);
		DirectX::XMStoreFloat4(&worldOBB.Orientation, qBox);

		// Queue Cell Bounding Box for debug rendering if enabled
		if (gameContext.isEditorMode && gameContext.showColliders && m_showCellBounds && gameContext.debugCollisionRenderer)
		{
			gameContext.debugCollisionRenderer->QueueOBB(worldOBB, DirectX::Colors::LimeGreen);
		}

		// World-Space Frustum Culling check
		if (m_enableFrustumCulling)
		{
			if (!worldFrustum.Intersects(worldOBB))
			{
				cellIndex++;
				continue;
			}
		}

		cell->Draw(context);
		m_renderedCellCount++;
		cellIndex++;
	}

	// Reset rasterizer state to default
	context->RSSetState(gameContext.commonStates.CullCounterClockwise());

	if (gameContext.shadowSystem)
	{
		ID3D11ShaderResourceView* nullSRV = nullptr;
		context->PSSetShaderResources(4, 1, &nullSRV);
		ID3D11SamplerState* nullSampler = nullptr;
		context->PSSetSamplers(1, 1, &nullSampler);
	}
}

void HEIN::TerrainComponent::DrawShadow(
	GameContext& gameContext,
	const DirectX::SimpleMath::Matrix& lightViewProj
)
{
	if (!m_isVisible || !m_castShadows || m_cells.empty() || !m_vertexShader || !m_matrixBuffer)
	{
		return;
	}

	ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();

	DirectX::SimpleMath::Matrix world = DirectX::SimpleMath::Matrix::Identity;
	if (TransformComponent* trans = m_owner->GetComponent<TransformComponent>())
	{
		world = trans->GetWorldMatrix();
	}

	// Update Matrix Buffer for light space projection
	D3D11_MAPPED_SUBRESOURCE mappedResource;
	if (SUCCEEDED(context->Map(m_matrixBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResource)))
	{
		MatrixBufferType* dataPtr = (MatrixBufferType*)mappedResource.pData;
		dataPtr->world = world.Transpose();
		dataPtr->view = lightViewProj.Transpose();
		dataPtr->projection = DirectX::XMMatrixIdentity();
		dataPtr->lightViewProj = DirectX::XMMatrixIdentity();
		context->Unmap(m_matrixBuffer.Get(), 0);
	}

	// Set depth-only rendering pipeline for shadow map pass
	context->IASetInputLayout(m_inputLayout.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
	context->VSSetConstantBuffers(0, 1, m_matrixBuffer.GetAddressOf());
	context->PSSetShader(nullptr, nullptr, 0); // No pixel shader needed for depth write

	context->RSSetState(gameContext.commonStates.CullCounterClockwise());
	context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
	context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

	// Extract 6 clipping planes from world * lightViewProj for light frustum culling
	DirectX::SimpleMath::Matrix M = world * lightViewProj;
	DirectX::SimpleMath::Vector4 planes[FRUSTUM_PLANE_COUNT] = {
		DirectX::SimpleMath::Vector4(M._14 + M._11, M._24 + M._21, M._34 + M._31, M._44 + M._41), // Left
		DirectX::SimpleMath::Vector4(M._14 - M._11, M._24 - M._21, M._34 - M._31, M._44 - M._41), // Right
		DirectX::SimpleMath::Vector4(M._14 + M._12, M._24 + M._22, M._34 + M._32, M._44 + M._42), // Bottom
		DirectX::SimpleMath::Vector4(M._14 - M._12, M._24 - M._22, M._34 - M._32, M._44 - M._42), // Top
		DirectX::SimpleMath::Vector4(M._13,         M._23,         M._33,         M._43),         // Near (D3D [0, 1])
		DirectX::SimpleMath::Vector4(M._14 - M._13, M._24 - M._23, M._34 - M._33, M._44 - M._43)  // Far
	};

	for (int i = 0; i < FRUSTUM_PLANE_COUNT; ++i)
	{
		float len = std::sqrt(planes[i].x * planes[i].x + planes[i].y * planes[i].y + planes[i].z * planes[i].z);
		if (len > MATRIX_DETERMINANT_EPSILON)
		{
			planes[i] /= len;
		}
	}

	for (const auto& cell : m_cells)
	{
		if (m_enableFrustumCulling)
		{
			DirectX::BoundingBox box = cell->GetBoundingBox();
			DirectX::SimpleMath::Vector3 corners[BOX_CORNER_COUNT];
			box.GetCorners(corners);

			bool culled = false;
			for (int p = 0; p < FRUSTUM_PLANE_COUNT; ++p)
			{
				int outsideCount = 0;
				for (int c = 0; c < BOX_CORNER_COUNT; ++c)
				{
					float dist = planes[p].x * corners[c].x + planes[p].y * corners[c].y + planes[p].z * corners[c].z + planes[p].w;
					if (dist < 0.0f) outsideCount++;
				}
				if (outsideCount == BOX_CORNER_COUNT)
				{
					culled = true;
					break;
				}
			}
			if (culled) continue;
		}

		cell->Draw(context);
	}
}

void HEIN::TerrainComponent::DrawDepthOnly(
	GameContext& gameContext,
	const DirectX::SimpleMath::Matrix& world,
	const DirectX::SimpleMath::Matrix& view,
	const DirectX::SimpleMath::Matrix& proj
)
{
	if (!m_isVisible || m_cells.empty() || !m_vertexShader || !m_matrixBuffer) return;

	ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
	if (!context) return;

	DirectX::SimpleMath::Matrix finalworld = world;
	if (TransformComponent* transform = m_owner->GetComponent<HEIN::TransformComponent>())
	{
		finalworld = transform->GetWorldMatrix();
	}

	D3D11_MAPPED_SUBRESOURCE mappedResource;
	if (SUCCEEDED(context->Map(m_matrixBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResource)))
	{
		MatrixBufferType* dataPtr = (MatrixBufferType*)mappedResource.pData;
		dataPtr->world = finalworld.Transpose();
		dataPtr->view = view.Transpose();
		dataPtr->projection = proj.Transpose();
		dataPtr->lightViewProj = DirectX::XMMatrixIdentity();
		context->Unmap(m_matrixBuffer.Get(), 0);
	}

	context->IASetInputLayout(m_inputLayout.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
	context->VSSetConstantBuffers(0, 1, m_matrixBuffer.GetAddressOf());
	context->PSSetShader(nullptr, nullptr, 0);
	context->RSSetState(gameContext.commonStates.CullCounterClockwise());
	ID3D11DepthStencilState* prepassDSS = (gameContext.postProcessSystem != nullptr)
		? gameContext.postProcessSystem->GetDepthPrepassDSS()
		: gameContext.commonStates.DepthDefault();
	context->OMSetDepthStencilState(prepassDSS, 0);
	context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

	DirectX::BoundingFrustum worldFrustum;
	DirectX::BoundingFrustum localFrustum(proj, true);
	DirectX::SimpleMath::Matrix camWorld = (std::abs(view.Determinant()) < MATRIX_DETERMINANT_EPSILON)
		? DirectX::SimpleMath::Matrix::Identity
		: view.Invert();
	localFrustum.Transform(worldFrustum, camWorld);

	for (const auto& cell : m_cells)
	{
		if (m_enableFrustumCulling)
		{
			DirectX::BoundingOrientedBox localOBB;
			DirectX::BoundingOrientedBox::CreateFromBoundingBox(localOBB, cell->GetBoundingBox());
			DirectX::BoundingOrientedBox worldOBB;
			localOBB.Transform(worldOBB, finalworld);

			if (!worldFrustum.Intersects(worldOBB)) continue;
		}

		cell->Draw(context);
	}
}

nlohmann::json HEIN::TerrainComponent::Serialize()
{
	nlohmann::json data = IComponent::Serialize();
	data["HeightMapPath"] = StringUtils::ToString(m_heightMapFilename);
	data["TexturePath"] = StringUtils::ToString(m_textureFilename);
	data["Texture2Path"] = StringUtils::ToString(m_texture2Filename);
	data["AlphaMapPath"] = StringUtils::ToString(m_alphaMapFilename);
	data["ColorMapPath"] = StringUtils::ToString(m_colorMapFilename);
	data["NormalMapPath"] = StringUtils::ToString(m_normalMapFilename);
	data["HeightScale"] = m_heightScale;
	data["isWiredFrame"] = m_isWireFrame;
	data["TextureTiling"] = m_texutreTiling;
	
	// Added Light, Visibility, and Shadow Saving
	data["IsVisible"] = m_isVisible;
	data["CastShadows"] = m_castShadows;
	data["LightDirection"] = nlohmann::json::array({ m_lightDirection.x, m_lightDirection.y, m_lightDirection.z });
	data["DiffuseColor"] = nlohmann::json::array({ m_diffuseColor.x, m_diffuseColor.y, m_diffuseColor.z });

	return data;
}

void HEIN::TerrainComponent::Deserialize(const nlohmann::json& data)
{
	IComponent::Deserialize(data);
	if (data.contains("HeightMapPath"))
	{
		m_heightMapFilename = StringUtils::ToWString(data["HeightMapPath"].get<std::string>());
	}
	else
	{
		m_heightMapFilename = L"";
	}
	if (data.contains("TexturePath"))
	{
		m_textureFilename = StringUtils::ToWString(data["TexturePath"].get<std::string>());
	}
	else
	{
		m_textureFilename = L"";
	}
	if (data.contains("Texture2Path"))
	{
		m_texture2Filename = StringUtils::ToWString(data["Texture2Path"].get<std::string>());
	}
	else
	{
		m_texture2Filename = L"";
	}
	if (data.contains("AlphaMapPath"))
	{
		m_alphaMapFilename = StringUtils::ToWString(data["AlphaMapPath"].get<std::string>());
	}
	else
	{
		m_alphaMapFilename = L"";
	}
	if (data.contains("ColorMapPath")) 
	{
		m_colorMapFilename = StringUtils::ToWString(data["ColorMapPath"].get<std::string>());
	}
	else 
	{
		m_colorMapFilename = L"";
	}
	if (data.contains("NormalMapPath"))
	{
		m_normalMapFilename = StringUtils::ToWString(data["NormalMapPath"].get<std::string>());
	}
	else
	{
		m_normalMapFilename = L"";
	}
	if (data.contains("HeightScale")) m_heightScale = data["HeightScale"];
	if (data.contains("isWiredFrame")) m_isWireFrame = data["isWiredFrame"];
	if (data.contains("TextureTiling")) m_texutreTiling = data["TextureTiling"];
	
	// Added Light and Visibility Loading
	if (data.contains("IsVisible")) m_isVisible = data["IsVisible"];
	if (data.contains("CastShadows")) m_castShadows = data["CastShadows"];
	if (data.contains("LightDirection")) m_lightDirection = DirectX::SimpleMath::Vector3(data["LightDirection"][0], data["LightDirection"][1], data["LightDirection"][2]);
	if (data.contains("DiffuseColor"))
	{
		m_diffuseColor = DirectX::SimpleMath::Vector3(data["DiffuseColor"][0], data["DiffuseColor"][1], data["DiffuseColor"][2]);
	}
	
	m_needsReload = true; 
}

void HEIN::TerrainComponent::InitializeAfterDeserialize(GameContext& gameContext)
{
	if (!m_heightMapFilename.empty())
	{
		Initialize(
			gameContext,
			m_heightMapFilename.c_str(),
			m_textureFilename.c_str(),
			m_texture2Filename.c_str(),
			m_alphaMapFilename.c_str(),
			m_colorMapFilename.c_str(),
			m_normalMapFilename.c_str(),
			m_heightScale,
			m_texutreTiling
		);
	}
	m_needsReload = false;
}

#if HEIN_WITH_EDITOR
void HEIN::TerrainComponent::OnInspectorGUI(GameContext& gameContext)
{
	if (ImGui::CollapsingHeader("Terrain Component", ImGuiTreeNodeFlags_DefaultOpen))
	{
		HWND windowHandle = gameContext.deviceResources.GetWindow();
		ImGui::Checkbox("Visible", &m_isVisible);
		ImGui::SameLine();
		ImGui::Checkbox("Cast Shadows", &m_castShadows);
		ImGui::Checkbox("WireFrame Mode", &m_isWireFrame);

		ImGui::Separator();
		ImGui::Text("Cell Management & Debugging");
		ImGui::Text("Total Cells: %d  |  Rendered Cells: %d", (int)m_cells.size(), m_renderedCellCount);
		ImGui::Checkbox("Show Cell Bounding Boxes", &m_showCellBounds);
		ImGui::Checkbox("Enable Frustum Culling", &m_enableFrustumCulling);
		ImGui::Checkbox("Freeze Culling Frustum", &m_freezeFrustum);
		
		int maxCellIndex = (int)m_cells.size() - 1;
		if (ImGui::SliderInt("Isolate Single Cell", &m_debugSingleCell, ISOLATE_ALL_CELLS, maxCellIndex, m_debugSingleCell < 0 ? "All Cells (-1)" : "Cell %d"))
		{
			// Live isolate
		}

		if (ImGui::Checkbox("Debug Cell Grid Colors", &m_debugCellColors))
		{
			InitializeBuffer(gameContext.deviceResources.GetD3DDevice());
		}

		ImGui::Separator();
		if (ImGui::DragFloat("HeightScale", &m_heightScale, DRAG_SPEED_SCALE, MIN_HEIGHT_SCALE, MAX_HEIGHT_SCALE))
		{
			CalculateNormals();
			// Recreate the buffer with the new scale immediately
			InitializeBuffer(gameContext.deviceResources.GetD3DDevice());
		}
		if (ImGui::DragFloat("Texture Tiling", &m_texutreTiling, DRAG_SPEED_SCALE, MIN_TEXTURE_TILING, MAX_TEXTURE_TILING))
		{
			// Recreate the buffer to apply the new UV coordinates
			InitializeBuffer(gameContext.deviceResources.GetD3DDevice());
		}

		ImGui::Separator();
		ImGui::Text("Lighting");
		ImGui::DragFloat3("Light Direction", &m_lightDirection.x, DRAG_SPEED_LIGHT_DIR, -1.0f, 1.0f);
		ImGui::ColorEdit3("Diffuse Color", &m_diffuseColor.x);
		
		ImGui::Separator();

		std::string pathStr = StringUtils::ToString(m_heightMapFilename);
		if (ImGui::InputText("HeightMap File", &pathStr, ImGuiInputTextFlags_EnterReturnsTrue))
		{
			m_heightMapFilename = StringUtils::ToWString(pathStr);
			Initialize(
				gameContext,
				m_heightMapFilename.c_str(),
				m_textureFilename.c_str(),
				m_texture2Filename.c_str(),
				m_alphaMapFilename.c_str(),
				m_colorMapFilename.c_str(),
				m_normalMapFilename.c_str(),
				m_heightScale,
				m_texutreTiling
			);
		}
		
		ImGui::Separator();
		if (ImGui::Button("Browse..."))
		{
			std::wstring selectedFile = HEIN::EditorUtils::OpenFileDialog(L"Bitmap Files\0*.bmp;*.r16\0All Files\0*.*\0", windowHandle);
			if (!selectedFile.empty())
			{
				m_heightMapFilename = HEIN::EditorUtils::MakeRelativePath(selectedFile);
				Initialize(
					gameContext,
					m_heightMapFilename.c_str(), 
					m_textureFilename.c_str(),
					m_texture2Filename.c_str(),
					m_alphaMapFilename.c_str(),
					m_colorMapFilename.c_str(), 
					m_normalMapFilename.c_str(), 
					m_heightScale, 
					m_texutreTiling
				);
			}
		}

		
		ImGui::Separator();
		std::string texPathStr = StringUtils::ToString(m_textureFilename);
		if (ImGui::InputText("Texture File", &texPathStr, ImGuiInputTextFlags_EnterReturnsTrue))
		{
			m_textureFilename = StringUtils::ToWString(texPathStr);
			if (!m_textureFilename.empty())
			{
				DirectX::CreateDDSTextureFromFile(gameContext.deviceResources.GetD3DDevice(), m_textureFilename.c_str(), nullptr, m_texture.ReleaseAndGetAddressOf());
			}
			else
			{
				m_texture.Reset();
			}
		}
		
		ImGui::Separator();
		if (ImGui::Button("Browse Texture..."))
		{
			std::wstring selectedFile = HEIN::EditorUtils::OpenFileDialog(L"DDS Files\0*.dds\0All Files\0*.*\0", windowHandle);
			if (!selectedFile.empty())
			{
				m_textureFilename = HEIN::EditorUtils::MakeRelativePath(selectedFile);
				DirectX::CreateDDSTextureFromFile(gameContext.deviceResources.GetD3DDevice(), m_textureFilename.c_str(), nullptr, m_texture.ReleaseAndGetAddressOf());
			}
		}

		ImGui::SameLine();
		if (ImGui::Button("Remove Texture"))
		{
			m_textureFilename.clear();
			m_texture.Reset();
		}

		ImGui::Separator();

		std::string tex2PathStr = StringUtils::ToString(m_texture2Filename);
		if (ImGui::InputText("Texture 2 File (Dirt)", &tex2PathStr, ImGuiInputTextFlags_EnterReturnsTrue))
		{
			m_texture2Filename = StringUtils::ToWString(tex2PathStr);
			m_needsReload = true;
		}
		ImGui::Separator();
		if (ImGui::Button("Browse Tex 2..."))
		{
			std::wstring selectedFile = HEIN::EditorUtils::OpenFileDialog(L"DDS Files\0*.dds\0All Files\0*.*\0", windowHandle);
			if (!selectedFile.empty())
			{
				m_texture2Filename = HEIN::EditorUtils::MakeRelativePath(selectedFile);
				m_needsReload = true;
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Remove Texture2"))
		{
			m_texture2Filename.clear();
			m_texture2.Reset();
		}

		ImGui::Separator();

		std::string alphaPathStr = StringUtils::ToString(m_alphaMapFilename);
		if (ImGui::InputText("Alpha Map (Splat)", &alphaPathStr, ImGuiInputTextFlags_EnterReturnsTrue))
		{
			m_alphaMapFilename = StringUtils::ToWString(alphaPathStr);
			m_needsReload = true;
		}
		ImGui::Separator();
		if (ImGui::Button("Browse Alpha..."))
		{
			std::wstring selectedFile = HEIN::EditorUtils::OpenFileDialog(L"DDS Files\0*.dds\0All Files\0*.*\0", windowHandle);
			if (!selectedFile.empty())
			{
				m_alphaMapFilename = HEIN::EditorUtils::MakeRelativePath(selectedFile);
				m_needsReload = true;
			}
		}


		ImGui::Separator();

		std::string normalPathStr = StringUtils::ToString(m_normalMapFilename);
		if (ImGui::InputText("NormalMap File", &normalPathStr, ImGuiInputTextFlags_EnterReturnsTrue))
		{
			m_normalMapFilename = StringUtils::ToWString(normalPathStr);
			if (!m_normalMapFilename.empty())
			{
				DirectX::CreateDDSTextureFromFile(gameContext.deviceResources.GetD3DDevice(), m_normalMapFilename.c_str(), nullptr, m_normalTexture.ReleaseAndGetAddressOf());
			}
			else
			{
				m_normalTexture.Reset();
			}
		}
		ImGui::Separator();
		if (ImGui::Button("Browse NormalMap..."))
		{
			std::wstring selectedFile = HEIN::EditorUtils::OpenFileDialog(L"DDS Files\0*.dds\0All Files\0*.*\0", windowHandle);
			if (!selectedFile.empty())
			{
				m_normalMapFilename = HEIN::EditorUtils::MakeRelativePath(selectedFile);
				DirectX::CreateDDSTextureFromFile(gameContext.deviceResources.GetD3DDevice(), m_normalMapFilename.c_str(), nullptr, m_normalTexture.ReleaseAndGetAddressOf());
			}
		}

		ImGui::SameLine();
		if (ImGui::Button("Remove NormalMap"))
		{
			m_normalMapFilename.clear();
			m_normalTexture.Reset();
		}

		ImGui::Separator();
		std::string colorPathStr = StringUtils::ToString(m_colorMapFilename);
		if (ImGui::InputText("ColorMap File", &colorPathStr, ImGuiInputTextFlags_EnterReturnsTrue))
		{
			m_colorMapFilename = StringUtils::ToWString(colorPathStr);
			m_needsReload = true;
		}

		ImGui::Separator();
		if (ImGui::Button("Browse ColorMap..."))
		{
			std::wstring selectedFile = HEIN::EditorUtils::OpenFileDialog(L"Bitmap Files\0*.bmp\0All Files\0*.*\0", windowHandle);
			if (!selectedFile.empty())
			{
				m_colorMapFilename = HEIN::EditorUtils::MakeRelativePath(selectedFile);
				m_needsReload = true; 
			}
		}
		
		ImGui::SameLine();
		if (ImGui::Button("Remove ColorMap"))
		{
			m_colorMapFilename.clear();
			m_needsReload = true;
		}
	}
}
#else
void HEIN::TerrainComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

bool HEIN::TerrainComponent::LoadHeightMap(const wchar_t* filename)
{
	BITMAPFILEHEADER bitmapFileHeader;
	BITMAPINFOHEADER bitmapInfoHeader;
	int imageSize, index, i, j;
	unsigned char* bitmapImage;
	unsigned char height;

	// Open the heightMap file with fallback resolution
	std::wstring resolvedPath;
	FILE* filePtr = OpenFileWithFallback(filename, L"rb", &resolvedPath);
	if (!filePtr) return false;

	// Read the FileHeader
	fread(&bitmapFileHeader, sizeof(bitmapFileHeader), 1, filePtr);

	// Read the FileInfo
	fread(&bitmapInfoHeader, sizeof(bitmapInfoHeader), 1, filePtr);
	
	m_terrainWidth = bitmapInfoHeader.biWidth;
	m_terrainHeight = bitmapInfoHeader.biHeight;
	
	// Support different BMP formats (8-bit, 24-bit, 32-bit)
	int bytesPerPixel = bitmapInfoHeader.biBitCount / BITS_PER_BYTE;
	if (bytesPerPixel == 0) bytesPerPixel = DEFAULT_BMP_BYTES_PER_PIXEL; // Fallback just in case

	// BMP rows are padded to a multiple of 4 bytes
	int rowPitch = (m_terrainWidth * bytesPerPixel + (BMP_ROW_ALIGNMENT - 1)) & ~(BMP_ROW_ALIGNMENT - 1);
	imageSize = rowPitch * m_terrainHeight;

	bitmapImage = new unsigned char[imageSize];
	fseek(filePtr, bitmapFileHeader.bfOffBits, SEEK_SET);
	fread(bitmapImage, 1, imageSize, filePtr);
	fclose(filePtr);

	m_heightMap.resize(m_terrainWidth * m_terrainHeight);

	// Read the image Data into HeightMap
	for (j = 0; j < m_terrainHeight; j++)
	{
		for (i = 0; i < m_terrainWidth; i++)
		{
			// BMP images are stored bottom-to-top in file
			int pixelOffset = (m_terrainHeight - 1 - j) * rowPitch + i * bytesPerPixel;
			
			// 24/32-bit formats: sample primary channel (B) for grayscale heightfields
			// 8-bit formats: read raw grayscale index directly
			height = bitmapImage[pixelOffset];
			
			index = j * m_terrainWidth + i;
			m_heightMap[index].y = static_cast<float>(height) / MAX_UINT8_HEIGHT; // Normalize 0 to 1
		}
	}

	delete[] bitmapImage;
	bitmapImage = nullptr;

	return true;
}

bool HEIN::TerrainComponent::LoadRawHeightMap(const wchar_t* filename)
{
	// Open the 16bit raw file with fallback resolution
	std::wstring resolvedPath;
	FILE* filePtr = OpenFileWithFallback(filename, L"rb", &resolvedPath);
	if (!filePtr) return false;

	// Automatically Calculate the grid Dimensions by checking the file size
	fseek(filePtr, 0, SEEK_END);
	long fileSize = ftell(filePtr);
	rewind(filePtr);

	// 16bit rawfile uses exactly 2 bytes per pixel
	if (fileSize <= 0)
	{
		fclose(filePtr);
		return false;
	}

	int numPixels = fileSize / RAW16_BYTES_PER_PIXEL;
	m_terrainWidth = static_cast<int>(sqrt(numPixels));
	m_terrainHeight = m_terrainWidth;

	// Safety Check to ensure the file is a perfect square
	if (numPixels <= 0 || m_terrainWidth * m_terrainHeight != numPixels)
	{
		OutputDebugStringA("Raw File is not a perfect square!");
		fclose(filePtr);
		return false;
	}

	// Read the 16-bit data
	std::vector<unsigned short> rawImage(static_cast<size_t>(numPixels));
	size_t elementsRead = fread(rawImage.data(), sizeof(unsigned short), static_cast<size_t>(numPixels), filePtr);
	fclose(filePtr);
	if (elementsRead != static_cast<size_t>(numPixels))
	{
		return false;
	}

	m_heightMap.resize(static_cast<size_t>(numPixels));

	for (int j = 0; j < m_terrainHeight; j++)
	{
		for (int i = 0; i < m_terrainWidth; i++)
		{
			size_t index = static_cast<size_t>(j) * static_cast<size_t>(m_terrainWidth) + static_cast<size_t>(i);
			if (index < rawImage.size())
			{
				// Normalize by dividing by 65535 instead of 255.
				m_heightMap[index].y = static_cast<float>(rawImage[index]) / MAX_UINT16_HEIGHT;
			}
		}
	}
	return true;
}

bool HEIN::TerrainComponent::CalculateNormals()
{
	if (m_terrainWidth <= 0 || m_terrainHeight <= 0 || m_heightMap.empty())
	{
		return false;
	}

	// Calculate smooth, high-precision surface normals, tangents, and binormals
	// using central differences across the heightfield.
	for (int j = 0; j < m_terrainHeight; j++)
	{
		for (int i = 0; i < m_terrainWidth; i++)
		{
			int index = j * m_terrainWidth + i;

			int leftX = (i > 0) ? i - 1 : 0;
			int rightX = (i < m_terrainWidth - 1) ? i + 1 : m_terrainWidth - 1;
			int downY = (j > 0) ? j - 1 : 0;
			int upY = (j < m_terrainHeight - 1) ? j + 1 : m_terrainHeight - 1;

			float hL = m_heightMap[j * m_terrainWidth + leftX].y * m_heightScale;
			float hR = m_heightMap[j * m_terrainWidth + rightX].y * m_heightScale;
			float hD = m_heightMap[downY * m_terrainWidth + i].y * m_heightScale;
			float hU = m_heightMap[upY * m_terrainWidth + i].y * m_heightScale;

			float dx = (float)(rightX - leftX);
			float dz = (float)(upY - downY);
			if (dx <= NORMAL_DELTA_EPSILON) dx = 1.0f;
			if (dz <= NORMAL_DELTA_EPSILON) dz = 1.0f;

			float dHdX = (hR - hL) / dx;
			float dHdZ = (hU - hD) / dz;

			// Normal vector pointing UP towards sky (+Y)
			DirectX::SimpleMath::Vector3 normal(-dHdX, 1.0f, -dHdZ);
			normal.Normalize();

			m_heightMap[index].nx = normal.x;
			m_heightMap[index].ny = normal.y;
			m_heightMap[index].nz = normal.z;
		}
	}

	return true;
}

bool HEIN::TerrainComponent::InitializeBuffer(ID3D11Device* device)
{
	m_cells.clear();

	if (m_terrainWidth <= 1 || m_terrainHeight <= 1 || m_heightMap.empty())
	{
		return false;
	}

	const int quadsPerCell = QUADS_PER_CELL;

	int cellRowCount = (m_terrainWidth - 1 + quadsPerCell - 1) / quadsPerCell;
	int cellColumnCount = (m_terrainHeight - 1 + quadsPerCell - 1) / quadsPerCell;

	float halfWidth = (float)m_terrainWidth / 2.0f;
	float halfDepth = (float)m_terrainHeight / 2.0f;

	// Loop through every cell in the grid
	for (int j = 0; j < cellColumnCount; j++)
	{
		for (int i = 0; i < cellRowCount; i++)
		{
			int cellStartX = i * quadsPerCell;
			int cellStartY = j * quadsPerCell;

			int cellQuadsX = std::min(quadsPerCell, (m_terrainWidth - 1) - cellStartX);
			int cellQuadsY = std::min(quadsPerCell, (m_terrainHeight - 1) - cellStartY);

			int cellVertsX = cellQuadsX + 1;
			int cellVertsY = cellQuadsY + 1;

			std::vector<TerrainVertexType> vertices(cellVertsX * cellVertsY);
			std::vector<uint32_t> indices(cellQuadsX * cellQuadsY * INDICES_PER_QUAD);

			int vertexIndex = 0;

			for (int localY = 0; localY < cellVertsY; localY++)
			{
				for (int localX = 0; localX < cellVertsX; localX++)
				{
					int globalX = cellStartX + localX;
					int globalY = cellStartY + localY;

					int globalIndex = (globalY * m_terrainWidth) + globalX;

					vertices[vertexIndex].position.x = (float)globalX - halfWidth;
					vertices[vertexIndex].position.y = m_heightMap[globalIndex].y * m_heightScale;
					vertices[vertexIndex].position.z = (float)globalY - halfDepth;

					vertices[vertexIndex].normal.x = m_heightMap[globalIndex].nx;
					vertices[vertexIndex].normal.y = m_heightMap[globalIndex].ny;
					vertices[vertexIndex].normal.z = m_heightMap[globalIndex].nz;

					int leftX = (globalX > 0) ? globalX - 1 : 0;
					int rightX = (globalX < m_terrainWidth - 1) ? globalX + 1 : m_terrainWidth - 1;
					int downY = (globalY > 0) ? globalY - 1 : 0;
					int upY = (globalY < m_terrainHeight - 1) ? globalY + 1 : m_terrainHeight - 1;

					float hL = m_heightMap[globalY * m_terrainWidth + leftX].y * m_heightScale;
					float hR = m_heightMap[globalY * m_terrainWidth + rightX].y * m_heightScale;
					float hD = m_heightMap[downY * m_terrainWidth + globalX].y * m_heightScale;
					float hU = m_heightMap[upY * m_terrainWidth + globalX].y * m_heightScale;

					float dx = (float)(rightX - leftX); if (dx <= NORMAL_DELTA_EPSILON) dx = 1.0f;
					float dz = (float)(upY - downY); if (dz <= NORMAL_DELTA_EPSILON) dz = 1.0f;

					float dHdX = (hR - hL) / dx;
					float dHdZ = (hU - hD) / dz;

					DirectX::SimpleMath::Vector3 tangent(1.0f, dHdX, 0.0f);
					tangent.Normalize();

					DirectX::SimpleMath::Vector3 binormal(0.0f, dHdZ, 1.0f);
					binormal.Normalize();

					vertices[vertexIndex].tangent = tangent;
					vertices[vertexIndex].binormal = binormal;

					float u = ((float)globalX / (float)(m_terrainWidth - 1));
					float v = ((float)globalY / (float)(m_terrainHeight - 1));

					vertices[vertexIndex].texture.x = u;
					vertices[vertexIndex].texture.y = 1.0f - v; // Flip V

					DirectX::SimpleMath::Vector3 cellTint(1.0f, 1.0f, 1.0f);
					if (m_debugCellColors)
					{
						// Distinct checkerboard / palette pattern per cell
						float cr = ((i % 3) == 0) ? 1.0f : ((i % 3) == 1 ? 0.35f : 0.7f);
						float cg = ((j % 3) == 0) ? 0.35f : ((j % 3) == 1 ? 1.0f : 0.7f);
						float cb = (((i + j) % 3) == 0) ? 0.35f : 1.0f;
						cellTint = DirectX::SimpleMath::Vector3(cr, cg, cb);
					}

					DirectX::SimpleMath::Vector3 baseColor = (globalIndex < static_cast<int>(m_colorMap.size())) ? m_colorMap[globalIndex] : DirectX::SimpleMath::Vector3(1.0f, 1.0f, 1.0f);
					vertices[vertexIndex].color.x = baseColor.x * cellTint.x;
					vertices[vertexIndex].color.y = baseColor.y * cellTint.y;
					vertices[vertexIndex].color.z = baseColor.z * cellTint.z;
					vertices[vertexIndex].color.w = 1.0f;

					vertexIndex++;
				}
			}

			// Generate the indices to stitch this specific chunk together
			int index = 0;
			for (int localY = 0; localY < cellQuadsY; localY++)
			{
				for (int localX = 0; localX < cellQuadsX; localX++)
				{
					int index1 = (localY * cellVertsX) + localX;
					int index2 = (localY * cellVertsX) + (localX + 1);
					int index3 = ((localY + 1) * cellVertsX) + localX;
					int index4 = ((localY + 1) * cellVertsX) + (localX + 1);

					indices[index++] = index1;
					indices[index++] = index2;
					indices[index++] = index3;

					indices[index++] = index2;
					indices[index++] = index4;
					indices[index++] = index3;
				}
			}

			// Assign memory to the new cell and save.
			auto cell = std::make_unique<TerrainCell>();
			cell->Initialize(device, vertices.data(), (int)vertices.size(), indices.data(), (int)indices.size());
			m_cells.push_back(std::move(cell));
		}
	}

	// Upload height + surface normal map as a GPU R32G32B32A32F SRV for GPU-driven foliage & terrain queries.
	UploadHeightNormalTexture(device);

	// Release temporary colormap CPU buffer now that all vertex colors are baked into GPU buffers
	m_colorMap.clear();
	m_colorMap.shrink_to_fit();

	return true;
}

void HEIN::TerrainComponent::UploadHeightNormalTexture(ID3D11Device* device)
{
	m_heightNormalTex.Reset();
	m_heightNormalSRV.Reset();
	m_minLocalHeight = 0.0f;
	m_maxLocalHeight = 0.0f;

	if (device == nullptr || m_terrainWidth <= 1 || m_terrainHeight <= 1 || m_heightMap.empty())
	{
		return;
	}

	const size_t pixelCount = static_cast<size_t>(m_terrainWidth) * static_cast<size_t>(m_terrainHeight);
	if (m_heightMap.size() < pixelCount) return;

	std::vector<DirectX::XMFLOAT4> pixels(pixelCount);
	float minH = m_heightMap[0].y * m_heightScale;
	float maxH = minH;

	for (size_t i = 0; i < pixelCount; ++i)
	{
		const float h = m_heightMap[i].y * m_heightScale;
		if (h < minH) minH = h;
		if (h > maxH) maxH = h;
		pixels[i] = DirectX::XMFLOAT4(h, m_heightMap[i].nx, m_heightMap[i].ny, m_heightMap[i].nz);
	}
	m_minLocalHeight = minH;
	m_maxLocalHeight = maxH;

	D3D11_TEXTURE2D_DESC texDesc = {};
	texDesc.Width = static_cast<UINT>(m_terrainWidth);
	texDesc.Height = static_cast<UINT>(m_terrainHeight);
	texDesc.MipLevels = 1;
	texDesc.ArraySize = 1;
	texDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
	texDesc.SampleDesc.Count = 1;
	texDesc.Usage = D3D11_USAGE_IMMUTABLE;
	texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	D3D11_SUBRESOURCE_DATA subData = {};
	subData.pSysMem = pixels.data();
	subData.SysMemPitch = static_cast<UINT>(m_terrainWidth * sizeof(DirectX::XMFLOAT4));

	if (SUCCEEDED(device->CreateTexture2D(&texDesc, &subData, m_heightNormalTex.ReleaseAndGetAddressOf())))
	{
		device->CreateShaderResourceView(m_heightNormalTex.Get(), nullptr, m_heightNormalSRV.ReleaseAndGetAddressOf());
	}
}

bool HEIN::TerrainComponent::LoadColorMap(const wchar_t* filename)
{
	BITMAPFILEHEADER bitmapFileHeader;
	BITMAPINFOHEADER bitmapInfoHeader;
	int imageSize, index, i, j;
	unsigned char* bitmapImage;

	// Open the color map file with fallback resolution
	std::wstring resolvedPath;
	FILE* filePtr = OpenFileWithFallback(filename, L"rb", &resolvedPath);
	if (!filePtr) return false;

	fread(&bitmapFileHeader, sizeof(bitmapFileHeader), 1, filePtr);
	fread(&bitmapInfoHeader, sizeof(bitmapInfoHeader), 1, filePtr);

	if (bitmapInfoHeader.biWidth != m_terrainWidth || bitmapInfoHeader.biHeight != m_terrainHeight)
	{
		OutputDebugStringA("ColorMap dimensions do not match HeightMap!");
		fclose(filePtr);
		return false;
	}

	int bytesPerPixel = bitmapInfoHeader.biBitCount / BITS_PER_BYTE;
	if (bytesPerPixel < DEFAULT_BMP_BYTES_PER_PIXEL) bytesPerPixel = DEFAULT_BMP_BYTES_PER_PIXEL;

	int rowPitch = (m_terrainWidth * bytesPerPixel + (BMP_ROW_ALIGNMENT - 1)) & ~(BMP_ROW_ALIGNMENT - 1);
	imageSize = rowPitch * m_terrainHeight;

	bitmapImage = new unsigned char[imageSize];
	fseek(filePtr, bitmapFileHeader.bfOffBits, SEEK_SET);
	fread(bitmapImage, 1, imageSize, filePtr);
	fclose(filePtr);

	m_colorMap.resize(m_terrainWidth * m_terrainHeight);

	// Read the image Data into the RGB fields
	for (j = 0; j < m_terrainHeight; j++)
	{
		for (i = 0; i < m_terrainWidth; i++)
		{
			int pixelOffset = (m_terrainHeight - 1 - j) * rowPitch + i * bytesPerPixel;
			index = j * m_terrainWidth + i;

			// Windows BMP files store pixels in BGR format.
			m_colorMap[index].z = static_cast<float>(bitmapImage[pixelOffset]) / MAX_UINT8_HEIGHT;     // B
			m_colorMap[index].y = static_cast<float>(bitmapImage[pixelOffset + 1]) / MAX_UINT8_HEIGHT; // G
			m_colorMap[index].x = static_cast<float>(bitmapImage[pixelOffset + 2]) / MAX_UINT8_HEIGHT; // R
		}
	}

	delete[] bitmapImage;
	return true;
}


} // namespace HEIN
