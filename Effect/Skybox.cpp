#include "pch.h"
#include "Skybox.h"
#include "Components/LightComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include <Windows.h>
#include <algorithm>
#include <filesystem>

namespace HEIN
{
    const std::vector<D3D11_INPUT_ELEMENT_DESC> HEIN::Skybox::INPUT_LAYOUT =
    {
        // SemanticName, SemanticIndex, Format, InputSlot, AlignedByteOffset, ...
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };

    void HEIN::Skybox::Initialize(GameContext& gameContext, const wchar_t* texturePath)
    {
        ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
        m_sky = DirectX::GeometricPrimitive::CreateGeoSphere(gameContext.deviceResources.GetD3DDeviceContext(), 2.f, 3, false);
        m_effect = std::make_unique<DX::SkyboxEffect>(device);

        // Query compiled vertex shader bytecode from the Skybox effect.
        const void* shaderByteCode = nullptr;
        size_t byteCodeLength = 0;
        m_effect->GetVertexShaderBytecode(&shaderByteCode, &byteCodeLength);

        DX::ThrowIfFailed(
            device->CreateInputLayout(
                &INPUT_LAYOUT[0],
                static_cast<UINT>(INPUT_LAYOUT.size()),
                shaderByteCode,
                byteCodeLength,
                m_skyInputLayout.ReleaseAndGetAddressOf()
            )
        );

        // Load cubemap if a valid texture path is present; otherwise fall back smoothly to the procedural sky dome.
        m_cubemap.Reset();
        m_isProcedural = true;
        if (texturePath != nullptr && texturePath[0] != L'\0')
        {
            const bool loadedFromCache = HEIN::TryLoadCachedTextureFile(device, texturePath, m_cubemap.ReleaseAndGetAddressOf(), 1024);
            if (!loadedFromCache)
            {
                std::error_code ec;
                if (std::filesystem::exists(texturePath, ec))
                {
                    DirectX::CreateDDSTextureFromFile(device, texturePath, nullptr, m_cubemap.ReleaseAndGetAddressOf());
                }
            }
        }

        if (m_cubemap != nullptr)
        {
            m_isProcedural = false;
            m_effect->SetTexture(m_cubemap.Get());
            m_effect->SetProceduralMode(false);
        }
        else
        {
            m_effect->SetTexture(nullptr);
            m_effect->SetProceduralMode(true);
        }
    }

    void HEIN::Skybox::Draw(GameContext& gameContext, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj)
    {
        ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
        m_effect->SetView(view);
        m_effect->SetProjection(proj);

        HEIN::LightComponent* activeDirectionalLight = nullptr;
        if (gameContext.actorManager != nullptr)
        {
            for (const auto& pair : gameContext.actorManager->GetAllActors())
            {
                if (!pair.second || !pair.second->IsActive()) continue;
                if (auto* lc = pair.second->GetComponent<HEIN::LightComponent>())
                {
                    if (lc->GetLightType() == HEIN::LightType::Directional)
                    {
                        activeDirectionalLight = lc;
                        break;
                    }
                }
            }
        }

        if (m_isProcedural)
        {
            DirectX::SimpleMath::Vector4 zenith(0.16f, 0.36f, 0.74f, 1.0f);
            DirectX::SimpleMath::Vector4 horizon(0.62f, 0.78f, 0.94f, 1.0f);
            DirectX::SimpleMath::Vector4 ground(0.18f, 0.20f, 0.24f, 1.0f);
            DirectX::SimpleMath::Vector4 sunColor(1.0f, 0.95f, 0.85f, 1.0f);
            DirectX::SimpleMath::Vector3 sunDir(0.35f, 0.75f, 0.55f);

            if (activeDirectionalLight != nullptr)
            {
                const DirectX::SimpleMath::Vector4 skyAmb = activeDirectionalLight->GetSkyAmbientColor();
                const DirectX::SimpleMath::Vector4 groundAmb = activeDirectionalLight->GetGroundAmbientColor();
                zenith = DirectX::SimpleMath::Vector4(
                    std::clamp(skyAmb.x * 0.52f, 0.02f, 2.0f),
                    std::clamp(skyAmb.y * 0.76f, 0.04f, 2.0f),
                    std::clamp(skyAmb.z * 1.15f, 0.08f, 2.0f),
                    1.0f);
                horizon = DirectX::SimpleMath::Vector4(
                    std::clamp(skyAmb.x * 1.25f + 0.12f, 0.05f, 2.0f),
                    std::clamp(skyAmb.y * 1.28f + 0.10f, 0.05f, 2.0f),
                    std::clamp(skyAmb.z * 1.18f + 0.08f, 0.05f, 2.0f),
                    1.0f);
                ground = DirectX::SimpleMath::Vector4(groundAmb.x, groundAmb.y, groundAmb.z, 1.0f);
                sunColor = activeDirectionalLight->GetColor();

                if (HEIN::Actor* owner = activeDirectionalLight->GetOwner())
                {
                    if (auto* tf = owner->GetComponent<HEIN::TransformComponent>())
                    {
                        // Light forward points in ray travel direction, so the sun sits along -forward.
                        sunDir = -tf->GetForward();
                    }
                }
            }

            if (m_useCustomTint)
            {
                const float mul = m_customTint.w;
                zenith = DirectX::SimpleMath::Vector4(zenith.x * m_customTint.x * mul, zenith.y * m_customTint.y * mul, zenith.z * m_customTint.z * mul, 1.0f);
                horizon = DirectX::SimpleMath::Vector4(horizon.x * m_customTint.x * mul, horizon.y * m_customTint.y * mul, horizon.z * m_customTint.z * mul, 1.0f);
                ground = DirectX::SimpleMath::Vector4(ground.x * m_customTint.x * mul, ground.y * m_customTint.y * mul, ground.z * m_customTint.z * mul, 1.0f);
                sunColor = DirectX::SimpleMath::Vector4(sunColor.x * m_customTint.x * mul, sunColor.y * m_customTint.y * mul, sunColor.z * m_customTint.z * mul, 1.0f);
            }
            m_effect->SetProceduralColors(zenith, horizon, ground, sunColor, sunDir);
        }
        else
        {
            DirectX::SimpleMath::Vector4 tint(0.0f, 0.0f, 0.0f, 1.0f);
            if (m_useCustomTint)
            {
                tint = m_customTint;
            }
            else if (activeDirectionalLight != nullptr)
            {
                const DirectX::SimpleMath::Vector4 skyAmbient = activeDirectionalLight->GetSkyAmbientColor();
                tint = DirectX::SimpleMath::Vector4(skyAmbient.x * 2.0f, skyAmbient.y * 2.0f, skyAmbient.z * 2.0f, 1.0f);
            }
            m_effect->SetSkyTint(tint);
        }

        // Turn off depth writes so the skybox renders strictly at the far background plane.
        context->OMSetDepthStencilState(gameContext.commonStates.DepthRead(), 0);
        context->RSSetState(gameContext.commonStates.CullNone());
        context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);

        m_sky->Draw(m_effect.get(), m_skyInputLayout.Get());

        context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
        context->RSSetState(gameContext.commonStates.CullCounterClockwise());
    }
}
