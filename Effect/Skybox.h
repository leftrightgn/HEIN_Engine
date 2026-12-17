#pragma once
#include "pch.h"
#include "GeometricPrimitive.h"
#include "Effect/SkyboxEffect.h"
#include "Framework/GameContext.h"

namespace HEIN
{
    class Skybox
    {
    public:
        void Initialize(GameContext& gameContext, const wchar_t* texturePath);
        void Draw(GameContext& gameContext, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj);

        void SetTint(const DirectX::SimpleMath::Vector4& tint) { m_customTint = tint; m_useCustomTint = true; }
        void ClearCustomTint() { m_useCustomTint = false; }
        DirectX::SimpleMath::Vector4 GetTint() const { return m_customTint; }
        bool IsProcedural() const noexcept { return m_isProcedural; }

    private:
        static const std::vector<D3D11_INPUT_ELEMENT_DESC> INPUT_LAYOUT;

        std::unique_ptr<DirectX::GeometricPrimitive> m_sky;
        std::unique_ptr<DX::SkyboxEffect> m_effect;
        Microsoft::WRL::ComPtr<ID3D11InputLayout> m_skyInputLayout;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_cubemap;

        DirectX::SimpleMath::Vector4 m_customTint = { 1.0f, 1.0f, 1.0f, 1.0f };
        bool m_useCustomTint = false;
        bool m_isProcedural = false;
    };
}
