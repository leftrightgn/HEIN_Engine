#include "pch.h"
#include "WindZoneComponent.h"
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
	WindZoneComponent::WindZoneComponent(Actor* owner)
		: IComponent(owner)
	{
	}

	void WindZoneComponent::Update(float /*deltaTime*/)
	{
	}

	DirectX::SimpleMath::Vector2 WindZoneComponent::GetResolvedDirectionXZ() const
	{
		DirectX::SimpleMath::Vector2 dir = m_directionXZ;
		if (m_useActorForward && m_owner != nullptr)
		{
			if (auto* transform = m_owner->GetComponent<TransformComponent>())
			{
				const DirectX::SimpleMath::Vector3 fwd = transform->GetForward();
				dir = DirectX::SimpleMath::Vector2(fwd.x, fwd.z);
			}
		}
		if (dir.LengthSquared() < 1e-5f)
		{
			return DirectX::SimpleMath::Vector2(1.0f, 0.0f);
		}
		dir.Normalize();
		return dir;
	}

	DirectX::SimpleMath::Vector3 WindZoneComponent::GetWorldPosition() const
	{
		if (m_owner != nullptr)
		{
			if (auto* transform = m_owner->GetComponent<TransformComponent>())
			{
				return transform->GetWorldMatrix().Translation();
			}
		}
		return DirectX::SimpleMath::Vector3::Zero;
	}

	void WindZoneComponent::OnInspectorGUI(GameContext& gameContext)
	{
		UNREFERENCED_PARAMETER(gameContext);
#if HEIN_WITH_EDITOR
		if (ImGui::CollapsingHeader("Wind Zone", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Enabled", &m_enabled);
			const char* modeLabels[] = {
				"Global Directional (Ambient Field)",
				"Local Directional Volume",
				"Local Radial Vortex / Blast"
			};
			int modeIdx = static_cast<int>(m_mode);
			if (ImGui::Combo("Wind Zone Mode", &modeIdx, modeLabels, IM_ARRAYSIZE(modeLabels)))
			{
				m_mode = static_cast<WindZoneMode>(modeIdx);
			}

			if (m_mode == WindZoneMode::GlobalDirectional)
			{
				ImGui::DragInt("Global Priority", &m_priority, 1.0f, -100, 100);
			}
			else
			{
				ImGui::SliderFloat("Influence Radius", &m_radius, 1.0f, 200.0f, "%.1f m");
			}

			if (m_mode != WindZoneMode::LocalRadial)
			{
				ImGui::Checkbox("Use Actor Forward Direction", &m_useActorForward);
				if (!m_useActorForward)
				{
					ImGui::SliderFloat2("Wind Direction XZ", &m_directionXZ.x, -1.0f, 1.0f);
				}
			}

			ImGui::SliderFloat("Wind Speed", &m_windSpeed, 0.0f, 8.0f, "%.2f");
			ImGui::SliderFloat("Wind Strength", &m_windStrength, 0.0f, 3.0f, "%.2f");
			ImGui::SliderFloat("Gust Pulse Strength", &m_gustStrength, 0.0f, 2.5f, "%.2f");
			ImGui::SliderFloat("Wind Wave Scale", &m_noiseScale, 0.004f, 0.08f, "%.4f");
			ImGui::SliderFloat("Turbulence", &m_turbulence, 0.0f, 1.5f, "%.2f");
		}
#endif
	}

	nlohmann::json WindZoneComponent::Serialize()
	{
		nlohmann::json data;
		data["Enabled"] = m_enabled;
		data["Mode"] = static_cast<int>(m_mode);
		data["UseActorForward"] = m_useActorForward;
		data["Priority"] = m_priority;
		data["DirectionXZ"] = { m_directionXZ.x, m_directionXZ.y };
		data["WindSpeed"] = m_windSpeed;
		data["WindStrength"] = m_windStrength;
		data["GustStrength"] = m_gustStrength;
		data["NoiseScale"] = m_noiseScale;
		data["Turbulence"] = m_turbulence;
		data["Radius"] = m_radius;
		return data;
	}

	void WindZoneComponent::Deserialize(const nlohmann::json& data)
	{
		if (data.contains("Enabled") && data["Enabled"].is_boolean()) m_enabled = data["Enabled"].get<bool>();
		if (data.contains("Mode") && data["Mode"].is_number_integer())
		{
			m_mode = static_cast<WindZoneMode>(std::clamp(data["Mode"].get<int>(), 0, 2));
		}
		if (data.contains("UseActorForward") && data["UseActorForward"].is_boolean()) m_useActorForward = data["UseActorForward"].get<bool>();
		if (data.contains("Priority") && data["Priority"].is_number_integer()) m_priority = data["Priority"].get<int>();
		if (data.contains("DirectionXZ") && data["DirectionXZ"].is_array() && data["DirectionXZ"].size() >= 2)
		{
			m_directionXZ.x = data["DirectionXZ"][0].get<float>();
			m_directionXZ.y = data["DirectionXZ"][1].get<float>();
		}
		if (data.contains("WindSpeed") && data["WindSpeed"].is_number()) m_windSpeed = data["WindSpeed"].get<float>();
		if (data.contains("WindStrength") && data["WindStrength"].is_number()) m_windStrength = data["WindStrength"].get<float>();
		if (data.contains("GustStrength") && data["GustStrength"].is_number()) m_gustStrength = data["GustStrength"].get<float>();
		if (data.contains("NoiseScale") && data["NoiseScale"].is_number()) m_noiseScale = data["NoiseScale"].get<float>();
		if (data.contains("Turbulence") && data["Turbulence"].is_number()) m_turbulence = data["Turbulence"].get<float>();
		if (data.contains("Radius") && data["Radius"].is_number()) m_radius = data["Radius"].get<float>();
	}
}
