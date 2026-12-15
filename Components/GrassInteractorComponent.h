#pragma once

#include "IComponent.h"
#include "SimpleMath.h"
#include "Common/json.hpp"
#include <string>

namespace HEIN
{
    // Generic grass interactor component allowing any actor to bend nearby grass world-space elements
    class GrassInteractorComponent : public IComponent
    {
    public:
        explicit GrassInteractorComponent(Actor* owner);
        ~GrassInteractorComponent() override = default;

        std::string GetComponentName() const override { return "GrassInteractorComponent"; }

        void Start() override;
        void Update(float deltaTime) override;
        void OnInspectorGUI(GameContext& gameContext) override;

        nlohmann::json Serialize() override;
        void Deserialize(const nlohmann::json& data) override;

        bool IsEnabled() const { return m_enabled; }
        void SetEnabled(bool enabled) { m_enabled = enabled; }

        float GetRadius() const { return m_radius; }
        void SetRadius(float radius) { m_radius = radius; }

        float GetBendStrength() const { return m_bendStrength; }
        void SetBendStrength(float strength) { m_bendStrength = strength; }

        float GetVerticalOffset() const { return m_verticalOffset; }
        void SetVerticalOffset(float offset) { m_verticalOffset = offset; }

        float GetVelocityInfluence() const { return m_velocityInfluence; }
        void SetVelocityInfluence(float influence) { m_velocityInfluence = influence; }

        DirectX::SimpleMath::Vector3 GetInteractionWorldPosition() const;
        const DirectX::SimpleMath::Vector3& GetHorizontalVelocity() const { return m_horizontalVelocity; }

    private:
        float m_radius = 1.6f;
        float m_bendStrength = 1.0f;
        float m_verticalOffset = 0.35f;
        float m_velocityInfluence = 0.45f;
        bool m_enabled = true;

        DirectX::SimpleMath::Vector3 m_prevWorldPos = DirectX::SimpleMath::Vector3::Zero;
        DirectX::SimpleMath::Vector3 m_horizontalVelocity = DirectX::SimpleMath::Vector3::Zero;
        bool m_hasPrevPos = false;
    };
}
