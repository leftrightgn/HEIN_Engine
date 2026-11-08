#include "pch.h"
#include "LightComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/Actor.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif

namespace HEIN
{
    LightComponent::LightComponent(Actor* owner)
        : IComponent(owner)
    {
    }

    nlohmann::json LightComponent::Serialize()
    {
        nlohmann::json data = IComponent::Serialize();
        data["LightType"] = static_cast<int>(m_lightType);
        data["Color"] = { m_color.x, m_color.y, m_color.z, m_color.w };
        data["GroundAmbient"] = { m_groundAmbientColor.x, m_groundAmbientColor.y, m_groundAmbientColor.z, m_groundAmbientColor.w };
        data["SkyAmbient"] = { m_skyAmbientColor.x, m_skyAmbientColor.y, m_skyAmbientColor.z, m_skyAmbientColor.w };
        data["Intensity"] = m_intensity;
        data["Range"] = m_range;
        data["SpotAngle"] = m_spotAngle;
        data["CastShadows"] = m_castShadows;
        data["ShowBloomSphere"] = m_showBloomSphere;
        data["SphereRadius"] = m_sphereRadius;
        data["SphereEmissive"] = m_sphereEmissive;
        data["IndirectBounceIntensity"] = m_indirectBounceIntensity;
        data["SpecularOcclusion"] = m_specularOcclusion;
        data["WrapDiffuse"] = m_wrapDiffuse;
        return data;
    }

    void LightComponent::Deserialize(const nlohmann::json& data)
    {
        IComponent::Deserialize(data);
        if (data.contains("LightType")) m_lightType = static_cast<LightType>(data["LightType"]);

        if (data.contains("Color") && data["Color"].is_array() && data["Color"].size() == 4)
        {
            m_color = DirectX::SimpleMath::Vector4(data["Color"][0], data["Color"][1], data["Color"][2], data["Color"][3]);
        }

        if (data.contains("GroundAmbient") && data["GroundAmbient"].is_array() && data["GroundAmbient"].size() == 4)
        {
            m_groundAmbientColor = DirectX::SimpleMath::Vector4(data["GroundAmbient"][0], data["GroundAmbient"][1], data["GroundAmbient"][2], data["GroundAmbient"][3]);
        }

        if (data.contains("SkyAmbient") && data["SkyAmbient"].is_array() && data["SkyAmbient"].size() == 4)
        {
            m_skyAmbientColor = DirectX::SimpleMath::Vector4(data["SkyAmbient"][0], data["SkyAmbient"][1], data["SkyAmbient"][2], data["SkyAmbient"][3]);
        }

        if (data.contains("Intensity")) m_intensity = data["Intensity"];
        if (data.contains("Range")) m_range = data["Range"];
        if (data.contains("SpotAngle")) m_spotAngle = data["SpotAngle"];
        if (data.contains("CastShadows")) m_castShadows = data["CastShadows"];
        if (data.contains("ShowBloomSphere")) m_showBloomSphere = data["ShowBloomSphere"];
        if (data.contains("SphereRadius")) m_sphereRadius = data["SphereRadius"];
        if (data.contains("SphereEmissive")) m_sphereEmissive = data["SphereEmissive"];
        if (data.contains("IndirectBounceIntensity")) m_indirectBounceIntensity = data["IndirectBounceIntensity"];
        if (data.contains("SpecularOcclusion")) m_specularOcclusion = data["SpecularOcclusion"];
        if (data.contains("WrapDiffuse")) m_wrapDiffuse = data["WrapDiffuse"];
    }
#if HEIN_WITH_EDITOR

