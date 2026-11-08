#pragma once
#include <memory>
#include <wrl/client.h>
#include "SimpleMath.h"
#include "Components/IComponent.h"
#include "GeometricPrimitive.h"
#include "Effects.h"

namespace HEIN
{
    // Defines the Unity-style light types
    enum class LightType : int
    {
        Directional = 0,
        Point = 1,
        Spot = 2
    };

    class LightComponent : public IComponent
    {
    private:
        LightType m_lightType = LightType::Directional;
        DirectX::SimpleMath::Vector4 m_color = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        DirectX::SimpleMath::Vector4 m_groundAmbientColor = DirectX::SimpleMath::Vector4(0.24f, 0.22f, 0.26f, 1.0f);
        DirectX::SimpleMath::Vector4 m_skyAmbientColor = DirectX::SimpleMath::Vector4(0.46f, 0.50f, 0.58f, 1.0f);
        float m_intensity = 1.0f;
        float m_indirectBounceIntensity = 1.0f;
        float m_specularOcclusion = 1.0f;
        float m_wrapDiffuse = 0.2f;

        // Properties used specifically for Point and Spot lights
        float m_range = 50.0f;
        float m_spotAngle = 45.0f;

        bool m_castShadows = true;

        // Self-luminous visible bloom light sphere for dark rooms / torches / lanterns
        bool m_showBloomSphere = false;
        float m_sphereRadius = 0.5f;
        float m_sphereEmissive = 3.5f;

        std::unique_ptr<DirectX::GeometricPrimitive> m_bloomSphereMesh;
        std::unique_ptr<DirectX::BasicEffect> m_bloomSphereEffect;
        Microsoft::WRL::ComPtr<ID3D11InputLayout> m_bloomSphereInputLayout;

    public:
        LightComponent(Actor* owner);
        ~LightComponent() override = default;

        void Start() override {}
        void Update(float /*deltaTime*/) override {}
        void Draw(GameContext& gameContext, const DirectX::SimpleMath::Matrix& world, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj) override;

        // Getters for the Render System
        LightType GetLightType() const { return m_lightType; }
        DirectX::SimpleMath::Vector4 GetColor() const { return m_color; }
        DirectX::SimpleMath::Vector4 GetGroundAmbientColor() const { return m_groundAmbientColor; }
        DirectX::SimpleMath::Vector4 GetSkyAmbientColor() const { return m_skyAmbientColor; }
        void SetGroundAmbientColor(const DirectX::SimpleMath::Vector4& c) { m_groundAmbientColor = c; }
        void SetSkyAmbientColor(const DirectX::SimpleMath::Vector4& c) { m_skyAmbientColor = c; }
        float GetIntensity() const { return m_intensity; }
        float GetRange() const { return m_range; }
        float GetSpotAngle() const { return m_spotAngle; }
        bool CastsShadows() const { return m_castShadows; }
        float GetIndirectBounceIntensity() const { return m_indirectBounceIntensity; }
        float GetSpecularOcclusion() const { return m_specularOcclusion; }
        float GetWrapDiffuse() const { return m_wrapDiffuse; }

        // Setters for dynamic runtime configuration
        void SetLightType(LightType type) { m_lightType = type; }
        void SetColor(const DirectX::SimpleMath::Vector4& c) { m_color = c; }
        void SetIntensity(float intensity) { m_intensity = intensity; }
        void SetRange(float range) { m_range = range; }
        void SetSpotAngle(float angle) { m_spotAngle = angle; }
        void SetCastShadows(bool cast) { m_castShadows = cast; }
        void SetIndirectBounceIntensity(float val) { m_indirectBounceIntensity = val; }
        void SetSpecularOcclusion(float val) { m_specularOcclusion = val; }
        void SetWrapDiffuse(float val) { m_wrapDiffuse = val; }

        // Bloom Light Sphere Controls
        bool GetShowBloomSphere() const { return m_showBloomSphere; }
        void SetShowBloomSphere(bool show) { m_showBloomSphere = show; }
        float GetSphereRadius() const { return m_sphereRadius; }
        void SetSphereRadius(float r) { m_sphereRadius = r; }
        float GetSphereEmissive() const { return m_sphereEmissive; }
        void SetSphereEmissive(float e) { m_sphereEmissive = e; }

        // Core Engine Integrations
        std::string GetComponentName() const override { return "LightComponent"; }
        nlohmann::json Serialize() override;
        void Deserialize(const nlohmann::json& data) override;
        void OnInspectorGUI(GameContext& gameContext) override;

        // Frustum Culling
        bool IntersectsFrustum(const DirectX::BoundingFrustum& frustum) const;
        DirectX::BoundingSphere GetBoundingSphere() const;
    };
}