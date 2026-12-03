#include "pch.h"
#include "StaticModelComponent.h"
#include "DDSTextureLoader.h"
#include "Effects.h"
#include "FogComponent.h"
#include "LightComponent.h"
#include "TransformComponent.h"
#include "WICTextureLoader.h"
#include "Camera/CameraController.h"
#include "Common/ShaderStructures.h"
#include "Common/StringUtils.h"
#include "System/ShadowSystem.h"
#include "System/PostProcessSystem.h"
#include "DebugingTools/EditorUtils.h"
#include "DebugingTools/AssetPickerWidget.h"
#include "Assets/AssetRegistry.h"
#include "Effect/ReadData.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#include "ImGui/imgui_stdlib.h"
#endif
#include <d3dcompiler.h>
#include <filesystem>
#include <string>
#include <vector>
#include <Windows.h>

namespace HEIN
{
    static ID3D11Device* s_cachedDevice = nullptr;
    static std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> s_fileTextureCache;
    static std::unordered_map<std::wstring, std::wstring> s_aliasToFileKey;
    static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> s_whiteFallbackSRV;

    static Microsoft::WRL::ComPtr<ID3D11VertexShader> s_sharedVS;
    static Microsoft::WRL::ComPtr<ID3D11PixelShader> s_sharedPS;
    static Microsoft::WRL::ComPtr<ID3D11SamplerState> s_sharedSampler;
    static std::vector<uint8_t> s_sharedVSBytecode;

