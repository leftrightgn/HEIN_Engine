#include "pch.h"
#include "Skybox.h"
#include "Components/LightComponent.h"
#include "Components/StaticModelComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include <Windows.h>


namespace HEIN
{
const std::vector<D3D11_INPUT_ELEMENT_DESC> HEIN::Skybox::INPUT_LAYOUT =
{
    // SemanticName, SemanticIndex, Format, InputSlot, AlignedByteOffset, ...
    { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    // DXGI_FORMAT_R32G32B32_FLOAT: Three 32-bit floating-point components representing vertex coordinates (X, Y, Z).
    // D3D11_INPUT_PER_VERTEX_DATA: GPU advances element pointer per vertex during draw execution.
};


void HEIN::Skybox::Initialize(GameContext& gameContext, const wchar_t* texturePath)
{
    ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();

    m_sky = DirectX::GeometricPrimitive::CreateGeoSphere(gameContext.deviceResources.GetD3DDeviceContext(), 2.f, 3, false /*invert for being inside the shape*/);

    m_effect = std::make_unique<DX::SkyboxEffect>(gameContext.deviceResources.GetD3DDevice());

    // Query compiled vertex shader bytecode from the Skybox effect
    const void* shaderByteCode = nullptr;
    size_t byteCodeLength = 0;
    m_effect->GetVertexShaderBytecode(&shaderByteCode, &byteCodeLength);

    // Manually create the layout
    DX::ThrowIfFailed(
        device->CreateInputLayout(
            &INPUT_LAYOUT[0],
            static_cast<UINT>(INPUT_LAYOUT.size()),
            shaderByteCode,
            byteCodeLength,
            m_skyInputLayout.ReleaseAndGetAddressOf()
        )
    );
    // Shared cache: TitleScene and GameScene use the same cubemap, capped at 1024 dimension (saves ~25 MB VRAM)
    if (!HEIN::TryLoadCachedTextureFile(device, texturePath ? texturePath : L"", m_cubemap.ReleaseAndGetAddressOf(), 1024))
    {
        DX::ThrowIfFailed(
            DirectX::CreateDDSTextureFromFile(device, texturePath,
                nullptr, m_cubemap.ReleaseAndGetAddressOf()));
    }

    m_effect->SetTexture(m_cubemap.Get());
}

void HEIN::Skybox::Draw(GameContext& gameContext, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj)
{
    ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();

    m_effect->SetView(view);
    m_effect->SetProjection(proj);

    DirectX::SimpleMath::Vector4 tint(0.0f, 0.0f, 0.0f, 1.0f);
    if (m_useCustomTint)
    {
        tint = m_customTint;
    }
    else if (gameContext.actorManager != nullptr)
    {
        for (const auto& pair : gameContext.actorManager->GetAllActors())
        {
            if (!pair.second || !pair.second->IsActive()) continue;

            if (auto* lc = pair.second->GetComponent<HEIN::LightComponent>())
            {
                if (lc->GetLightType() == HEIN::LightType::Directional)
                {
                    DirectX::SimpleMath::Vector4 skyAmbient = lc->GetSkyAmbientColor();
                    tint = DirectX::SimpleMath::Vector4(skyAmbient.x * 2.0f, skyAmbient.y * 2.0f, skyAmbient.z * 2.0f, 1.0f);
                    break;
                }
            }
        }
    }
    m_effect->SetSkyTint(tint);

    // Turn OFF depth writing so the skybox stays in the background
    context->OMSetDepthStencilState(gameContext.commonStates.DepthRead(), 0);
    context->RSSetState(gameContext.commonStates.CullNone());
    context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF); // Bind opaque blend state

    m_sky->Draw(m_effect.get(), m_skyInputLayout.Get());

    // Restore normal depth and cull state for the rest of the game
    context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
    context->RSSetState(gameContext.commonStates.CullCounterClockwise()); // Restore cull state
}

} // namespace HEIN