    void LightComponent::OnInspectorGUI(GameContext& /*gameContext*/)
    {
        if (ImGui::CollapsingHeader("Light Component", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const char* types[] = { "Directional", "Point", "Spot" };
            int typeIdx = static_cast<int>(m_lightType);
            if (ImGui::Combo("Light Type", &typeIdx, types, 3))
            {
                m_lightType = static_cast<LightType>(typeIdx);
            }

            ImGui::ColorEdit4("Color", &m_color.x);
            if (m_lightType == LightType::Directional)
            {
                ImGui::ColorEdit3("Ground Ambient", &m_groundAmbientColor.x);
                ImGui::ColorEdit3("Sky Ambient", &m_skyAmbientColor.x);
                ImGui::DragFloat("Indirect Bounce Intensity", &m_indirectBounceIntensity, 0.05f, 0.0f, 10.0f);
                ImGui::DragFloat("Specular Occlusion", &m_specularOcclusion, 0.05f, 0.0f, 1.0f);
                ImGui::DragFloat("Wrap Diffuse", &m_wrapDiffuse, 0.02f, 0.0f, 1.0f);
            }
            ImGui::DragFloat("Intensity", &m_intensity, 0.1f, 0.0f, 100.0f);

            // Only show Range for Point and Spot lights
            if (m_lightType == LightType::Point || m_lightType == LightType::Spot)
            {
                ImGui::DragFloat("Range", &m_range, 0.5f, 0.1f, 500.0f);
            }

            // Only show Spot Angle for Spot lights
            if (m_lightType == LightType::Spot)
            {
                ImGui::DragFloat("Spot Angle", &m_spotAngle, 0.5f, 1.0f, 179.0f);
            }

            ImGui::Checkbox("Cast Shadows", &m_castShadows);

            ImGui::Separator();
            ImGui::Text("Bloom Light Sphere");
            ImGui::Checkbox("Show Bloom Sphere", &m_showBloomSphere);
            if (m_showBloomSphere)
            {
                ImGui::DragFloat("Sphere Radius", &m_sphereRadius, 0.05f, 0.01f, 50.0f, "%.2f m");
                ImGui::DragFloat("Sphere Glow (Emissive)", &m_sphereEmissive, 0.1f, 0.1f, 50.0f, "%.2f");
            }
        }
    }
#else
void LightComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

    void LightComponent::Draw(GameContext& gameContext, const DirectX::SimpleMath::Matrix& /*world*/, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj)
    {
        if (!m_owner) return;
        auto* trans = m_owner->GetComponent<TransformComponent>();
        if (!trans) return;

        DirectX::SimpleMath::Vector3 pos = trans->GetWorldMatrix().Translation();

        // 1. Render Physical Self-Luminous HDR Light Sphere into scene HDR target (visible in both game and editor)
        if (m_showBloomSphere)
        {
            ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
            ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();

            if (!m_bloomSphereMesh && context && device)
            {
                m_bloomSphereMesh = DirectX::GeometricPrimitive::CreateSphere(context, 1.0f, 16);
                m_bloomSphereEffect = std::make_unique<DirectX::BasicEffect>(device);
                m_bloomSphereEffect->SetLightingEnabled(false);
                m_bloomSphereEffect->SetTextureEnabled(false);
                m_bloomSphereEffect->SetVertexColorEnabled(false);
                m_bloomSphereMesh->CreateInputLayout(m_bloomSphereEffect.get(), m_bloomSphereInputLayout.ReleaseAndGetAddressOf());
            }

            if (m_bloomSphereMesh && m_bloomSphereEffect)
            {
                float diameter = m_sphereRadius * 2.0f;
                DirectX::SimpleMath::Matrix sphereWorld = DirectX::SimpleMath::Matrix::CreateScale(diameter) * DirectX::SimpleMath::Matrix::CreateTranslation(pos);

                m_bloomSphereEffect->SetWorld(sphereWorld);
                m_bloomSphereEffect->SetView(view);
                m_bloomSphereEffect->SetProjection(proj);

                DirectX::SimpleMath::Vector4 hdrColor = m_color * m_intensity * m_sphereEmissive;
                hdrColor.w = 1.0f;
                m_bloomSphereEffect->SetDiffuseColor(hdrColor);

                m_bloomSphereMesh->Draw(m_bloomSphereEffect.get(), m_bloomSphereInputLayout.Get());
            }
        }

        // 2. Editor-Only Debug Wireframe Rendering
        if (!gameContext.isEditorMode) return;

        if (gameContext.debugRenderer)
        {
            gameContext.debugRenderer->Begin(view, proj);

            // Editor debug wireframe color: normalized to non-HDR brightness (<= 0.4f) so debug wireframes never bloom
            DirectX::SimpleMath::Vector3 normColor(m_color.x, m_color.y, m_color.z);
            if (normColor.LengthSquared() > 0.0001f) normColor.Normalize();
            DirectX::XMVECTOR vColor = DirectX::XMVectorSet(normColor.x * 0.40f, normColor.y * 0.40f, normColor.z * 0.40f, 1.0f);

            if (m_lightType == LightType::Point)
            {
                DirectX::BoundingSphere sphere(pos, m_range);
                gameContext.debugRenderer->DrawSphere(sphere, vColor);
            }
            else if (m_lightType == LightType::Spot)
            {
                DirectX::SimpleMath::Vector3 dir = trans->GetForward();
                // Just draw a line to indicate direction and range
                gameContext.debugRenderer->DrawLine(pos, pos + dir * m_range, vColor);

                // Draw a simple ring at the end to indicate the cone
                float radius = m_range * tanf(DirectX::XMConvertToRadians(m_spotAngle / 2.0f));
                DirectX::SimpleMath::Vector3 right = trans->GetRight();
                DirectX::SimpleMath::Vector3 up = trans->GetUp();
                gameContext.debugRenderer->DrawRing(pos + dir * m_range, right * radius, up * radius, vColor);
            }
            else if (m_lightType == LightType::Directional)
            {
                DirectX::SimpleMath::Vector3 dir = trans->GetForward();
                DirectX::SimpleMath::Vector3 right = trans->GetRight();
                DirectX::SimpleMath::Vector3 up = trans->GetUp();
                
                // Draw a circle at the source to represent the directional light
                float radius = 2.0f;
                gameContext.debugRenderer->DrawRing(pos, right * radius, up * radius, vColor);
                
                // Draw central line
                gameContext.debugRenderer->DrawLine(pos, pos + dir * 10.0f, vColor);

                // Draw 4 parallel lines coming out of the circle edge
                gameContext.debugRenderer->DrawLine(pos + up * radius, pos + up * radius + dir * 10.0f, vColor);
                gameContext.debugRenderer->DrawLine(pos - up * radius, pos - up * radius + dir * 10.0f, vColor);
                gameContext.debugRenderer->DrawLine(pos + right * radius, pos + right * radius + dir * 10.0f, vColor);
                gameContext.debugRenderer->DrawLine(pos - right * radius, pos - right * radius + dir * 10.0f, vColor);
            }

            gameContext.debugRenderer->End();
        }
    }

    DirectX::BoundingSphere LightComponent::GetBoundingSphere() const
    {
        auto* trans = m_owner ? m_owner->GetComponent<TransformComponent>() : nullptr;
        DirectX::SimpleMath::Vector3 pos = trans ? trans->GetWorldMatrix().Translation() : DirectX::SimpleMath::Vector3::Zero;

        if (m_lightType == LightType::Spot)
        {
            float halfAngle = DirectX::XMConvertToRadians(m_spotAngle * 0.5f);
            float baseRadius = m_range * std::tan(halfAngle);
            DirectX::SimpleMath::Vector3 forward = trans ? trans->GetForward() : DirectX::SimpleMath::Vector3::Forward;
            DirectX::SimpleMath::Vector3 center = pos + forward * (m_range * 0.5f);
            return DirectX::BoundingSphere(center, m_range * 0.5f + baseRadius);
        }
        return DirectX::BoundingSphere(pos, m_range);
    }

    bool LightComponent::IntersectsFrustum(const DirectX::BoundingFrustum& frustum) const
    {
        if (m_lightType == LightType::Directional) return true;
        return frustum.Intersects(GetBoundingSphere());
    }
}