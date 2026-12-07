#pragma once

#include "Common/OffscreenRenderTarget.h"
#include "Components/PostProcessVolumeComponent.h"
#include "SimpleMath.h"
#include <d3d11.h>
#include <wrl/client.h>

struct GameContext;

namespace HEIN
{
class ActorManager;

class PostProcessSystem
{
public:
    void Initialize(ID3D11Device* device);
    void Release();
    PostProcessSettings EvaluateVolumes(ActorManager& actorManager, const DirectX::SimpleMath::Vector3& cameraPos);
    void BeginHDRPass(ID3D11Device* device, ID3D11DeviceContext* context, OffscreenRenderTarget& hdrTarget, int width, int height, const float clearColor[4]);
    void ExecutePostProcess(GameContext& gameContext, OffscreenRenderTarget& hdrSource, ID3D11RenderTargetView* destRTV, const D3D11_VIEWPORT& destViewport, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj);
    void DrawStudioPanelGUI(GameContext& gameContext, ActorManager& actorManager);
    OffscreenRenderTarget& GetSceneHDRTarget() noexcept { return m_sceneHDRTarget; }
    OffscreenRenderTarget& GetVolumetricFogTarget() noexcept { return m_volumetricFogTarget; }
    OffscreenRenderTarget& GetGameHDRTarget() noexcept { return m_gameHDRTarget; }
    OffscreenRenderTarget& GetStandaloneHDRTarget() noexcept { return m_standaloneHDRTarget; }
    PostProcessSettings& GetDefaultSettings() noexcept { return m_defaultSettings; }
    const PostProcessSettings& GetDefaultSettings() const noexcept { return m_defaultSettings; }
    const PostProcessSettings& GetEvaluatedSettings() const noexcept { return m_evaluatedSettings; }
    ID3D11DepthStencilState* GetDepthPrepassDSS() const noexcept { return m_depthPrepassDSS.Get(); }
    ID3D11DepthStencilState* GetDepthEqualReadOnlyDSS() const noexcept { return m_depthEqualReadOnlyDSS.Get(); }
    void TriggerGlobalImpactPulse(float chromaticPeak, float radialBlurPeak, float exposurePeak, float duration);
    void SetRuntimeOverride(float weight, const PostProcessSettings& settings);
    void ClearRuntimeOverride() noexcept;
    void Update(float deltaTime);

private:
    ID3D11Device* m_cachedDevice = nullptr;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_fullscreenVS;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_bloomPS;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_uberPS;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_volumetricFogPS;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbBloom;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbUber;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_linearClampSampler;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_pointClampSampler;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_fullscreenRS;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depthDisabledDSS;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depthPrepassDSS;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depthEqualReadOnlyDSS;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_opaqueBS;
    OffscreenRenderTarget m_sceneHDRTarget;
    OffscreenRenderTarget m_gameHDRTarget;
    OffscreenRenderTarget m_standaloneHDRTarget;
    OffscreenRenderTarget m_bloomDownMips[4];
    OffscreenRenderTarget m_bloomUpMips[3];
    OffscreenRenderTarget m_volumetricFogTarget;
    PostProcessSettings m_defaultSettings;
    PostProcessSettings m_evaluatedSettings;

    float m_pulseTimer = 0.0f;
    float m_pulseDuration = 0.0f;
    float m_pulseChromaticPeak = 0.0f;
    float m_pulseRadialBlurPeak = 0.0f;
    float m_pulseExposurePeak = 0.0f;

    float m_runtimeOverrideWeight = 0.0f;
    PostProcessSettings m_runtimeOverrideSettings;
};

} // namespace HEIN