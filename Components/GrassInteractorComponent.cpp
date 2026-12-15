#include "pch.h"
#include "GrassInteractorComponent.h"
#include "TransformComponent.h"
#include "Entities/Actor.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif
#include <algorithm>
#include <cmath>

namespace HEIN
{
    GrassInteractorComponent::GrassInteractorComponent(Actor* owner)
        : IComponent(owner)
    {
    }

    void GrassInteractorComponent::Start()
    {
        if (m_owner)
        {
            if (auto* transform = m_owner->GetComponent<TransformComponent>())
            {
                m_prevWorldPos = transform->GetWorldMatrix().Translation();
                m_hasPrevPos = true;
            }
        }
    }

    void GrassInteractorComponent::Update(float deltaTime)
    {
        if (!m_enabled || !m_owner)
        {
            return;
        }

        auto* transform = m_owner->GetComponent<TransformComponent>();
        if (!transform)
        {
            return;
        }

        DirectX::SimpleMath::Vector3 currPos = transform->GetWorldMatrix().Translation();
        if (m_hasPrevPos && deltaTime > 0.0001f)
        {
            DirectX::SimpleMath::Vector3 delta = currPos - m_prevWorldPos;
            DirectX::SimpleMath::Vector3 rawVel(delta.x / deltaTime, 0.0f, delta.z / deltaTime);
            const float speedSq = rawVel.LengthSquared();
            constexpr float kMaxTrackedSpeed = 12.0f;
            if (speedSq > kMaxTrackedSpeed * kMaxTrackedSpeed)
            {
                rawVel.Normalize();
                rawVel *= kMaxTrackedSpeed;
            }
            const float smoothAlpha = std::min(1.0f, deltaTime * 12.0f);
            m_horizontalVelocity = DirectX::SimpleMath::Vector3::Lerp(m_horizontalVelocity, rawVel, smoothAlpha);
        }
        else
        {
            m_horizontalVelocity = DirectX::SimpleMath::Vector3::Zero;
            m_hasPrevPos = true;
        }

        m_prevWorldPos = currPos;
    }

    void GrassInteractorComponent::OnInspectorGUI(GameContext& gameContext)
    {
        UNREFERENCED_PARAMETER(gameContext);
#if HEIN_WITH_EDITOR
        if (ImGui::CollapsingHeader("Grass Interactor", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Checkbox("Enabled", &m_enabled);
            ImGui::SliderFloat("Radius", &m_radius, 0.2f, 15.0f, "%.2f");
            ImGui::SliderFloat("Bend Strength", &m_bendStrength, 0.0f, 2.5f, "%.2f");
            ImGui::SliderFloat("Vertical Offset", &m_verticalOffset, -2.0f, 5.0f, "%.2f");
            ImGui::SliderFloat("Velocity Influence", &m_velocityInfluence, 0.0f, 2.0f, "%.2f");
        }
#endif
    }

    nlohmann::json GrassInteractorComponent::Serialize()
    {
        nlohmann::json data;
        data["Enabled"] = m_enabled;
        data["Radius"] = m_radius;
        data["BendStrength"] = m_bendStrength;
        data["VerticalOffset"] = m_verticalOffset;
        data["VelocityInfluence"] = m_velocityInfluence;
        return data;
    }

    void GrassInteractorComponent::Deserialize(const nlohmann::json& data)
    {
        if (data.contains("Enabled") && data["Enabled"].is_boolean())
        {
            m_enabled = data["Enabled"].get<bool>();
        }
        if (data.contains("Radius") && data["Radius"].is_number())
        {
            m_radius = data["Radius"].get<float>();
        }
        if (data.contains("BendStrength") && data["BendStrength"].is_number())
        {
            m_bendStrength = data["BendStrength"].get<float>();
        }
        if (data.contains("VerticalOffset") && data["VerticalOffset"].is_number())
        {
            m_verticalOffset = data["VerticalOffset"].get<float>();
        }
        if (data.contains("VelocityInfluence") && data["VelocityInfluence"].is_number())
        {
            m_velocityInfluence = data["VelocityInfluence"].get<float>();
        }
    }

    DirectX::SimpleMath::Vector3 GrassInteractorComponent::GetInteractionWorldPosition() const
    {
        if (!m_owner)
        {
            return DirectX::SimpleMath::Vector3::Zero;
        }

        if (auto* transform = m_owner->GetComponent<TransformComponent>())
        {
            DirectX::SimpleMath::Vector3 pos = transform->GetWorldMatrix().Translation();
            pos.y += m_verticalOffset;
            return pos;
        }

        return DirectX::SimpleMath::Vector3::Zero;
    }
}
