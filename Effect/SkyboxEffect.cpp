//--------------------------------------------------------------------------------------
// SkyboxEffect.cpp
//
// A sky box effect for DirectX 11.
//
// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
//--------------------------------------------------------------------------------------

#include "pch.h"
#include "SkyboxEffect.h"
#include "DirectXHelpers.h"
#include "GraphicsMemory.h"
#include "ReadData.h"
#include "Assets/AssetRegistry.h"
#include <stdexcept>

using namespace DirectX;
using namespace DX;

static constexpr uint32_t DirtyConstantBuffer = 0x1;
static constexpr uint32_t DirtyWVPMatrix = 0x2;

SkyboxEffect::SkyboxEffect(_In_ ID3D11Device* device) :
    m_dirtyFlags(uint32_t(-1)),
    m_constantBuffer(device)
{
    static_assert((sizeof(SkyboxEffect::SkyboxEffectConstants) % 16) == 0, "CB size alignment");

    // Get shaders through the central AssetRegistry shader resolver
    m_vsBlob = DX::ReadData(HEIN::AssetRegistry::ResolveShaderPathW(L"SkyboxEffect_VS.cso").c_str());

    DX::ThrowIfFailed(
        device->CreateVertexShader(m_vsBlob.data(), m_vsBlob.size(),
            nullptr, m_vs.ReleaseAndGetAddressOf()));

    auto psBlob = DX::ReadData(HEIN::AssetRegistry::ResolveShaderPathW(L"SkyboxEffect_PS.cso").c_str());

    DX::ThrowIfFailed(
        device->CreatePixelShader(psBlob.data(), psBlob.size(),
            nullptr, m_ps.ReleaseAndGetAddressOf()));
}


// IEffect methods.
void SkyboxEffect::Apply(_In_ ID3D11DeviceContext* deviceContext)
{
    if (m_dirtyFlags & DirtyWVPMatrix)
    {
        // Skybox ignores m_world matrix and the translation of m_view
        XMMATRIX view = m_view;
        view.r[3] = g_XMIdentityR3;
        m_worldViewProj = XMMatrixMultiply(view, m_proj);

        m_dirtyFlags &= ~DirtyWVPMatrix;
        m_dirtyFlags |= DirtyConstantBuffer;
    }

    if (m_dirtyFlags & DirtyConstantBuffer)
    {
        SkyboxEffectConstants constants;
        constants.worldViewProj = XMMatrixTranspose(m_worldViewProj);
        constants.skyTint = m_skyTint;
        constants.zenithColor = m_zenithColor;
        constants.horizonColor = m_horizonColor;
        constants.groundColor = m_groundColor;
        constants.sunColor = m_sunColor;
        constants.sunDirAndMode = XMFLOAT4(m_sunDir.x, m_sunDir.y, m_sunDir.z, m_proceduralMode ? 1.0f : 0.0f);
        m_constantBuffer.SetData(deviceContext, constants);

        m_dirtyFlags &= ~DirtyConstantBuffer;
    }

    auto cb = m_constantBuffer.GetBuffer();
    deviceContext->VSSetConstantBuffers(0, 1, &cb);
    deviceContext->PSSetConstantBuffers(0, 1, &cb);

    ID3D11ShaderResourceView* srv = m_proceduralMode ? nullptr : m_texture.Get();
    deviceContext->PSSetShaderResources(0, 1, &srv);

    deviceContext->VSSetShader(m_vs.Get(), nullptr, 0);
    deviceContext->PSSetShader(m_ps.Get(), nullptr, 0);
}

void SkyboxEffect::GetVertexShaderBytecode(
    _Out_ void const** pShaderByteCode,
    _Out_ size_t* pByteCodeLength)
{
    assert(pShaderByteCode != nullptr && pByteCodeLength != nullptr);
    *pShaderByteCode = m_vsBlob.data();
    *pByteCodeLength = m_vsBlob.size();
}


// Camera settings.
void SkyboxEffect::SetWorld(FXMMATRIX /*value*/)
{
}

void SkyboxEffect::SetView(FXMMATRIX value)
{
    m_view = value;
    m_dirtyFlags |= DirtyWVPMatrix;
}

void SkyboxEffect::SetProjection(FXMMATRIX value)
{
    m_proj = value;
    m_dirtyFlags |= DirtyWVPMatrix;
}

void SkyboxEffect::SetMatrices(FXMMATRIX /*world*/, CXMMATRIX view, CXMMATRIX projection)
{
    m_view = view;
    m_proj = projection;
    m_dirtyFlags |= DirtyWVPMatrix;
}


// Texture settings.
void SkyboxEffect::SetTexture(_In_opt_ ID3D11ShaderResourceView* value)
{
    m_texture = value;
}

void SkyboxEffect::SetSkyTint(const DirectX::SimpleMath::Vector4& tint)
{
    m_skyTint = tint;
    m_dirtyFlags |= DirtyConstantBuffer;
}

void SkyboxEffect::SetProceduralMode(bool enabled)
{
    m_proceduralMode = enabled;
    m_dirtyFlags |= DirtyConstantBuffer;
}

void SkyboxEffect::SetProceduralColors(
    const DirectX::SimpleMath::Vector4& zenith,
    const DirectX::SimpleMath::Vector4& horizon,
    const DirectX::SimpleMath::Vector4& ground,
    const DirectX::SimpleMath::Vector4& sunColor,
    const DirectX::SimpleMath::Vector3& sunDir)
{
    m_zenithColor = zenith;
    m_horizonColor = horizon;
    m_groundColor = ground;
    m_sunColor = sunColor;
    m_sunDir = sunDir;
    if (m_sunDir.LengthSquared() > 1e-6f)
    {
        m_sunDir.Normalize();
    }
    else
    {
        m_sunDir = DirectX::SimpleMath::Vector3(0.35f, 0.75f, 0.55f);
        m_sunDir.Normalize();
    }
    m_dirtyFlags |= DirtyConstantBuffer;
}
