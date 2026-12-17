//--------------------------------------------------------------------------------------
// SkyboxEffect.h
//
// A sky box effect for DirectX 11.
//
// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
//--------------------------------------------------------------------------------------

#pragma once

#include "BufferHelpers.h"
#include "Effects.h"
#include "SimpleMath.h"
#include <vector>

namespace DX
{
    class SkyboxEffect : public DirectX::IEffect, public DirectX::IEffectMatrices
    {
    public:
        explicit SkyboxEffect(_In_ ID3D11Device* device);

        SkyboxEffect(SkyboxEffect&&) = delete;
        SkyboxEffect& operator= (SkyboxEffect&&) = delete;

        SkyboxEffect(SkyboxEffect const&) = delete;
        SkyboxEffect& operator= (SkyboxEffect const&) = delete;

        // IEffect methods.
        virtual void __cdecl Apply(_In_ ID3D11DeviceContext* deviceContext) override;
        virtual void __cdecl GetVertexShaderBytecode(
            _Out_ void const** pShaderByteCode, _Out_ size_t* pByteCodeLength) override;

        // Camera settings.
        void XM_CALLCONV SetWorld(DirectX::FXMMATRIX value) override;
        void XM_CALLCONV SetView(DirectX::FXMMATRIX value) override;
        void XM_CALLCONV SetProjection(DirectX::FXMMATRIX value) override;
        void XM_CALLCONV SetMatrices(DirectX::FXMMATRIX world, DirectX::CXMMATRIX view, DirectX::CXMMATRIX projection) override;

        // Texture & Environment settings.
        void __cdecl SetTexture(_In_opt_ ID3D11ShaderResourceView* value);
        void __cdecl SetSkyTint(const DirectX::SimpleMath::Vector4& tint);
        void __cdecl SetProceduralMode(bool enabled);
        void __cdecl SetProceduralColors(
            const DirectX::SimpleMath::Vector4& zenith,
            const DirectX::SimpleMath::Vector4& horizon,
            const DirectX::SimpleMath::Vector4& ground,
            const DirectX::SimpleMath::Vector4& sunColor,
            const DirectX::SimpleMath::Vector3& sunDir);

    private:
        Microsoft::WRL::ComPtr<ID3D11VertexShader>  m_vs;
        Microsoft::WRL::ComPtr<ID3D11PixelShader>   m_ps;

        uint32_t m_dirtyFlags;

        DirectX::SimpleMath::Matrix m_view;
        DirectX::SimpleMath::Matrix m_proj;
        DirectX::SimpleMath::Matrix m_worldViewProj;
        DirectX::SimpleMath::Vector4 m_skyTint = { 1.0f, 1.0f, 1.0f, 1.0f };
        DirectX::SimpleMath::Vector4 m_zenithColor = { 0.16f, 0.36f, 0.74f, 1.0f };
        DirectX::SimpleMath::Vector4 m_horizonColor = { 0.62f, 0.78f, 0.94f, 1.0f };
        DirectX::SimpleMath::Vector4 m_groundColor = { 0.18f, 0.20f, 0.24f, 1.0f };
        DirectX::SimpleMath::Vector4 m_sunColor = { 1.0f, 0.95f, 0.85f, 1.0f };
        DirectX::SimpleMath::Vector3 m_sunDir = { 0.35f, 0.75f, 0.55f };
        bool m_proceduralMode = false;

        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>    m_texture;
        std::vector<uint8_t>                                m_vsBlob;

        XM_ALIGNED_STRUCT(16) SkyboxEffectConstants
        {
            DirectX::XMMATRIX worldViewProj;
            DirectX::XMFLOAT4 skyTint;
            DirectX::XMFLOAT4 zenithColor;
            DirectX::XMFLOAT4 horizonColor;
            DirectX::XMFLOAT4 groundColor;
            DirectX::XMFLOAT4 sunColor;
            DirectX::XMFLOAT4 sunDirAndMode;
        };

        DirectX::ConstantBuffer<SkyboxEffectConstants>      m_constantBuffer;
    };
}
