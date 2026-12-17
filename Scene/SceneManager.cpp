#include "pch.h"
#include "SceneManager.h"
#include "Assets/AssetRegistry.h"
#include "Message/Messenger.h"
#include "Components/SkinnedModelComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/UIComponent.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <malloc.h>

namespace HEIN
{
    static void FlushSceneMessengerDelayedMessages()
    {
        if (Messenger* messenger = Messenger::GetInstance())
        {
            messenger->ClearDelayedMessages();
        }
    }

    static void ResetSceneMessenger()
    {
        if (Messenger* messenger = Messenger::GetInstance())
        {
            messenger->Reset();
        }
    }

    static std::string GetTransitionConfigWritePath()
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::string target = AssetRegistry::ResolveWritePath("Resources/Data/SceneTransition.json");
        fs::create_directories(fs::path(target).parent_path(), ec);
        return target;
    }

    SceneManager::SceneManager()
        : m_transitionPhase(TransitionPhase::None)
        , m_transitionAlpha(0.0f)
        , m_loadingProgress(0.0f)
        , m_isPreviewOnly(false)
        , m_hasInitialBooted(false)
    {
        LoadTransitionConfig();
    }

    SceneManager::~SceneManager()
    {
        ClearAllScenes(nullptr);
    }


    void SceneManager::EnsureWhiteTexture(ID3D11Device* device)
    {
        if (m_whiteTextureSRV || !device) return;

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
            device->CreateShaderResourceView(tex.Get(), nullptr, m_whiteTextureSRV.ReleaseAndGetAddressOf());
        }
    }

    void SceneManager::EnsureFont(ID3D11Device* device)
    {
        if (!device) return;

        // If active font path does not exist on disk, remove path keeping
        if (!m_currentTransitionDesc.spriteFontPath.empty() && !UIComponent::DoesFontExist(m_currentTransitionDesc.spriteFontPath))
        {
            m_currentTransitionDesc.spriteFontPath = L"";
            m_defaultTransitionDesc.spriteFontPath = L"";
            m_loadedFontPath = L"";
            m_spriteFont.reset();
        }

        const std::wstring& desiredPath = m_currentTransitionDesc.spriteFontPath;
        if (m_spriteFont && m_loadedFontPath == desiredPath && !desiredPath.empty())
        {
            return;
        }

        if (!desiredPath.empty())
        {
            m_spriteFont = UIComponent::GetOrCreateFont(device, desiredPath);
            if (m_spriteFont)
            {
                m_loadedFontPath = desiredPath;
                return;
            }
            else
            {
                m_currentTransitionDesc.spriteFontPath = L"";
                m_defaultTransitionDesc.spriteFontPath = L"";
            }
        }

        // Fallback candidate fonts from discovered font assets on disk
        const auto fontCandidates = UIComponent::GetDiscoveredFontPaths();
        for (const auto& candidate : fontCandidates)
        {
            m_spriteFont = UIComponent::GetOrCreateFont(device, candidate);
            if (m_spriteFont)
            {
                m_loadedFontPath = candidate;
                break;
            }
        }
    }

    void SceneManager::LoadFont(ID3D11Device* device, const std::wstring& path)
    {
        if (path.empty() || !UIComponent::DoesFontExist(path))
        {
            m_currentTransitionDesc.spriteFontPath = L"";
            m_loadedFontPath = L"";
            m_spriteFont.reset();
            return;
        }

        m_currentTransitionDesc.spriteFontPath = path;
        m_loadedFontPath = path;
        if (!device)
        {
            m_spriteFont.reset();
            return;
        }
        m_spriteFont = UIComponent::GetOrCreateFont(device, path);
        if (!m_spriteFont)
        {
            m_currentTransitionDesc.spriteFontPath = L"";
        }
    }

    void SceneManager::SetSpriteFontPath(const std::wstring& path, ID3D11Device* device)
    {
        if (path.empty() || !UIComponent::DoesFontExist(path))
        {
            m_defaultTransitionDesc.spriteFontPath = L"";
            m_currentTransitionDesc.spriteFontPath = L"";
            m_loadedFontPath = L"";
            m_spriteFont.reset();
            return;
        }

        m_defaultTransitionDesc.spriteFontPath = path;
        m_currentTransitionDesc.spriteFontPath = path;
        if (device)
        {
            LoadFont(device, path);
        }
        else
        {
            m_loadedFontPath = path;
            m_spriteFont.reset();
        }
    }

    const std::wstring& SceneManager::GetSpriteFontPath() const
    {
        return m_currentTransitionDesc.spriteFontPath;
    }

    void SceneManager::EnsureTransitionTexture(ID3D11Device* device, const std::wstring& path)
    {
        if (path.empty() || !device) return;
        if (m_transitionTextureSRV && m_loadedTexturePath == path) return;

        m_transitionTextureSRV.Reset();
        m_loadedTexturePath = path;
        m_textureDimensions = DirectX::SimpleMath::Vector2(0.0f, 0.0f);

        const std::wstring resolvedPath = AssetRegistry::ResolvePathW(path);
        Microsoft::WRL::ComPtr<ID3D11Resource> res;
        HRESULT hr = DirectX::CreateDDSTextureFromFile(device, resolvedPath.c_str(), res.ReleaseAndGetAddressOf(), m_transitionTextureSRV.ReleaseAndGetAddressOf());
        if (FAILED(hr) && resolvedPath != path)
        {
            hr = DirectX::CreateDDSTextureFromFile(device, path.c_str(), res.ReleaseAndGetAddressOf(), m_transitionTextureSRV.ReleaseAndGetAddressOf());
        }

        if (SUCCEEDED(hr) && res)
        {
            Microsoft::WRL::ComPtr<ID3D11Texture2D> tex2D;
            if (SUCCEEDED(res.As(&tex2D)))
            {
                D3D11_TEXTURE2D_DESC desc;
                tex2D->GetDesc(&desc);
                m_textureDimensions = DirectX::SimpleMath::Vector2(static_cast<float>(desc.Width), static_cast<float>(desc.Height));
            }
        }
    }

    void SceneManager::EnsureCustomTexture(ID3D11Device* device, const std::wstring& path, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& srv, std::wstring& loadedPath)
    {
        if (path.empty() || !device) return;
        if (srv && loadedPath == path) return;

        srv.Reset();
        loadedPath = path;

        const std::wstring resolvedPath = AssetRegistry::ResolvePathW(path);
        HRESULT hr = DirectX::CreateDDSTextureFromFile(device, resolvedPath.c_str(), nullptr, srv.ReleaseAndGetAddressOf());
        if (FAILED(hr) && resolvedPath != path)
        {
            DirectX::CreateDDSTextureFromFile(device, path.c_str(), nullptr, srv.ReleaseAndGetAddressOf());
        }
    }

    void SceneManager::LoadScene(const std::string& sceneName, LoadSceneMode mode)
    {
        // Initial boot without transition if no active scene has loaded yet
        if (!m_hasInitialBooted && m_activeScenes.empty())
        {
            m_hasInitialBooted = true;
            m_transitionPhase = TransitionPhase::None;
            m_transitionAlpha = 0.0f;
            m_loadingProgress = 0.0f;
            m_isPreviewOnly = false;
            m_pendingLoads.push_back({ sceneName, mode });
            return;
        }

        LoadScene(sceneName, m_defaultTransitionDesc);
    }

    void SceneManager::LoadScene(const std::string& sceneName, const SceneTransitionDesc& desc)
    {
        // Initial boot check: load immediately without fading out if no active scene exists
        if (!m_hasInitialBooted && m_activeScenes.empty())
        {
            m_hasInitialBooted = true;
            m_transitionPhase = TransitionPhase::None;
            m_transitionAlpha = 0.0f;
            m_loadingProgress = 0.0f;
            m_isPreviewOnly = false;
            m_pendingLoads.push_back({ sceneName, LoadSceneMode::Single });
            return;
        }

        m_hasInitialBooted = true;
        m_pendingTargetScene = sceneName;
        m_pendingTargetMode = LoadSceneMode::Single;
        m_currentTransitionDesc = desc;
        m_isPreviewOnly = false;
        m_isTransitionPaused = false;
        m_transitionPhase = TransitionPhase::FadeOut;
        m_transitionTimer = 0.0f;
        m_transitionAlpha = 0.0f;
        m_animTimer = 0.0f;
        m_loadingProgress = 0.0f;
        m_needlePulseTimer = 0.0f;
        m_hasSwappedScenes = false;
        m_loadingCoverFrames = 0;

        if (!m_currentTransitionDesc.tips.empty())
        {
            m_activeTipIndex = rand() % m_currentTransitionDesc.tips.size();
        }
    }

    void SceneManager::PreviewTransition(const SceneTransitionDesc& desc)
    {
        m_pendingTargetScene.clear();
        m_currentTransitionDesc = desc;
        m_isPreviewOnly = true;
        m_isTransitionPaused = false;
        m_transitionPhase = TransitionPhase::FadeOut;
        m_transitionTimer = 0.0f;
        m_transitionAlpha = 0.0f;
        m_animTimer = 0.0f;
        m_loadingProgress = 0.0f;
        m_needlePulseTimer = 0.0f;
        m_hasSwappedScenes = false;
        m_loadingCoverFrames = 0;

        if (!m_currentTransitionDesc.tips.empty())
        {
            m_activeTipIndex = rand() % m_currentTransitionDesc.tips.size();
        }
    }

    void SceneManager::StartPausedPreview(const SceneTransitionDesc& desc)
    {
        m_pendingTargetScene.clear();
        m_currentTransitionDesc = desc;
        m_isPreviewOnly = true;
        m_isTransitionPaused = true;
        m_transitionPhase = TransitionPhase::LoadingSwitch;
        m_transitionTimer = desc.minLoadingHoldDuration * 0.65f;
        m_transitionAlpha = 1.0f;
        m_animTimer = 0.0f;
        m_loadingProgress = 0.65f;
        m_needlePulseTimer = 0.0f;
        m_hasSwappedScenes = true;
        m_loadingCoverFrames = 2;

        if (!m_currentTransitionDesc.tips.empty() && m_activeTipIndex >= m_currentTransitionDesc.tips.size())
        {
            m_activeTipIndex = 0;
        }
    }

    void SceneManager::StopTransitionPreview()
    {
        m_transitionAlpha = 0.0f;
        m_loadingProgress = 0.0f;
        m_transitionPhase = TransitionPhase::None;
        m_transitionTimer = 0.0f;
        m_isPreviewOnly = false;
        m_isTransitionPaused = false;
        m_pendingTargetScene.clear();
    }

    void SceneManager::UnloadScene(const std::string& sceneName)
    {
        m_pendingUnloads.push_back(sceneName);
    }

    void SceneManager::ClearAllScenes(GameContext* context)
    {
        m_pendingLoads.clear();
        m_pendingUnloads.clear();

        for (auto& active : m_activeScenes)
        {
            if (active.instance)
            {
                if (context)
                {
                    active.instance->OnExit(*context);
                }
            }
        }
        m_activeScenes.clear();
        ResetSceneMessenger();

        StaticModelComponent::PruneModelCache();
        SkinnedModelComponent::PruneModelCache();
        HEIN::PruneSharedTextureCache();
    }

    bool SceneManager::LoadTransitionConfig(const std::string& path)
    {
        const std::string resolvedPrimary = AssetRegistry::ResolvePath(path);
        const std::string resolvedDefault = AssetRegistry::ResolvePath("Resources/Data/SceneTransition.json");
        std::ifstream file(resolvedPrimary);
        if (!file.is_open() && resolvedDefault != resolvedPrimary)
        {
            file.open(resolvedDefault);
        }
        if (!file.is_open()) return false;

        try
        {
            nlohmann::json j;
            file >> j;

            if (j.contains("TexturePath"))
            {
                m_defaultTransitionDesc.texturePath = HEIN::StringUtils::ToWString(j["TexturePath"].get<std::string>());
            }
            if (j.contains("FadeOutDuration")) m_defaultTransitionDesc.fadeOutDuration = j["FadeOutDuration"].get<float>();
            if (j.contains("MinLoadingHoldDuration"))
            {
                m_defaultTransitionDesc.minLoadingHoldDuration = j["MinLoadingHoldDuration"].get<float>();
                m_defaultTransitionDesc.holdDuration = m_defaultTransitionDesc.minLoadingHoldDuration;
            }
            else if (j.contains("HoldDuration"))
            {
                m_defaultTransitionDesc.holdDuration = j["HoldDuration"].get<float>();
                m_defaultTransitionDesc.minLoadingHoldDuration = m_defaultTransitionDesc.holdDuration;
            }
            if (j.contains("FadeInDuration")) m_defaultTransitionDesc.fadeInDuration = j["FadeInDuration"].get<float>();
            if (j.contains("TintColor") && j["TintColor"].is_array() && j["TintColor"].size() >= 4)
            {
                m_defaultTransitionDesc.tintColor = DirectX::SimpleMath::Vector4(
                    j["TintColor"][0].get<float>(),
                    j["TintColor"][1].get<float>(),
                    j["TintColor"][2].get<float>(),
                    j["TintColor"][3].get<float>()
                );
            }
            if (j.contains("Columns")) m_defaultTransitionDesc.columns = j["Columns"].get<int>();
            if (j.contains("Rows")) m_defaultTransitionDesc.rows = j["Rows"].get<int>();
            if (j.contains("TotalFrames")) m_defaultTransitionDesc.totalFrames = j["TotalFrames"].get<int>();
            if (j.contains("Fps")) m_defaultTransitionDesc.fps = j["Fps"].get<float>();
            if (j.contains("LoopAnimation")) m_defaultTransitionDesc.loopAnimation = j["LoopAnimation"].get<bool>();

            // Loading Bar
            if (j.contains("ShowLoadingBar")) m_defaultTransitionDesc.showLoadingBar = j["ShowLoadingBar"].get<bool>();
            if (j.contains("BarOrientation")) m_defaultTransitionDesc.barOrientation = static_cast<LoadingBarOrientation>(j["BarOrientation"].get<int>());
            if (j.contains("BarStyle")) m_defaultTransitionDesc.barStyle = static_cast<LoadingBarStyle>(j["BarStyle"].get<int>());
            if (j.contains("BarNormalizedPos") && j["BarNormalizedPos"].is_array() && j["BarNormalizedPos"].size() >= 2)
            {
                m_defaultTransitionDesc.barNormalizedPos = DirectX::SimpleMath::Vector2(
                    j["BarNormalizedPos"][0].get<float>(),
                    j["BarNormalizedPos"][1].get<float>()
                );
            }
            if (j.contains("BarLength")) m_defaultTransitionDesc.barLength = j["BarLength"].get<float>();
            if (j.contains("BarThickness")) m_defaultTransitionDesc.barThickness = j["BarThickness"].get<float>();
            if (j.contains("ShowEndCaps")) m_defaultTransitionDesc.showEndCaps = j["ShowEndCaps"].get<bool>();
            if (j.contains("EndCapLength")) m_defaultTransitionDesc.endCapLength = j["EndCapLength"].get<float>();
            if (j.contains("EndCapThickness")) m_defaultTransitionDesc.endCapThickness = j["EndCapThickness"].get<float>();
            if (j.contains("ShowNeedle")) m_defaultTransitionDesc.showNeedle = j["ShowNeedle"].get<bool>();
            if (j.contains("NeedleLength")) m_defaultTransitionDesc.needleLength = j["NeedleLength"].get<float>();
            if (j.contains("NeedleThickness")) m_defaultTransitionDesc.needleThickness = j["NeedleThickness"].get<float>();
            if (j.contains("NeedlePulseSpeed")) m_defaultTransitionDesc.needlePulseSpeed = j["NeedlePulseSpeed"].get<float>();
            if (j.contains("SegmentCount")) m_defaultTransitionDesc.segmentCount = j["SegmentCount"].get<int>();
            if (j.contains("ShowPercentageText")) m_defaultTransitionDesc.showPercentageText = j["ShowPercentageText"].get<bool>();

            if (j.contains("BarTrackColor") && j["BarTrackColor"].is_array() && j["BarTrackColor"].size() >= 4)
            {
                m_defaultTransitionDesc.barTrackColor = DirectX::SimpleMath::Vector4(
                    j["BarTrackColor"][0].get<float>(),
                    j["BarTrackColor"][1].get<float>(),
                    j["BarTrackColor"][2].get<float>(),
                    j["BarTrackColor"][3].get<float>()
                );
            }
            if (j.contains("BarFillColor") && j["BarFillColor"].is_array() && j["BarFillColor"].size() >= 4)
            {
                m_defaultTransitionDesc.barFillColor = DirectX::SimpleMath::Vector4(
                    j["BarFillColor"][0].get<float>(),
                    j["BarFillColor"][1].get<float>(),
                    j["BarFillColor"][2].get<float>(),
                    j["BarFillColor"][3].get<float>()
                );
            }
            if (j.contains("BarNeedleColor") && j["BarNeedleColor"].is_array() && j["BarNeedleColor"].size() >= 4)
            {
                m_defaultTransitionDesc.barNeedleColor = DirectX::SimpleMath::Vector4(
                    j["BarNeedleColor"][0].get<float>(),
                    j["BarNeedleColor"][1].get<float>(),
                    j["BarNeedleColor"][2].get<float>(),
                    j["BarNeedleColor"][3].get<float>()
                );
            }

            if (j.contains("BarTrackTexturePath"))
            {
                m_defaultTransitionDesc.barTrackTexturePath = HEIN::StringUtils::ToWString(j["BarTrackTexturePath"].get<std::string>());
            }
            if (j.contains("BarFillTexturePath"))
            {
                m_defaultTransitionDesc.barFillTexturePath = HEIN::StringUtils::ToWString(j["BarFillTexturePath"].get<std::string>());
            }
            if (j.contains("BarNeedleTexturePath"))
            {
                m_defaultTransitionDesc.barNeedleTexturePath = HEIN::StringUtils::ToWString(j["BarNeedleTexturePath"].get<std::string>());
            }
            if (j.contains("SpriteFontPath"))
            {
                m_defaultTransitionDesc.spriteFontPath = HEIN::StringUtils::ToWString(j["SpriteFontPath"].get<std::string>());
                if (!m_defaultTransitionDesc.spriteFontPath.empty() && !UIComponent::DoesFontExist(m_defaultTransitionDesc.spriteFontPath))
                {
                    m_defaultTransitionDesc.spriteFontPath = L"";
                }
            }
            if (j.contains("FontSize")) m_defaultTransitionDesc.fontSize = j["FontSize"].get<float>();
            if (j.contains("TitleFontSize")) m_defaultTransitionDesc.titleFontSize = j["TitleFontSize"].get<float>();
            if (j.contains("DescFontSize")) m_defaultTransitionDesc.descFontSize = j["DescFontSize"].get<float>();
            if (j.contains("PercentageFontSize")) m_defaultTransitionDesc.percentageFontSize = j["PercentageFontSize"].get<float>();

            // Lore / Tips
            if (j.contains("ShowTips")) m_defaultTransitionDesc.showTips = j["ShowTips"].get<bool>();
            if (j.contains("TipNormalizedPos") && j["TipNormalizedPos"].is_array() && j["TipNormalizedPos"].size() >= 2)
            {
                m_defaultTransitionDesc.tipNormalizedPos = DirectX::SimpleMath::Vector2(
                    j["TipNormalizedPos"][0].get<float>(),
                    j["TipNormalizedPos"][1].get<float>()
                );
            }
            if (j.contains("TipTitleOffset") && j["TipTitleOffset"].is_array() && j["TipTitleOffset"].size() >= 2)
            {
                m_defaultTransitionDesc.tipTitleOffset = DirectX::SimpleMath::Vector2(
                    j["TipTitleOffset"][0].get<float>(),
                    j["TipTitleOffset"][1].get<float>()
                );
            }
            if (j.contains("TipDescOffset") && j["TipDescOffset"].is_array() && j["TipDescOffset"].size() >= 2)
            {
                m_defaultTransitionDesc.tipDescOffset = DirectX::SimpleMath::Vector2(
                    j["TipDescOffset"][0].get<float>(),
                    j["TipDescOffset"][1].get<float>()
                );
            }
            if (j.contains("ShowTipLine")) m_defaultTransitionDesc.showTipLine = j["ShowTipLine"].get<bool>();
            if (j.contains("TipLineOffset") && j["TipLineOffset"].is_array() && j["TipLineOffset"].size() >= 2)
            {
                m_defaultTransitionDesc.tipLineOffset = DirectX::SimpleMath::Vector2(
                    j["TipLineOffset"][0].get<float>(),
                    j["TipLineOffset"][1].get<float>()
                );
            }
            if (j.contains("TipLineLength")) m_defaultTransitionDesc.tipLineLength = j["TipLineLength"].get<float>();
            if (j.contains("TipLineThickness")) m_defaultTransitionDesc.tipLineThickness = j["TipLineThickness"].get<float>();
            if (j.contains("TipTitleColor") && j["TipTitleColor"].is_array() && j["TipTitleColor"].size() >= 4)
            {
                m_defaultTransitionDesc.tipTitleColor = DirectX::SimpleMath::Vector4(
                    j["TipTitleColor"][0].get<float>(),
                    j["TipTitleColor"][1].get<float>(),
                    j["TipTitleColor"][2].get<float>(),
                    j["TipTitleColor"][3].get<float>()
                );
            }
            if (j.contains("TipDescColor") && j["TipDescColor"].is_array() && j["TipDescColor"].size() >= 4)
            {
                m_defaultTransitionDesc.tipDescColor = DirectX::SimpleMath::Vector4(
                    j["TipDescColor"][0].get<float>(),
                    j["TipDescColor"][1].get<float>(),
                    j["TipDescColor"][2].get<float>(),
                    j["TipDescColor"][3].get<float>()
                );
            }
            if (j.contains("TipLineColor") && j["TipLineColor"].is_array() && j["TipLineColor"].size() >= 4)
            {
                m_defaultTransitionDesc.tipLineColor = DirectX::SimpleMath::Vector4(
                    j["TipLineColor"][0].get<float>(),
                    j["TipLineColor"][1].get<float>(),
                    j["TipLineColor"][2].get<float>(),
                    j["TipLineColor"][3].get<float>()
                );
            }
            if (j.contains("Tips") && j["Tips"].is_array())
            {
                m_defaultTransitionDesc.tips.clear();
                for (const auto& tipJson : j["Tips"])
                {
                    LoadingTip tip;
                    if (tipJson.contains("title")) tip.title = tipJson["title"].get<std::string>();
                    if (tipJson.contains("description")) tip.description = tipJson["description"].get<std::string>();
                    m_defaultTransitionDesc.tips.push_back(tip);
                }
            }

            return true;
        }
        catch (...)
        {
            return false;
        }
    }

     bool SceneManager::SaveTransitionConfig(const std::string& path) const
    {
        std::string writePath = path;
        if (writePath == "Resources/Data/SceneTransition.json")
        {
            writePath = GetTransitionConfigWritePath();
        }

        try
        {
            nlohmann::json j;
            j["TexturePath"] = HEIN::StringUtils::ToString(m_defaultTransitionDesc.texturePath);
            j["FadeOutDuration"] = m_defaultTransitionDesc.fadeOutDuration;
            j["MinLoadingHoldDuration"] = m_defaultTransitionDesc.minLoadingHoldDuration;
            j["HoldDuration"] = m_defaultTransitionDesc.minLoadingHoldDuration;
            j["FadeInDuration"] = m_defaultTransitionDesc.fadeInDuration;
            j["TintColor"] = {
                m_defaultTransitionDesc.tintColor.x,
                m_defaultTransitionDesc.tintColor.y,
                m_defaultTransitionDesc.tintColor.z,
                m_defaultTransitionDesc.tintColor.w
            };
            j["Columns"] = m_defaultTransitionDesc.columns;
            j["Rows"] = m_defaultTransitionDesc.rows;
            j["TotalFrames"] = m_defaultTransitionDesc.totalFrames;
            j["Fps"] = m_defaultTransitionDesc.fps;
            j["LoopAnimation"] = m_defaultTransitionDesc.loopAnimation;

            j["ShowLoadingBar"] = m_defaultTransitionDesc.showLoadingBar;
            j["BarOrientation"] = static_cast<int>(m_defaultTransitionDesc.barOrientation);
            j["BarStyle"] = static_cast<int>(m_defaultTransitionDesc.barStyle);
            j["BarNormalizedPos"] = { m_defaultTransitionDesc.barNormalizedPos.x, m_defaultTransitionDesc.barNormalizedPos.y };
            j["BarLength"] = m_defaultTransitionDesc.barLength;
            j["BarThickness"] = m_defaultTransitionDesc.barThickness;
            j["ShowEndCaps"] = m_defaultTransitionDesc.showEndCaps;
            j["EndCapLength"] = m_defaultTransitionDesc.endCapLength;
            j["EndCapThickness"] = m_defaultTransitionDesc.endCapThickness;
            j["ShowNeedle"] = m_defaultTransitionDesc.showNeedle;
            j["NeedleLength"] = m_defaultTransitionDesc.needleLength;
            j["NeedleThickness"] = m_defaultTransitionDesc.needleThickness;
            j["NeedlePulseSpeed"] = m_defaultTransitionDesc.needlePulseSpeed;
            j["SegmentCount"] = m_defaultTransitionDesc.segmentCount;
            j["ShowPercentageText"] = m_defaultTransitionDesc.showPercentageText;

            j["BarTrackColor"] = {
                m_defaultTransitionDesc.barTrackColor.x,
                m_defaultTransitionDesc.barTrackColor.y,
                m_defaultTransitionDesc.barTrackColor.z,
                m_defaultTransitionDesc.barTrackColor.w
            };
            j["BarFillColor"] = {
                m_defaultTransitionDesc.barFillColor.x,
                m_defaultTransitionDesc.barFillColor.y,
                m_defaultTransitionDesc.barFillColor.z,
                m_defaultTransitionDesc.barFillColor.w
            };
            j["BarNeedleColor"] = {
                m_defaultTransitionDesc.barNeedleColor.x,
                m_defaultTransitionDesc.barNeedleColor.y,
                m_defaultTransitionDesc.barNeedleColor.z,
                m_defaultTransitionDesc.barNeedleColor.w
            };

            j["BarTrackTexturePath"] = HEIN::StringUtils::ToString(m_defaultTransitionDesc.barTrackTexturePath);
            j["BarFillTexturePath"] = HEIN::StringUtils::ToString(m_defaultTransitionDesc.barFillTexturePath);
            j["BarNeedleTexturePath"] = HEIN::StringUtils::ToString(m_defaultTransitionDesc.barNeedleTexturePath);
            std::wstring fontToSave = m_defaultTransitionDesc.spriteFontPath;
            if (!fontToSave.empty() && !UIComponent::DoesFontExist(fontToSave))
            {
                fontToSave = L"";
            }
            j["SpriteFontPath"] = HEIN::StringUtils::ToString(fontToSave);
            j["FontSize"] = m_defaultTransitionDesc.fontSize;
            j["TitleFontSize"] = m_defaultTransitionDesc.titleFontSize;
            j["DescFontSize"] = m_defaultTransitionDesc.descFontSize;
            j["PercentageFontSize"] = m_defaultTransitionDesc.percentageFontSize;

            j["ShowTips"] = m_defaultTransitionDesc.showTips;
            j["TipNormalizedPos"] = { m_defaultTransitionDesc.tipNormalizedPos.x, m_defaultTransitionDesc.tipNormalizedPos.y };
            j["TipTitleOffset"] = { m_defaultTransitionDesc.tipTitleOffset.x, m_defaultTransitionDesc.tipTitleOffset.y };
            j["TipDescOffset"] = { m_defaultTransitionDesc.tipDescOffset.x, m_defaultTransitionDesc.tipDescOffset.y };
            j["ShowTipLine"] = m_defaultTransitionDesc.showTipLine;
            j["TipLineOffset"] = { m_defaultTransitionDesc.tipLineOffset.x, m_defaultTransitionDesc.tipLineOffset.y };
            j["TipLineLength"] = m_defaultTransitionDesc.tipLineLength;
            j["TipLineThickness"] = m_defaultTransitionDesc.tipLineThickness;
            j["TipTitleColor"] = {
                m_defaultTransitionDesc.tipTitleColor.x,
                m_defaultTransitionDesc.tipTitleColor.y,
                m_defaultTransitionDesc.tipTitleColor.z,
                m_defaultTransitionDesc.tipTitleColor.w
            };
            j["TipDescColor"] = {
                m_defaultTransitionDesc.tipDescColor.x,
                m_defaultTransitionDesc.tipDescColor.y,
                m_defaultTransitionDesc.tipDescColor.z,
                m_defaultTransitionDesc.tipDescColor.w
            };
            j["TipLineColor"] = {
                m_defaultTransitionDesc.tipLineColor.x,
                m_defaultTransitionDesc.tipLineColor.y,
                m_defaultTransitionDesc.tipLineColor.z,
                m_defaultTransitionDesc.tipLineColor.w
            };
            nlohmann::json tipsArr = nlohmann::json::array();
            for (const auto& tip : m_defaultTransitionDesc.tips)
            {
                nlohmann::json t;
                t["title"] = tip.title;
                t["description"] = tip.description;
                tipsArr.push_back(t);
            }
            j["Tips"] = tipsArr;

            std::ofstream out(writePath);
            if (out.is_open())
            {
                out << j.dump(4);
                return true;
            }
        }
        catch (...)
        {
        }
        return false;
    }

    std::unique_ptr<IScene> SceneManager::CreateSceneInstance(const std::string& sceneName) const
    {
        auto it = m_sceneRegistry.find(sceneName);
        if (it != m_sceneRegistry.end())
        {
            return it->second();
        }
        if (m_defaultSceneFactory)
        {
            return m_defaultSceneFactory(sceneName);
        }
        return nullptr;
    }

    std::vector<std::string> SceneManager::GetRegisteredSceneNames() const
    {
        std::vector<std::string> names;
        for (const auto& pair : m_sceneRegistry)
        {
            names.push_back(pair.first);
        }

        // Also discover data-driven JSON scenes under Resources/Data when a default scene factory is configured.
        if (m_defaultSceneFactory)
        {
            const std::string dataDir = AssetRegistry::ResolvePath("Resources/Data");
            std::error_code ec;
            if (std::filesystem::exists(dataDir, ec) && std::filesystem::is_directory(dataDir, ec))
            {
                for (const auto& entry : std::filesystem::directory_iterator(dataDir, ec))
                {
                    if (!entry.is_regular_file(ec) || entry.path().extension() != ".json") continue;
                    const std::string stem = entry.path().stem().string();
                    if (stem.empty()) continue;
                    if (stem.size() >= 8 && stem.compare(stem.size() - 8, 8, "AutoSave") == 0) continue;
                    if (std::find(names.begin(), names.end(), stem) != names.end()) continue;

                    std::ifstream file(entry.path());
                    if (!file.is_open()) continue;
                    try
                    {
                        nlohmann::json doc;
                        file >> doc;
                        if (doc.is_object() && doc.contains("Actors") && doc["Actors"].is_array())
                        {
                            names.push_back(stem);
                        }
                    }
                    catch (...)
                    {
                    }
                }
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    std::string SceneManager::GetCurrentSceneName() const
    {
        if (!m_activeScenes.empty())
        {
            return m_activeScenes[0].name;
        }
        return "";
    }

    void SceneManager::Update(GameContext& context)
    {
        float deltaTime = static_cast<float>(context.timer.GetElapsedSeconds());
        deltaTime = std::fmin(deltaTime, 0.033f); // Clamp loading spike so hold/fade are never skipped

        m_animTimer += deltaTime;
        m_needlePulseTimer += deltaTime;

        // While transitioning and alpha > 0.05f, suppress in-game UI so HUD labels never bleed through
        if (IsTransitioning() && m_transitionAlpha > 0.05f)
        {
            context.showUI = false;
        }
        else
        {
            context.showUI = true;
        }

        // Process pending scene unloads
        if (!m_pendingUnloads.empty())
        {
            for (const std::string& nameToUnload : m_pendingUnloads)
            {
                for (auto it = m_activeScenes.begin(); it != m_activeScenes.end(); )
                {
                    if (it->name == nameToUnload)
                    {
                        it->instance->OnExit(context);
                        it = m_activeScenes.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }
            }
            m_pendingUnloads.clear();
            FlushSceneMessengerDelayedMessages();

            StaticModelComponent::PruneModelCache();
            SkinnedModelComponent::PruneModelCache();
            HEIN::PruneSharedTextureCache();
            if (auto d3dContext = context.deviceResources.GetD3DDeviceContext())
            {
                d3dContext->ClearState();
                d3dContext->Flush();
            }
            (void)_heapmin();
            SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        }

        // Process initial pending scene loads (e.g. boot without transition)
        if (!m_pendingLoads.empty())
        {
            for (const PendingLoad& load : m_pendingLoads)
            {
                if (load.mode == LoadSceneMode::Single)
                {
                    for (auto& active : m_activeScenes)
                    {
                        active.instance->OnExit(context);
                    }
                    m_activeScenes.clear();
                    ResetSceneMessenger();

                    StaticModelComponent::PruneModelCache();
                    SkinnedModelComponent::PruneModelCache();
                    HEIN::PruneSharedTextureCache();
                    if (auto d3dContext = context.deviceResources.GetD3DDeviceContext())
                    {
                        d3dContext->ClearState();
                        d3dContext->Flush();
                    }
                }

                if (std::unique_ptr<IScene> instance = CreateSceneInstance(load.sceneName))
                {
                    ActiveScene newScene;
                    newScene.name = load.sceneName;
                    newScene.instance = std::move(instance);

                    newScene.instance->OnEnter(context);
                    m_activeScenes.push_back(std::move(newScene));

                    StaticModelComponent::PruneModelCache();
                    SkinnedModelComponent::PruneModelCache();
                    HEIN::PruneSharedTextureCache();
                    if (auto d3dContext = context.deviceResources.GetD3DDeviceContext())
                    {
                        d3dContext->ClearState();
                        d3dContext->Flush();
                    }
                    (void)_heapmin();
                    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
                }
            }
            m_pendingLoads.clear();
        }

        // Advance Transition State Machine
        switch (m_transitionPhase)
        {
        case TransitionPhase::FadeOut:
        {
            if (!m_isTransitionPaused)
            {
                m_transitionTimer += deltaTime;
                float duration = (m_currentTransitionDesc.fadeOutDuration > 0.0f) ? m_currentTransitionDesc.fadeOutDuration : 0.001f;
                float t = std::min(1.0f, m_transitionTimer / duration);
                m_transitionAlpha = t * t * (3.0f - 2.0f * t); // Smoothstep 0 -> 1
                m_loadingProgress = 0.0f;

                if (t >= 1.0f)
                {
                    m_transitionAlpha = 1.0f;
                    m_transitionPhase = TransitionPhase::LoadingSwitch;
                    m_transitionTimer = 0.0f;
                    m_loadingCoverFrames = 0;
                }
            }
            break;
        }

        case TransitionPhase::LoadingSwitch:
        {
            m_loadingCoverFrames++;

            float hold = (m_currentTransitionDesc.minLoadingHoldDuration > 0.05f) ? m_currentTransitionDesc.minLoadingHoldDuration : 0.05f;
            if (!m_isTransitionPaused)
            {
                m_transitionAlpha = 1.0f;
                m_transitionTimer += deltaTime;
                m_loadingProgress = std::clamp(m_transitionTimer / hold, 0.0f, 1.0f);
            }

            // Once the screen is visibly 100% covered (>= 2 frames), swap the underlying scene immediately
            if (m_loadingCoverFrames >= 2 && !m_hasSwappedScenes)
            {
                m_hasSwappedScenes = true;
                if (!m_isPreviewOnly && !m_pendingTargetScene.empty())
                {
                    for (auto& active : m_activeScenes)
                    {
                        active.instance->OnExit(context);
                    }
                    m_activeScenes.clear();
                    ResetSceneMessenger();

                    StaticModelComponent::PruneModelCache();
                    SkinnedModelComponent::PruneModelCache();
                    HEIN::PruneSharedTextureCache();
                    if (auto d3dContext = context.deviceResources.GetD3DDeviceContext())
                    {
                        d3dContext->ClearState();
                        d3dContext->Flush();
                    }
                    (void)_heapmin();
                    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

                    if (std::unique_ptr<IScene> instance = CreateSceneInstance(m_pendingTargetScene))
                    {
                        ActiveScene newScene;
                        newScene.name = m_pendingTargetScene;
                        newScene.instance = std::move(instance);

                        newScene.instance->OnEnter(context);
                        m_activeScenes.push_back(std::move(newScene));

                        StaticModelComponent::PruneModelCache();
                        SkinnedModelComponent::PruneModelCache();
                        HEIN::PruneSharedTextureCache();
                        if (auto d3dContext = context.deviceResources.GetD3DDeviceContext())
                        {
                            d3dContext->ClearState();
                            d3dContext->Flush();
                        }
                        (void)_heapmin();
                        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
                    }

                    m_pendingTargetScene.clear();
                }
            }

            // After hold duration has elapsed and progress is full, transition to FadeIn
            if (!m_isTransitionPaused && m_loadingCoverFrames >= 2 && m_transitionTimer >= hold)
            {
                m_loadingProgress = 1.0f;
                m_transitionPhase = TransitionPhase::FadeIn;
                m_transitionTimer = 0.0f;
            }
            break;
        }

        case TransitionPhase::FadeIn:
        {
            if (!m_isTransitionPaused)
            {
                m_transitionTimer += deltaTime;
                float duration = (m_currentTransitionDesc.fadeInDuration > 0.0f) ? m_currentTransitionDesc.fadeInDuration : 0.001f;
                float t = std::min(1.0f, m_transitionTimer / duration);
                m_transitionAlpha = 1.0f - (t * t * (3.0f - 2.0f * t)); // Smoothstep 1 -> 0
                m_loadingProgress = 1.0f;

                if (t >= 1.0f)
                {
                    m_transitionAlpha = 0.0f;
                    m_loadingProgress = 0.0f;
                    m_transitionPhase = TransitionPhase::None;
                    m_transitionTimer = 0.0f;
                    m_isPreviewOnly = false;
                    m_isTransitionPaused = false;

                    // VRAM Cleanup: free transition textures so they consume 0 MB during gameplay
                    m_transitionTextureSRV.Reset();
                    m_barTrackSRV.Reset();
                    m_barFillSRV.Reset();
                    m_barNeedleSRV.Reset();
                    m_loadedTexturePath.clear();
                    m_loadedBarTrackPath.clear();
                    m_loadedBarFillPath.clear();
                    m_loadedBarNeedlePath.clear();
                    m_textureDimensions = DirectX::SimpleMath::Vector2(0.0f, 0.0f);
                }
            }
            break;
        }

        case TransitionPhase::None:
        default:
            break;
        }

        // Update active scenes (always update in editor/preview/paused mode so editor UI remains responsive)
        if (context.isEditorMode || m_isPreviewOnly || m_isTransitionPaused || m_transitionPhase != TransitionPhase::LoadingSwitch)
        {
            for (auto& active : m_activeScenes)
            {
                active.instance->Update(context);
            }
        }
    }

    void SceneManager::RenderLoadingBar(GameContext& context, const D3D11_VIEWPORT& vp, float alpha)
    {
        DirectX::SpriteBatch* spriteBatch = context.spriteBatch;
        if (!m_currentTransitionDesc.showLoadingBar || !m_whiteTextureSRV || !spriteBatch) return;

        float uiScale = std::min(vp.Width / 1280.0f, vp.Height / 720.0f);

        float anchorX = m_currentTransitionDesc.barNormalizedPos.x * vp.Width;
        float anchorY = m_currentTransitionDesc.barNormalizedPos.y * vp.Height;
        float length = m_currentTransitionDesc.barLength * uiScale;
        float thickness = std::max(1.0f, m_currentTransitionDesc.barThickness * uiScale);
        float progress = std::clamp(m_loadingProgress, 0.0f, 1.0f);

        DirectX::SimpleMath::Vector4 trackCol = m_currentTransitionDesc.barTrackColor;
        DirectX::SimpleMath::Vector4 fillCol = m_currentTransitionDesc.barFillColor;
        DirectX::SimpleMath::Vector4 needleCol = m_currentTransitionDesc.barNeedleColor;

        trackCol.w *= alpha;
        fillCol.w *= alpha;
        needleCol.w *= alpha;

        // Subtle needle pulse
        float pulse = 0.88f + 0.12f * std::sinf(m_needlePulseTimer * m_currentTransitionDesc.needlePulseSpeed);
        needleCol.x = std::min(1.0f, needleCol.x * pulse);
        needleCol.y = std::min(1.0f, needleCol.y * pulse);
        needleCol.z = std::min(1.0f, needleCol.z * pulse);

        auto orientation = m_currentTransitionDesc.barOrientation;
        auto style = m_currentTransitionDesc.barStyle;

        // Helper to draw a colored solid rectangle
        auto DrawSolidRect = [&](float x, float y, float w, float h, const DirectX::SimpleMath::Vector4& col)
        {
            RECT r;
            r.left = static_cast<LONG>(x);
            r.top = static_cast<LONG>(y);
            r.right = static_cast<LONG>(std::max(x + 1.0f, x + w));
            r.bottom = static_cast<LONG>(std::max(y + 1.0f, y + h));
            spriteBatch->Draw(m_whiteTextureSRV.Get(), r, nullptr, col);
        };

        // Determine orientation primary axes
        bool isHorizontal = (orientation == LoadingBarOrientation::Horizontal_LeftToRight ||
                             orientation == LoadingBarOrientation::Horizontal_RightToLeft ||
                             orientation == LoadingBarOrientation::Center_Horizontal);

        float trackX = anchorX;
        float trackY = anchorY;

        if (orientation == LoadingBarOrientation::Horizontal_RightToLeft)
        {
            trackX = anchorX - length;
            trackY = anchorY - thickness * 0.5f;
        }
        else if (orientation == LoadingBarOrientation::Horizontal_LeftToRight)
        {
            trackX = anchorX;
            trackY = anchorY - thickness * 0.5f;
        }
        else if (orientation == LoadingBarOrientation::Center_Horizontal)
        {
            trackX = anchorX - length * 0.5f;
            trackY = anchorY - thickness * 0.5f;
        }
        else if (orientation == LoadingBarOrientation::Vertical_BottomToTop)
        {
            trackX = anchorX - thickness * 0.5f;
            trackY = anchorY - length;
        }
        else if (orientation == LoadingBarOrientation::Vertical_TopToBottom)
        {
            trackX = anchorX - thickness * 0.5f;
            trackY = anchorY;
        }
        else if (orientation == LoadingBarOrientation::Center_Vertical)
        {
            trackX = anchorX - thickness * 0.5f;
            trackY = anchorY - length * 0.5f;
        }

        // Draw depending on style
        if (style == LoadingBarStyle::Segmented)
        {
            int segments = std::max(2, m_currentTransitionDesc.segmentCount);
            float gap = std::max(1.0f, 3.0f * uiScale);
            float totalGaps = gap * (segments - 1);
            float segLen = std::max(1.0f, (length - totalGaps) / segments);

            for (int i = 0; i < segments; ++i)
            {
                float segProgressThreshold = (i + 0.5f) / static_cast<float>(segments);
                auto segCol = (progress >= segProgressThreshold) ? fillCol : trackCol;

                if (isHorizontal)
                {
                    float sx = trackX + i * (segLen + gap);
                    DrawSolidRect(sx, trackY, segLen, thickness, segCol);
                }
                else
                {
                    float sy = (orientation == LoadingBarOrientation::Vertical_BottomToTop)
                        ? (trackY + (segments - 1 - i) * (segLen + gap))
                        : (trackY + i * (segLen + gap));
                    DrawSolidRect(trackX, sy, thickness, segLen, segCol);
                }
            }
        }
        else // EldenRingNeedle, SolidFill, CustomTextured
        {
            // Draw Track
            if (style == LoadingBarStyle::CustomTextured && m_barTrackSRV)
            {
                RECT r = { static_cast<LONG>(trackX), static_cast<LONG>(trackY),
                           static_cast<LONG>(trackX + (isHorizontal ? length : thickness)),
                           static_cast<LONG>(trackY + (isHorizontal ? thickness : length)) };
                spriteBatch->Draw(m_barTrackSRV.Get(), r, nullptr, trackCol);
            }
            else
            {
                DrawSolidRect(trackX, trackY, isHorizontal ? length : thickness, isHorizontal ? thickness : length, trackCol);
            }

            // Draw Fill
            float fillLength = length * progress;
            if (fillLength > 0.5f)
            {
                float fillX = trackX;
                float fillY = trackY;
                float fillW = isHorizontal ? fillLength : thickness;
                float fillH = isHorizontal ? thickness : fillLength;

                if (orientation == LoadingBarOrientation::Horizontal_RightToLeft)
                {
                    fillX = (trackX + length) - fillLength;
                }
                else if (orientation == LoadingBarOrientation::Vertical_BottomToTop)
                {
                    fillY = (trackY + length) - fillLength;
                }
                else if (orientation == LoadingBarOrientation::Center_Horizontal)
                {
                    fillX = anchorX - fillLength * 0.5f;
                    fillW = fillLength;
                }
                else if (orientation == LoadingBarOrientation::Center_Vertical)
                {
                    fillY = anchorY - fillLength * 0.5f;
                    fillH = fillLength;
                }

                if (style == LoadingBarStyle::CustomTextured && m_barFillSRV)
                {
                    RECT r = { static_cast<LONG>(fillX), static_cast<LONG>(fillY),
                               static_cast<LONG>(fillX + fillW), static_cast<LONG>(fillY + fillH) };
                    spriteBatch->Draw(m_barFillSRV.Get(), r, nullptr, fillCol);
                }
                else
                {
                    DrawSolidRect(fillX, fillY, fillW, fillH, fillCol);
                }
            }

            // Draw End-Caps (Elden Ring perpendicular ticks at start and end)
            if (m_currentTransitionDesc.showEndCaps)
            {
                float capLen = std::max(2.0f, m_currentTransitionDesc.endCapLength * uiScale);
                float capThick = std::max(1.0f, m_currentTransitionDesc.endCapThickness * uiScale);

                if (isHorizontal)
                {
                    // Start cap
                    DrawSolidRect(trackX - capThick * 0.5f, anchorY - capLen * 0.5f, capThick, capLen, trackCol);
                    // End cap
                    DrawSolidRect((trackX + length) - capThick * 0.5f, anchorY - capLen * 0.5f, capThick, capLen, trackCol);
                }
                else
                {
                    // Start cap
                    DrawSolidRect(anchorX - capLen * 0.5f, trackY - capThick * 0.5f, capLen, capThick, trackCol);
                    // End cap
                    DrawSolidRect(anchorX - capLen * 0.5f, (trackY + length) - capThick * 0.5f, capLen, capThick, trackCol);
                }
            }

            // Draw Sliding Needle (Elden Ring sliding tick at current progress)
            if (m_currentTransitionDesc.showNeedle)
            {
                float needleLen = std::max(2.0f, m_currentTransitionDesc.needleLength * uiScale);
                float needleThick = std::max(1.0f, m_currentTransitionDesc.needleThickness * uiScale);

                if (isHorizontal)
                {
                    float needleX = trackX + length * progress;
                    if (orientation == LoadingBarOrientation::Horizontal_RightToLeft)
                    {
                        needleX = (trackX + length) - length * progress;
                    }

                    if (style == LoadingBarStyle::CustomTextured && m_barNeedleSRV)
                    {
                        RECT r = { static_cast<LONG>(needleX - needleThick * 0.5f), static_cast<LONG>(anchorY - needleLen * 0.5f),
                                   static_cast<LONG>(needleX + needleThick * 0.5f), static_cast<LONG>(anchorY + needleLen * 0.5f) };
                        spriteBatch->Draw(m_barNeedleSRV.Get(), r, nullptr, needleCol);
                    }
                    else
                    {
                        DrawSolidRect(needleX - needleThick * 0.5f, anchorY - needleLen * 0.5f, needleThick, needleLen, needleCol);
                    }
                }
                else
                {
                    float needleY = trackY + length * progress;
                    if (orientation == LoadingBarOrientation::Vertical_BottomToTop)
                    {
                        needleY = (trackY + length) - length * progress;
                    }

                    if (style == LoadingBarStyle::CustomTextured && m_barNeedleSRV)
                    {
                        RECT r = { static_cast<LONG>(anchorX - needleLen * 0.5f), static_cast<LONG>(needleY - needleThick * 0.5f),
                                   static_cast<LONG>(anchorX + needleLen * 0.5f), static_cast<LONG>(needleY + needleThick * 0.5f) };
                        spriteBatch->Draw(m_barNeedleSRV.Get(), r, nullptr, needleCol);
                    }
                    else
                    {
                        DrawSolidRect(anchorX - needleLen * 0.5f, needleY - needleThick * 0.5f, needleLen, needleThick, needleCol);
                    }
                }
            }
        }

        // Optional Percentage Readout
        if (m_currentTransitionDesc.showPercentageText && m_spriteFont)
        {
            char pBuf[32];
            sprintf_s(pBuf, "%d%%", static_cast<int>(progress * 100.0f));
            DirectX::SimpleMath::Vector4 textCol = m_currentTransitionDesc.barNeedleColor;
            textCol.w *= alpha;

            float textX = std::floor(trackX + length + 18.0f * uiScale + 0.5f);
            float textY = std::floor(anchorY - 10.0f * uiScale + 0.5f);
            if (!isHorizontal)
            {
                textX = std::floor(anchorX - 16.0f * uiScale + 0.5f);
                textY = std::floor(trackY + length + 14.0f * uiScale + 0.5f);
            }

            float percentScale = m_currentTransitionDesc.percentageFontSize * m_currentTransitionDesc.fontSize * uiScale;
            m_spriteFont->DrawString(spriteBatch, pBuf, DirectX::SimpleMath::Vector2(textX, textY), textCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, percentScale);
        }
    }

    void SceneManager::RenderTips(GameContext& context, const D3D11_VIEWPORT& vp, float alpha)
    {
        DirectX::SpriteBatch* spriteBatch = context.spriteBatch;
        if (!m_currentTransitionDesc.showTips || m_currentTransitionDesc.tips.empty() || !m_spriteFont || !spriteBatch) return;

        float uiScale = std::min(vp.Width / 1280.0f, vp.Height / 720.0f);

        size_t idx = m_activeTipIndex % m_currentTransitionDesc.tips.size();
        const auto& tip = m_currentTransitionDesc.tips[idx];

        float baseX = m_currentTransitionDesc.tipNormalizedPos.x * vp.Width;
        float baseY = m_currentTransitionDesc.tipNormalizedPos.y * vp.Height;

        float titleScale = m_currentTransitionDesc.titleFontSize * m_currentTransitionDesc.fontSize * uiScale;
        float descScale = m_currentTransitionDesc.descFontSize * m_currentTransitionDesc.fontSize * uiScale;

        // Render Tip Name (Title)
        float titleX = std::floor(baseX + m_currentTransitionDesc.tipTitleOffset.x * uiScale + 0.5f);
        float titleY = std::floor(baseY + m_currentTransitionDesc.tipTitleOffset.y * uiScale + 0.5f);
        DirectX::SimpleMath::Vector4 titleCol = m_currentTransitionDesc.tipTitleColor;
        titleCol.w *= alpha;
        m_spriteFont->DrawString(spriteBatch, tip.title.c_str(), DirectX::SimpleMath::Vector2(titleX, titleY), titleCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, titleScale);

        // Render Configurable Divider Line
        if (m_currentTransitionDesc.showTipLine && m_whiteTextureSRV)
        {
            float lineX = std::floor(baseX + m_currentTransitionDesc.tipLineOffset.x * uiScale + 0.5f);
            float lineY = std::floor(baseY + m_currentTransitionDesc.tipLineOffset.y * uiScale + 0.5f);
            float lineWidth = m_currentTransitionDesc.tipLineLength * uiScale;
            float lineThick = std::max(1.0f, std::floor(m_currentTransitionDesc.tipLineThickness * uiScale + 0.5f));

            RECT lineRect;
            lineRect.left   = static_cast<LONG>(lineX);
            lineRect.top    = static_cast<LONG>(lineY);
            lineRect.right  = static_cast<LONG>(lineX + lineWidth);
            lineRect.bottom = static_cast<LONG>(lineY + lineThick);

            DirectX::SimpleMath::Vector4 lineCol = m_currentTransitionDesc.tipLineColor;
            lineCol.w *= alpha;
            spriteBatch->Draw(m_whiteTextureSRV.Get(), lineRect, nullptr, lineCol);
        }

        // Render Tip Explain (Description)
        float descX = std::floor(baseX + m_currentTransitionDesc.tipDescOffset.x * uiScale + 0.5f);
        float descY = std::floor(baseY + m_currentTransitionDesc.tipDescOffset.y * uiScale + 0.5f);
        DirectX::SimpleMath::Vector4 descCol = m_currentTransitionDesc.tipDescColor;
        descCol.w *= alpha;
        m_spriteFont->DrawString(spriteBatch, tip.description.c_str(), DirectX::SimpleMath::Vector2(descX, descY), descCol, 0.0f, DirectX::SimpleMath::Vector2::Zero, descScale);
    }

    void SceneManager::Render(GameContext& context)
    {
        // Skip rendering active scenes only in full-screen game mode when 100% covered by the loading screen.
        // In Editor Mode, active.instance->Render(context) must run so the Editor UI and viewports render.
        bool skipSceneRender = !context.isEditorMode && !m_isPreviewOnly && !m_isTransitionPaused &&
                               (m_transitionPhase == TransitionPhase::LoadingSwitch || m_transitionAlpha >= 0.99f);
        if (!skipSceneRender)
        {
            for (auto& active : m_activeScenes)
            {
                active.instance->Render(context);
            }
        }

        // In full-screen game mode, render transition overlay across main screen viewport
        if (!context.isEditorMode)
        {
            D3D11_VIEWPORT vp = context.deviceResources.GetScreenViewport();
            RenderTransitionOverlay(context, vp);
        }
    }

    void SceneManager::RenderTransitionOverlay(GameContext& context, const D3D11_VIEWPORT& targetViewport)
    {
        if (m_transitionPhase == TransitionPhase::None || m_transitionAlpha <= 0.001f)
        {
            return;
        }

        if (targetViewport.Width <= 0.0f || targetViewport.Height <= 0.0f)
        {
            return;
        }

        ID3D11Device* device = context.deviceResources.GetD3DDevice();
        ID3D11DeviceContext* d3dContext = context.deviceResources.GetD3DDeviceContext();
        if (!device || !d3dContext) return;

        EnsureWhiteTexture(device);
        EnsureFont(device);

        if (!m_currentTransitionDesc.texturePath.empty())
        {
            EnsureTransitionTexture(device, m_currentTransitionDesc.texturePath);
        }
        if (!m_currentTransitionDesc.barTrackTexturePath.empty())
        {
            EnsureCustomTexture(device, m_currentTransitionDesc.barTrackTexturePath, m_barTrackSRV, m_loadedBarTrackPath);
        }
        if (!m_currentTransitionDesc.barFillTexturePath.empty())
        {
            EnsureCustomTexture(device, m_currentTransitionDesc.barFillTexturePath, m_barFillSRV, m_loadedBarFillPath);
        }
        if (!m_currentTransitionDesc.barNeedleTexturePath.empty())
        {
            EnsureCustomTexture(device, m_currentTransitionDesc.barNeedleTexturePath, m_barNeedleSRV, m_loadedBarNeedlePath);
        }

        d3dContext->RSSetViewports(1, &targetViewport);

        RECT destRect = { 0, 0, static_cast<LONG>(targetViewport.Width), static_cast<LONG>(targetViewport.Height) };

        ID3D11ShaderResourceView* drawSRV = m_whiteTextureSRV.Get();
        RECT sourceRect = {};
        RECT* pSourceRect = nullptr;

        DirectX::SimpleMath::Vector4 drawColor = m_currentTransitionDesc.tintColor;
        drawColor.w *= m_transitionAlpha;

        if (m_transitionTextureSRV && m_textureDimensions.x > 0.0f && m_textureDimensions.y > 0.0f)
        {
            drawSRV = m_transitionTextureSRV.Get();

            int cols = std::max(1, m_currentTransitionDesc.columns);
            int rows = std::max(1, m_currentTransitionDesc.rows);
            int totalFrames = std::max(1, m_currentTransitionDesc.totalFrames);
            float fps = (m_currentTransitionDesc.fps > 0.0f) ? m_currentTransitionDesc.fps : 24.0f;

            int frame = static_cast<int>(m_animTimer * fps);
            if (m_currentTransitionDesc.loopAnimation)
            {
                frame = frame % totalFrames;
            }
            else
            {
                frame = std::min(frame, totalFrames - 1);
            }

            int cellX = frame % cols;
            int cellY = frame / cols;
            if (cellY >= rows) cellY = rows - 1;

            float cellW = m_textureDimensions.x / static_cast<float>(cols);
            float cellH = m_textureDimensions.y / static_cast<float>(rows);

            sourceRect.left = static_cast<LONG>(cellX * cellW);
            sourceRect.top = static_cast<LONG>(cellY * cellH);
            sourceRect.right = static_cast<LONG>((cellX + 1) * cellW);
            sourceRect.bottom = static_cast<LONG>((cellY + 1) * cellH);
            pSourceRect = &sourceRect;
        }

        if (DirectX::SpriteBatch* spriteBatch = context.spriteBatch)
        {
            spriteBatch->Begin(DirectX::SpriteSortMode_Deferred, context.commonStates.NonPremultiplied());

            // Draw background overlay
            if (drawSRV)
            {
                spriteBatch->Draw(drawSRV, destRect, pSourceRect, drawColor);
            }

            // Draw Elden Ring Loading Bar
            RenderLoadingBar(context, targetViewport, m_transitionAlpha);

            // Draw Lore / Gameplay Tips
            RenderTips(context, targetViewport, m_transitionAlpha);

            spriteBatch->End();

            // Restore D3D11 pipeline states after SpriteBatch
            d3dContext->OMSetBlendState(context.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
            d3dContext->OMSetDepthStencilState(context.commonStates.DepthDefault(), 0);
            d3dContext->RSSetState(context.commonStates.CullCounterClockwise());
        }
    }
    void SceneManager::SaveCurrentScene(GameContext& gameContext)
    {
        for (auto& active : m_activeScenes)
        {
            if (active.instance)
            {
                active.instance->SaveScene(gameContext);
            }
        }
    }
}