    static void EnsureStaticPartInputLayout(
            ID3D11Device* device,
            const DirectX::ModelMeshPart& part,
            Microsoft::WRL::ComPtr<ID3D11InputLayout>& inOutLayout)
        {
            if (inOutLayout || !device || s_sharedVSBytecode.empty())
            {
                return;
            }

            const auto& decl = part.vbDecl;
            if (decl)
            {
                std::vector<D3D11_INPUT_ELEMENT_DESC> modifiedDecl = *decl;
                for (auto& element : modifiedDecl)
                {
                    if (_stricmp(element.SemanticName, "SV_Position") == 0)
                    {
                        element.SemanticName = "POSITION";
                    }
                }

                device->CreateInputLayout(
                    modifiedDecl.data(),
                    static_cast<UINT>(modifiedDecl.size()),
                    s_sharedVSBytecode.data(),
                    s_sharedVSBytecode.size(),
                    inOutLayout.ReleaseAndGetAddressOf()
                );
            }

            if (!inOutLayout)
            {
                static const D3D11_INPUT_ELEMENT_DESC defaultLayout[] = {
                    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                    { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                };
                device->CreateInputLayout(
                    defaultLayout,
                    static_cast<UINT>(_countof(defaultLayout)),
                    s_sharedVSBytecode.data(),
                    s_sharedVSBytecode.size(),
                    inOutLayout.ReleaseAndGetAddressOf()
                );
            }
        }

        static std::wstring NormalizeTextureKey(const std::wstring& pathStr)
        {
            std::error_code ec;
            std::filesystem::path p(pathStr);
            std::wstring norm = std::filesystem::weakly_canonical(p, ec).wstring();
            if (ec || norm.empty())
            {
                norm = p.lexically_normal().wstring();
            }
            for (auto& c : norm)
            {
                if (c == L'/') c = L'\\';
                c = towlower(c);
            }
            return norm;
        }

        static void EnsureDeviceCacheValid(ID3D11Device* device)
        {
            if (s_cachedDevice != device)
            {
                s_fileTextureCache.clear();
                s_aliasToFileKey.clear();
                s_whiteFallbackSRV.Reset();
                s_sharedVS.Reset();
                s_sharedPS.Reset();
                s_sharedSampler.Reset();
                s_sharedVSBytecode.clear();
                s_cachedDevice = device;
            }
        }

        static void PruneUnusedCachedTextures()
        {
            for (auto it = s_fileTextureCache.begin(); it != s_fileTextureCache.end(); )
            {
                if (!it->second)
                {
                    it = s_fileTextureCache.erase(it);
                    continue;
                }
                it->second->AddRef();
                ULONG refs = it->second->Release();
                if (refs <= 1)
                {
                    it = s_fileTextureCache.erase(it);
                }
                else
                {
                    ++it;
                }
            }

            for (auto it = s_aliasToFileKey.begin(); it != s_aliasToFileKey.end(); )
            {
                if (s_fileTextureCache.find(it->second) == s_fileTextureCache.end())
                {
                    it = s_aliasToFileKey.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        static bool LoadOrGetCachedFileTexture(
            ID3D11Device* device,
            const std::wstring& candidatePath,
            const std::wstring& aliasKey,
            ID3D11ShaderResourceView** textureView,
            size_t maxTextureDimension = 2048
        )
        {
            std::wstring fileKey = NormalizeTextureKey(candidatePath);
            auto cachedIt = s_fileTextureCache.find(fileKey);
            if (cachedIt != s_fileTextureCache.end() && cachedIt->second)
            {
                if (!aliasKey.empty())
                {
                    s_aliasToFileKey[aliasKey] = fileKey;
                }
                cachedIt->second.CopyTo(textureView);
                return true;
            }

            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
            HRESULT hr = DirectX::CreateDDSTextureFromFileEx(
                device,
                candidatePath.c_str(),
                maxTextureDimension,
                D3D11_USAGE_IMMUTABLE,
                D3D11_BIND_SHADER_RESOURCE,
                0,
                0,
                DirectX::DDS_LOADER_DEFAULT,
                nullptr,
                srv.GetAddressOf()
            );
            if (FAILED(hr) || !srv)
            {
                hr = DirectX::CreateDDSTextureFromFile(device, candidatePath.c_str(), nullptr, srv.ReleaseAndGetAddressOf());
            }
            if (FAILED(hr) || !srv)
            {
                hr = DirectX::CreateWICTextureFromFileEx(
                    device,
                    candidatePath.c_str(),
                    maxTextureDimension,
                    D3D11_USAGE_IMMUTABLE,
                    D3D11_BIND_SHADER_RESOURCE,
                    0,
                    0,
                    DirectX::WIC_LOADER_DEFAULT,
                    nullptr,
                    srv.ReleaseAndGetAddressOf()
                );
                if (FAILED(hr) || !srv)
                {
                    hr = DirectX::CreateWICTextureFromFile(device, candidatePath.c_str(), nullptr, srv.ReleaseAndGetAddressOf());
                }
            }

            if (SUCCEEDED(hr) && srv)
            {
                s_fileTextureCache[fileKey] = srv;
                if (!aliasKey.empty())
                {
                    s_aliasToFileKey[aliasKey] = fileKey;
                }
                srv.CopyTo(textureView);
                return true;
            }

            return false;
        }

    bool TryLoadCachedTextureFile(
        ID3D11Device* device,
        const std::wstring& path,
        ID3D11ShaderResourceView** textureView,
        size_t maxTextureDimension
    )
    {
        if (!device || path.empty() || !textureView) return false;
        *textureView = nullptr;

        EnsureDeviceCacheValid(device);

        std::wstring aliasKey = L"file|" + path;
        for (auto& c : aliasKey)
        {
            if (c == L'/') c = L'\\';
            c = towlower(c);
        }

        auto aliasIt = s_aliasToFileKey.find(aliasKey);
        if (aliasIt != s_aliasToFileKey.end())
        {
            auto fileIt = s_fileTextureCache.find(aliasIt->second);
            if (fileIt != s_fileTextureCache.end() && fileIt->second)
            {
                fileIt->second.CopyTo(textureView);
                return true;
            }
        }

        // Check central AssetRegistry first so virtual paths resolve without redundant directory probing.
        if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
        {
            const std::wstring resolved = registry->ResolveDiskPathW(path);
            std::error_code regEc;
            if (!resolved.empty() && std::filesystem::exists(resolved, regEc))
            {
                if (LoadOrGetCachedFileTexture(device, resolved, aliasKey, textureView, maxTextureDimension))
                {
                    return true;
                }
            }
        }

        std::filesystem::path rawP(path);
        std::wstring filenameOnly = rawP.filename().wstring();

        std::vector<std::wstring> candidates = {
            AssetRegistry::ResolvePathW(path),
            path
        };
        if (!filenameOnly.empty())
        {
            candidates.push_back(AssetRegistry::ResolvePathW(L"Resources/Textures/" + filenameOnly));
        }

        std::error_code ec;
        for (const auto& cand : candidates)
        {
            if (std::filesystem::exists(cand, ec))
            {
                if (LoadOrGetCachedFileTexture(device, cand, aliasKey, textureView, maxTextureDimension))
                {
                    return true;
                }
            }
        }

        return false;
    }

    bool TryLoadTexture(
        ID3D11Device* device,
        const std::wstring& dir,
        const wchar_t* name,
        ID3D11ShaderResourceView** textureView
    )
    {
        if (!device || !name || !textureView) return false;
        *textureView = nullptr;

        EnsureDeviceCacheValid(device);

        std::wstring cleanDir = dir;
        if (!cleanDir.empty() && cleanDir.back() != L'/' && cleanDir.back() != L'\\')
        {
            cleanDir += L'/';
        }

        std::wstring rawName = name;
        std::wstring aliasKey = cleanDir + L"|" + rawName;
        for (auto& c : aliasKey)
        {
            if (c == L'/') c = L'\\';
            c = towlower(c);
        }

        auto aliasIt = s_aliasToFileKey.find(aliasKey);
        if (aliasIt != s_aliasToFileKey.end())
        {
            auto fileIt = s_fileTextureCache.find(aliasIt->second);
            if (fileIt != s_fileTextureCache.end() && fileIt->second)
            {
                fileIt->second.CopyTo(textureView);
                return true;
            }
        }

        std::vector<std::wstring> candidates;

        // Direct path in dir and raw path
        if (!cleanDir.empty())
        {
            candidates.push_back(cleanDir + rawName);
        }
        candidates.push_back(rawName);

        // Extract potential subnames by splitting on '_'
        size_t pos = 0;
        while ((pos = rawName.find(L'_', pos)) != std::wstring::npos)
        {
            pos++;
            if (pos < rawName.length())
            {
                std::wstring sub = rawName.substr(pos);
                if (!sub.empty() && sub.find(L'.') != std::wstring::npos)
                {
                    if (!cleanDir.empty()) candidates.push_back(cleanDir + sub);
                    candidates.push_back(sub);
                }
            }
        }

        // Extract just the filename if it was a path with '/' or '\\'
        std::filesystem::path rawP(rawName);
        std::wstring filenameOnly = rawP.filename().wstring();
        if (!filenameOnly.empty())
        {
            if (!cleanDir.empty()) candidates.push_back(cleanDir + filenameOnly);
            candidates.push_back(filenameOnly);
        }

        // Try loading candidates (checking shared file cache before touching disk)
        std::error_code ec;
        for (const auto& cand : candidates)
        {
            if (std::filesystem::exists(cand, ec))
            {
                if (LoadOrGetCachedFileTexture(device, cand, aliasKey, textureView))
                {
                    return true;
                }
            }
        }

        // Fuzzy search in directory
        if (!cleanDir.empty() && std::filesystem::exists(cleanDir, ec) && std::filesystem::is_directory(cleanDir, ec))
        {
            std::wstring stem = rawP.stem().wstring();
            size_t lastUnder = stem.rfind(L'_');
            if (lastUnder != std::wstring::npos)
            {
                stem = stem.substr(lastUnder + 1);
            }
            std::wstring lowerStem = stem;
            for (auto& c : lowerStem) c = towlower(c);

            try
            {
                for (const auto& entry : std::filesystem::directory_iterator(cleanDir))
                {
                    if (entry.is_regular_file())
                    {
                        std::wstring entryExt = entry.path().extension().wstring();
                        for (auto& c : entryExt) c = towlower(c);

                        if (entryExt == L".dds" || entryExt == L".png" || entryExt == L".jpg" || entryExt == L".tga")
                        {
                            std::wstring entryStem = entry.path().stem().wstring();
                            for (auto& c : entryStem) c = towlower(c);

                            if (!lowerStem.empty() && (entryStem.find(lowerStem) != std::wstring::npos || lowerStem.find(entryStem) != std::wstring::npos))
                            {
                                std::wstring matchPath = entry.path().wstring();
                                if (LoadOrGetCachedFileTexture(device, matchPath, aliasKey, textureView))
                                {
                                    return true;
                                }
                            }
                        }
                    }
                }
            }
            catch (...) {}
        }

        // Fallback shared 1x1 white texture so rendering never crashes
        if (!s_whiteFallbackSRV)
        {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = 1;
            desc.Height = 1;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

            uint32_t whitePixel = 0xFFFFFFFF;
            D3D11_SUBRESOURCE_DATA initData = {};
            initData.pSysMem = &whitePixel;
            initData.SysMemPitch = sizeof(uint32_t);

            Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
            if (SUCCEEDED(device->CreateTexture2D(&desc, &initData, tex.GetAddressOf())))
            {
                device->CreateShaderResourceView(tex.Get(), nullptr, s_whiteFallbackSRV.ReleaseAndGetAddressOf());
            }
        }

        if (s_whiteFallbackSRV)
        {
            s_whiteFallbackSRV.CopyTo(textureView);
            return true;
        }

        return false;
    }

    class SmartEffectFactory : public DirectX::EffectFactory
    {
    private:
        ID3D11Device* m_pDevice;
        std::wstring m_dir;

    public:
        SmartEffectFactory(ID3D11Device* device)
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
            // StaticModel_PS.hlsl only samples DiffuseMap (t0) and ShadowMap (t4).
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
            // Route all texture requests through TryLoadTexture so every texture
            // (both exact path and fuzzy SDKMESH material names) shares s_fileTextureCache.
            TryLoadTexture(m_pDevice, m_dir, name, textureView);
        }
    };
}

std::shared_ptr<DirectX::EffectFactory> HEIN::StaticModelComponent::s_fxFactory = nullptr;
std::unordered_map<std::wstring, std::weak_ptr<DirectX::Model>> HEIN::StaticModelComponent::s_modelCache;

void HEIN::StaticModelComponent::PruneModelCache()
{
    for (auto it = s_modelCache.begin(); it != s_modelCache.end(); )
    {
        if (it->second.expired())
            it = s_modelCache.erase(it);
        else
            ++it;
    }
    if (s_fxFactory)
    {
        s_fxFactory->ReleaseCache();
    }
}

void HEIN::PruneSharedTextureCache()
{
    StaticModelComponent::PruneModelCache();
    PruneUnusedCachedTextures();
}

HEIN::StaticModelComponent::StaticModelComponent(Actor* owner)
	: IComponent(owner) 
{
}

void HEIN::StaticModelComponent::InitializeShaders(ID3D11Device* device)
{
    EnsureDeviceCacheValid(device);

    if (m_vertexShader && m_pixelShader && m_cbMatrices && m_cbLighting) return;

    if (!s_sharedVS || !s_sharedPS || s_sharedVSBytecode.empty())
    {
        bool loadedCso = false;
        std::vector<uint8_t> vsData, psData;
        try
        {
            vsData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"StaticModel_VS.cso").c_str());
            psData = DX::ReadData(AssetRegistry::ResolveShaderPathW(L"StaticModel_PS.cso").c_str());
            loadedCso = true;
        }
        catch (...)
        {
            loadedCso = false;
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
            HRESULT hr = D3DCompileFromFile(L"../External/Engine/Shaders/StaticModel_VS.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "vs_5_0", 0, 0, &vsBlob, &errorBlob);
            if (FAILED(hr))
            {
                hr = D3DCompileFromFile(L"External/Engine/Shaders/StaticModel_VS.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "vs_5_0", 0, 0, &vsBlob, &errorBlob);
            }
            if (FAILED(hr))
            {
                if (errorBlob)
                {
                    OutputDebugStringA((char*)errorBlob->GetBufferPointer());
                }
                return;
            }

            hr = D3DCompileFromFile(L"../External/Engine/Shaders/StaticModel_PS.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", 0, 0, &psBlob, &errorBlob);
            if (FAILED(hr))
            {
                hr = D3DCompileFromFile(L"External/Engine/Shaders/StaticModel_PS.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", "ps_5_0", 0, 0, &psBlob, &errorBlob);
            }
            if (FAILED(hr))
            {
                if (errorBlob)
                {
                    OutputDebugStringA((char*)errorBlob->GetBufferPointer());
                }
                return;
            }

            vsBytecode = vsBlob->GetBufferPointer();
            vsBytecodeSize = vsBlob->GetBufferSize();
            psBytecode = psBlob->GetBufferPointer();
            psBytecodeSize = psBlob->GetBufferSize();
        }

        s_sharedVSBytecode.assign((const uint8_t*)vsBytecode, (const uint8_t*)vsBytecode + vsBytecodeSize);
        device->CreateVertexShader(vsBytecode, vsBytecodeSize, nullptr, s_sharedVS.ReleaseAndGetAddressOf());
        device->CreatePixelShader(psBytecode, psBytecodeSize, nullptr, s_sharedPS.ReleaseAndGetAddressOf());
    }

    if (!s_sharedSampler)
    {
        D3D11_SAMPLER_DESC sampDesc = {};
        sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        device->CreateSamplerState(&sampDesc, s_sharedSampler.ReleaseAndGetAddressOf());
    }

    m_vertexShader = s_sharedVS;
    m_pixelShader = s_sharedPS;
    m_samplerState = s_sharedSampler;

    // Create Constant Buffers
    if (!m_cbMatrices)
    {
        D3D11_BUFFER_DESC cbDesc = {};
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cbDesc.ByteWidth = sizeof(CB_StaticMatrices);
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
}

void HEIN::StaticModelComponent::Initialize(
    GameContext& gameContext, 
    const wchar_t* modelPath,
    const wchar_t* textureDir
)
{
    m_modelPath = modelPath ? modelPath : L"";
    m_textureDir = textureDir ? textureDir : L"";
    
    // Auto-detect texture directory from model path if not specified
    if (m_textureDir.empty() && !m_modelPath.empty())
    {
        std::filesystem::path p(m_modelPath);
        std::wstring parent = p.parent_path().wstring();
        if (!parent.empty())
        {
            m_textureDir = parent + L"/";
        }
    }

    ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
    EnsureDeviceCacheValid(device);
    PruneUnusedCachedTextures();

    std::wstring key = m_modelPath;
    std::shared_ptr<DirectX::Model> cachedModel = s_modelCache[key].lock();

    if (cachedModel != nullptr)
    {
        m_model = cachedModel;
    }
    else
    {
        try
        {
            auto smartFactory = std::dynamic_pointer_cast<SmartEffectFactory>(s_fxFactory);
            if (!smartFactory || smartFactory->GetDevice() != device)
            {
                smartFactory = std::make_shared<SmartEffectFactory>(device);
                s_fxFactory = smartFactory;
            }
            smartFactory->SetDirectory(m_textureDir.empty() ? nullptr : m_textureDir.c_str());

            std::filesystem::path p(m_modelPath);
            std::wstring ext = p.extension().wstring();
            for (auto& c : ext) c = towlower(c);

            if (ext == L".cmo")
            {
                m_model = DirectX::Model::CreateFromCMO(
                    device,
                    m_modelPath.c_str(),
                    *smartFactory,
                    static_cast<DirectX::ModelLoaderFlags>(
                        DirectX::ModelLoader_CounterClockwise |
                        DirectX::ModelLoader_IncludeBones
                    )
                );
            }
            else
            {
                m_model = DirectX::Model::CreateFromSDKMESH(
                    device,
                    m_modelPath.c_str(),
                    *smartFactory,
                    static_cast<DirectX::ModelLoaderFlags>(
                        DirectX::ModelLoader_Clockwise |
                        DirectX::ModelLoader_IncludeBones
                    )
                );
            }
            s_modelCache[key] = m_model;
            m_lastError = "";
        }
        catch (const std::exception& e)
        {
            m_model = nullptr;
            m_lastError = e.what();
        }
    }
    if (m_model == nullptr)
    {
        m_localBounds = DirectX::BoundingSphere(DirectX::SimpleMath::Vector3::Zero, 1.0f);
        ++m_modelVersion;
        return;
    }

    if (!m_model->bones.empty())
    {
        m_drawBones = DirectX::ModelBone::MakeArray(m_model->bones.size());
        m_model->CopyAbsoluteBoneTransformsTo(m_model->bones.size(), m_drawBones.get());
    }
    else
    {
        m_drawBones.reset();
    }
    ++m_modelVersion;

    bool hasValidSphere = false;
    DirectX::BoundingSphere mergedSphere(DirectX::SimpleMath::Vector3::Zero, 1.0f);
    for (const auto& mesh : m_model->meshes)
    {
        if (!mesh) continue;
        DirectX::BoundingSphere s = mesh->boundingSphere;
        if (!std::isnan(s.Center.x) && !std::isnan(s.Radius) && s.Radius > 0.001f)
        {
            if (!m_model->bones.empty() && m_drawBones
                && mesh->boneIndex != DirectX::ModelBone::c_Invalid
                && mesh->boneIndex < m_model->bones.size())
            {
                DirectX::SimpleMath::Matrix boneMat(m_drawBones[mesh->boneIndex]);
                s.Transform(s, boneMat);
            }

            if (!hasValidSphere)
            {
                mergedSphere = s;
                hasValidSphere = true;
            }
            else
            {
                DirectX::BoundingSphere::CreateMerged(mergedSphere, mergedSphere, s);
            }
        }
    }
    m_localBounds = hasValidSphere
        ? mergedSphere
        : DirectX::BoundingSphere(DirectX::SimpleMath::Vector3::Zero, 1.0f);

    InitializeShaders(device);
}

void HEIN::StaticModelComponent::Update(float deltaTime)
{
    m_ghostTime += deltaTime;
}

static DirectX::SimpleMath::Matrix MakeUnshadowedStaticLightVP() noexcept
{
    // Force LightSpacePos outside [0, 1] UV bounds so CalculateShadow returns 1.0 when shadow maps are disabled.
    return DirectX::SimpleMath::Matrix(
        0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f,
        10.0f, 10.0f, 10.0f, 1.0f
    );
}

void HEIN::StaticModelComponent::Draw(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& world,
    const DirectX::SimpleMath::Matrix& view,
    const DirectX::SimpleMath::Matrix& proj
)
{
    if (!m_isVisible || !m_model) return;

    ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
    ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
    DirectX::DX11::CommonStates& states = gameContext.commonStates;

    if (!m_vertexShader || !m_pixelShader || !m_cbMatrices || !m_cbLighting)
    {
        InitializeShaders(device);
    }

    if (!m_vertexShader || !m_pixelShader)
    {
        // Fallback to DirectXTK standard drawing if custom shaders failed to compile
        if (!m_model->bones.empty() && m_drawBones)
        {
            m_model->Draw(context, states, m_model->bones.size(), m_drawBones.get(), world, view, proj);
        }
        else
        {
            m_model->Draw(context, states, world, view, proj);
        }
        return;
    }

    // Update Lighting & Fog Constant Buffer (b1)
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

            if (fogComp)
            {
                cbLight->FogStart = fogComp->m_fogStart;
                cbLight->FogEnd = fogComp->m_fogEnd;
                cbLight->FogColor = fogComp->m_fogColor;
            }
            else
            {
                cbLight->FogStart = 100000.0f;
                cbLight->FogEnd = 200000.0f;
                cbLight->FogColor = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
            }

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
            cbLight->HitFlashColor = DirectX::SimpleMath::Vector4(0.0f, 0.0f, 0.0f, 0.0f);

            context->Unmap(m_cbLighting.Get(), 0);
        }
    }

    // Render each mesh using custom shaders
    for (const auto& mesh : m_model->meshes)
    {
        DirectX::SimpleMath::Matrix meshWorld = world;
        if (!m_model->bones.empty() && m_drawBones && mesh->boneIndex != DirectX::ModelBone::c_Invalid && mesh->boneIndex < m_model->bones.size())
        {
            DirectX::SimpleMath::Matrix boneMat(m_drawBones[mesh->boneIndex]);
            meshWorld = boneMat * world;
        }

        // Update Matrix Buffer (b0) for this mesh
        if (m_cbMatrices)
        {
            D3D11_MAPPED_SUBRESOURCE mapped;
            if (SUCCEEDED(context->Map(m_cbMatrices.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                CB_StaticMatrices* cb = (CB_StaticMatrices*)mapped.pData;
                cb->World = DirectX::XMMatrixTranspose(meshWorld);
                cb->WorldViewProj = DirectX::XMMatrixTranspose(meshWorld * view * proj);
                if (gameContext.shadowSystem)
                {
                    cb->LightViewProj = DirectX::XMMatrixTranspose(gameContext.shadowSystem->GetLightViewProj());
                }
                else
                {
                    cb->LightViewProj = DirectX::XMMatrixTranspose(MakeUnshadowedStaticLightVP());
                }
                context->Unmap(m_cbMatrices.Get(), 0);
            }
        }

        for (const auto& part : mesh->meshParts)
        {
            UINT stride = part->vertexStride;
            UINT offset = 0;
            context->IASetVertexBuffers(0, 1, part->vertexBuffer.GetAddressOf(), &stride, &offset);
            context->IASetIndexBuffer(part->indexBuffer.Get(), part->indexFormat, 0);
            context->IASetPrimitiveTopology(part->primitiveType);

            // Apply the part's effect first so textures (DiffuseMap at t0) are bound
            if (part->effect)
            {
                part->effect->Apply(context);
            }

            // Create input layout for this mesh part if not cached
            Microsoft::WRL::ComPtr<ID3D11InputLayout>& cachedLayout = m_inputLayouts[part.get()];
            EnsureStaticPartInputLayout(device, *part, cachedLayout);

            if (cachedLayout)
            {
                context->IASetInputLayout(m_inputLayouts[part.get()].Get());
                context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
                context->PSSetShader(m_pixelShader.Get(), nullptr, 0);
                context->VSSetConstantBuffers(0, 1, m_cbMatrices.GetAddressOf());
                context->PSSetConstantBuffers(1, 1, m_cbLighting.GetAddressOf());

                ID3D11SamplerState* samplers[] = { m_samplerState.Get() };
                context->PSSetSamplers(0, 1, samplers);

                if (gameContext.shadowSystem)
                {
                    ID3D11ShaderResourceView* shadowSRV = gameContext.shadowSystem->GetShadowMapSRV();
                    context->PSSetShaderResources(4, 1, &shadowSRV);

                    ID3D11SamplerState* shadowSampler = gameContext.shadowSystem->GetShadowSampler();
                    context->PSSetSamplers(1, 1, &shadowSampler);
                }

                bool isGhost = m_isGhostMode;
                context->RSSetState(gameContext.commonStates.CullNone());
                if (isGhost)
                {
                    context->OMSetDepthStencilState(gameContext.commonStates.DepthRead(), 0);
                    context->OMSetBlendState(gameContext.commonStates.AlphaBlend(), nullptr, 0xFFFFFFFF);
                }
                else
                {
                    const bool useDepthEqual = (gameContext.postProcessSystem != nullptr && !gameContext.isSceneViewPass && m_enableDepthPrepass && !part->isAlpha);
                    ID3D11DepthStencilState* targetDSS = useDepthEqual
                        ? gameContext.postProcessSystem->GetDepthEqualReadOnlyDSS()
                        : gameContext.commonStates.DepthDefault();
                    context->OMSetDepthStencilState(targetDSS, 0);
                    context->OMSetBlendState(part->isAlpha ? gameContext.commonStates.AlphaBlend() : gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
                }

                context->DrawIndexed(part->indexCount, part->startIndex, part->vertexOffset);
            }
            else
            {
                // Fallback to basic part draw if layout creation failed
                bool isGhost = m_isGhostMode;
                context->RSSetState(gameContext.commonStates.CullNone());
                if (isGhost)
                {
                    context->OMSetDepthStencilState(gameContext.commonStates.DepthRead(), 0);
                    context->OMSetBlendState(gameContext.commonStates.AlphaBlend(), nullptr, 0xFFFFFFFF);
                }
                else
                {
                    const bool useDepthEqual = (gameContext.postProcessSystem != nullptr && !gameContext.isSceneViewPass && m_enableDepthPrepass && !part->isAlpha);
                    ID3D11DepthStencilState* targetDSS = useDepthEqual
                        ? gameContext.postProcessSystem->GetDepthEqualReadOnlyDSS()
                        : gameContext.commonStates.DepthDefault();
                    context->OMSetDepthStencilState(targetDSS, 0);
                    context->OMSetBlendState(part->isAlpha ? gameContext.commonStates.AlphaBlend() : gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
                }
                context->DrawIndexed(part->indexCount, part->startIndex, part->vertexOffset);
            }
        }
    }

    // Restore default pipeline states
    context->RSSetState(gameContext.commonStates.CullCounterClockwise());
    const bool useDepthEqual = (gameContext.postProcessSystem != nullptr && !gameContext.isSceneViewPass && m_enableDepthPrepass);
    ID3D11DepthStencilState* restoreDSS = useDepthEqual
        ? gameContext.postProcessSystem->GetDepthEqualReadOnlyDSS()
        : gameContext.commonStates.DepthDefault();
    context->OMSetDepthStencilState(restoreDSS, 0);
    context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

    // Unbind shadow SRV to avoid D3D11 resource hazards when shadow depth is written next frame
    if (gameContext.shadowSystem)
    {
        ID3D11ShaderResourceView* nullSRV = nullptr;
        context->PSSetShaderResources(4, 1, &nullSRV);
    }
}

void HEIN::StaticModelComponent::DrawShadow(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& lightViewProj
)
{
    bool isGhost = m_isGhostMode;
    if (!m_isVisible || !m_model || !m_castShadows || isGhost) return;

    ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
    DirectX::DX11::CommonStates& states = gameContext.commonStates;

    DirectX::SimpleMath::Matrix world = m_owner->GetComponent<TransformComponent>()->GetWorldMatrix();
    DirectX::SimpleMath::Matrix view = DirectX::SimpleMath::Matrix::Identity;

    // Shadow depth rendering: substitute projection matrix with lightViewProj.
    // The DirectXTK effects render against the bound shadow depth-stencil view.
    // Pipeline color outputs are discarded, preserving depth information in the shadow buffer.
    
    // DirectXTK model draw calls configure internal rasterizer and blend states.
    
    if (!m_model->bones.empty() && m_drawBones)
    {
        m_model->Draw(context, states, m_model->bones.size(), m_drawBones.get(), world, view, lightViewProj);
    }
    else
    {
        m_model->Draw(context, states, world, view, lightViewProj);
    }
    
    // Restore states for shadow mapping if DirectXTK modified them
    context->RSSetState(gameContext.commonStates.CullNone());
    context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
    context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
}

void HEIN::StaticModelComponent::DrawDepthOnly(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& world,
    const DirectX::SimpleMath::Matrix& view,
    const DirectX::SimpleMath::Matrix& proj
)
{
    if (!m_isVisible || !m_model || !m_enableDepthPrepass) return;

    ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
    ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
    if (!device || !context) return;

    if (!m_vertexShader || !m_cbMatrices)
    {
        InitializeShaders(device);
    }
    if (!m_vertexShader || !m_cbMatrices) return;

    context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
    context->PSSetShader(nullptr, nullptr, 0);
    context->RSSetState(gameContext.commonStates.CullNone());
    ID3D11DepthStencilState* prepassDSS = (gameContext.postProcessSystem != nullptr)
        ? gameContext.postProcessSystem->GetDepthPrepassDSS()
        : gameContext.commonStates.DepthDefault();
    context->OMSetDepthStencilState(prepassDSS, 0);
    context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

    size_t meshCount = m_model->meshes.size();
    for (size_t i = 0; i < meshCount; ++i)
    {
        const auto& mesh = m_model->meshes[i];
        if (!mesh) continue;

        DirectX::SimpleMath::Matrix meshWorld = world;
        if (!m_model->bones.empty() && m_drawBones && mesh->boneIndex != DirectX::ModelBone::c_Invalid && mesh->boneIndex < m_model->bones.size())
        {
            DirectX::SimpleMath::Matrix boneMat(m_drawBones[mesh->boneIndex]);
            meshWorld = boneMat * world;
        }

        D3D11_MAPPED_SUBRESOURCE mapped;
        if (SUCCEEDED(context->Map(m_cbMatrices.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            CB_StaticMatrices* cb = (CB_StaticMatrices*)mapped.pData;
            cb->World = DirectX::XMMatrixTranspose(meshWorld);
            cb->WorldViewProj = DirectX::XMMatrixTranspose(meshWorld * view * proj);
            cb->LightViewProj = DirectX::XMMatrixIdentity();
            context->Unmap(m_cbMatrices.Get(), 0);
        }

        context->VSSetConstantBuffers(0, 1, m_cbMatrices.GetAddressOf());

        for (const auto& part : mesh->meshParts)
        {
            if (part->isAlpha) continue;

            Microsoft::WRL::ComPtr<ID3D11InputLayout>& cachedLayout = m_inputLayouts[part.get()];
            EnsureStaticPartInputLayout(device, *part, cachedLayout);
            if (!cachedLayout) continue;

            UINT stride = part->vertexStride;
            UINT offset = 0;
            context->IASetVertexBuffers(0, 1, part->vertexBuffer.GetAddressOf(), &stride, &offset);
            context->IASetIndexBuffer(part->indexBuffer.Get(), part->indexFormat, 0);
            context->IASetPrimitiveTopology(part->primitiveType);
            context->IASetInputLayout(cachedLayout.Get());

            context->DrawIndexed(part->indexCount, part->startIndex, part->vertexOffset);
        }
    }

    context->RSSetState(gameContext.commonStates.CullCounterClockwise());
}

DirectX::SimpleMath::Vector3 HEIN::StaticModelComponent::GetBoneWorldPosition(
    const wchar_t* boneName, 
    const DirectX::SimpleMath::Matrix& actorWorldMatrix
)
{
    if (!m_model || m_model->bones.empty() || !m_drawBones) return DirectX::SimpleMath::Vector3::Zero;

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

DirectX::SimpleMath::Vector3 HEIN::StaticModelComponent::GetBoneWorldPosition(
    const int boneNum, 
    const DirectX::SimpleMath::Matrix& actorWorldMatrix
)
{
    if (!m_model || m_model->bones.empty() || !m_drawBones) return DirectX::SimpleMath::Vector3::Zero;

    if (boneNum < 0 || static_cast<size_t>(boneNum) >= m_model->bones.size())
    {
        return DirectX::SimpleMath::Vector3::Zero;
    }

    DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[boneNum];
    DirectX::SimpleMath::Matrix finalWorldMatrix = boneMatrix * actorWorldMatrix;

    return finalWorldMatrix.Translation();
}

DirectX::SimpleMath::Matrix HEIN::StaticModelComponent::GetBoneWorldMatrix(
    const wchar_t* boneName, 
    const DirectX::SimpleMath::Matrix& actorWorldMatrix
)
{
    if (!m_model || m_model->bones.empty() || !m_drawBones) return DirectX::SimpleMath::Matrix::Identity;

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

DirectX::SimpleMath::Matrix HEIN::StaticModelComponent::GetBoneWorldMatrix(
    const int boneNum, 
    const DirectX::SimpleMath::Matrix& actorWorldMatrix
)
{
    if (!m_model || m_model->bones.empty() || !m_drawBones) return DirectX::SimpleMath::Matrix::Identity;

    if (boneNum < 0 || static_cast<size_t>(boneNum) >= m_model->bones.size())
    {
        return DirectX::SimpleMath::Matrix::Identity;
    }
    DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[boneNum];
    DirectX::SimpleMath::Matrix finalWorldMatrix = boneMatrix * actorWorldMatrix;

    return finalWorldMatrix;
}

int HEIN::StaticModelComponent::GetBoneIndex(const std::wstring boneName)
{
    return FindPoseBoneIndex(boneName);
}

std::string HEIN::StaticModelComponent::GetPoseBoneName(int index) const
{
    if (!m_model || index < 0 || static_cast<size_t>(index) >= m_model->bones.size())
    {
        return "Unknown";
    }
    return StringUtils::ToString(m_model->bones[index].name);
}

int HEIN::StaticModelComponent::FindPoseBoneIndex(const std::wstring& boneName) const
{
    if (!m_model || boneName.empty()) return -1;
    for (size_t i = 0; i < m_model->bones.size(); i++)
    {
        if (_wcsicmp(m_model->bones[i].name.c_str(), boneName.c_str()) == 0)
        {
            return static_cast<int>(i);
        }
    }
    for (size_t i = 0; i < m_model->bones.size(); i++)
    {
        if (m_model->bones[i].name.find(boneName) != std::wstring::npos)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

DirectX::SimpleMath::Vector3 HEIN::StaticModelComponent::GetPoseBoneWorldPosition(
    int boneIndex,
    const DirectX::SimpleMath::Matrix& actorWorld
) const
{
    if (!m_model || m_model->bones.empty() || !m_drawBones) return DirectX::SimpleMath::Vector3::Zero;
    if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= m_model->bones.size())
    {
        return DirectX::SimpleMath::Vector3::Zero;
    }
    const DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[boneIndex];
    const DirectX::SimpleMath::Matrix finalWorldMatrix = boneMatrix * actorWorld;
    return finalWorldMatrix.Translation();
}

DirectX::SimpleMath::Matrix HEIN::StaticModelComponent::GetPoseBoneWorldMatrix(
    int boneIndex,
    const DirectX::SimpleMath::Matrix& actorWorld
) const
{
    if (!m_model || m_model->bones.empty() || !m_drawBones) return DirectX::SimpleMath::Matrix::Identity;
    if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= m_model->bones.size())
    {
        return DirectX::SimpleMath::Matrix::Identity;
    }
    const DirectX::SimpleMath::Matrix boneMatrix = m_drawBones[boneIndex];
    return boneMatrix * actorWorld;
}

DirectX::BoundingBox HEIN::StaticModelComponent::GetBoundingBox() const
{
    DirectX::BoundingBox totalBox;
    bool hasValidMeshBox = false;

    if (m_model != nullptr && !m_model->meshes.empty())
    {
        for (size_t i = 0; i < m_model->meshes.size(); i++) 
        {
            const auto& b = m_model->meshes[i]->boundingBox;
            if (!std::isnan(b.Center.x) && !std::isnan(b.Extents.x) &&
                b.Extents.x > 0.001f && b.Extents.y > 0.001f && b.Extents.z > 0.001f)
            {
                if (!hasValidMeshBox)
                {
                    totalBox = b;
                    hasValidMeshBox = true;
                }
                else
                {
                    DirectX::BoundingBox::CreateMerged(totalBox, totalBox, b);
                }
            }
        }
    }

    if (!hasValidMeshBox || (totalBox.Extents.x <= 1.0f && totalBox.Extents.y <= 1.0f && totalBox.Extents.z <= 1.0f))
    {
        totalBox.Center = DirectX::SimpleMath::Vector3(0.0f, 0.0f, 0.0f);
        totalBox.Extents = DirectX::SimpleMath::Vector3(5000.0f, 2000.0f, 5000.0f);
    }

    return totalBox;
}

DirectX::BoundingSphere HEIN::StaticModelComponent::GetBoundingSphere() const
{
    return m_localBounds;
}

#if HEIN_WITH_EDITOR
void HEIN::StaticModelComponent::OnInspectorGUI(GameContext& gameContext)
{
    if (ImGui::CollapsingHeader("Static Model Component", ImGuiTreeNodeFlags_DefaultOpen))
    {
        HWND windowHandle = gameContext.deviceResources.GetWindow();
        if (!m_lastError.empty()) ImGui::TextColored(ImVec4(1, 0, 0, 1), "%s", m_lastError.c_str());
        ImGui::Checkbox("Visible", &m_isVisible);
        ImGui::SameLine();
        ImGui::Checkbox("Cast Shadow", &m_castShadows);

        // Drag-and-drop or search-pick any Static/Skinned mesh directly from AssetRegistry.
        if (AssetPickerWidget::DrawAssetSlotW("Model Asset", m_modelPath, AssetType::StaticMesh, gameContext, nullptr, true))
        {
            m_needsReload = true;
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

        // Texture Dir Editor (Optional)
        std::string texDirStr = StringUtils::ToString(m_textureDir);
        if (ImGui::InputText("Texture Dir (Optional)", &texDirStr))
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
        m_inputLayouts.clear();
        Initialize(gameContext, m_modelPath.c_str(), m_textureDir.empty() ? nullptr : m_textureDir.c_str());
    }
}
#else
void HEIN::StaticModelComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

nlohmann::json HEIN::StaticModelComponent::Serialize()
{
    nlohmann::json data = IComponent::Serialize();
    data["ModelPath"] = StringUtils::ToString(m_modelPath);
    data["TextureDir"] = StringUtils::ToString(m_textureDir);
    data["CastShadows"] = m_castShadows;
    return data;
}

void HEIN::StaticModelComponent::Deserialize(const nlohmann::json& data)
{
    IComponent::Deserialize(data);
    if (data.contains("ModelPath"))
    {
        m_modelPath = StringUtils::ToWString(data["ModelPath"].get<std::string>());
    }
    if (data.contains("TextureDir"))
    {
        m_textureDir = StringUtils::ToWString(data["TextureDir"].get<std::string>());
    }
    if (data.contains("CastShadows"))
    {
        m_castShadows = data["CastShadows"];
    }
}

void HEIN::StaticModelComponent::InitializeAfterDeserialize(GameContext& gameContext)
{
    if (!m_modelPath.empty())
    {
        if (m_textureDir.empty())
        {
            std::filesystem::path p(m_modelPath);
            std::wstring parent = p.parent_path().wstring();
            if (!parent.empty())
            {
                m_textureDir = parent + L"/";
            }
        }
        
        Initialize(gameContext, m_modelPath.c_str(), m_textureDir.empty() ? nullptr : m_textureDir.c_str());
    }
}
