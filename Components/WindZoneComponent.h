#pragma once
#include "IComponent.h"
#include "Common/json.hpp"
#include "SimpleMath.h"
#include <string>

namespace HEIN
{
	enum class WindZoneMode : int
	{
		GlobalDirectional = 0,
		LocalDirectional = 1,
		LocalRadial = 2
	};

	/// <summary>
	/// Generic actor component authoring either scene-wide ambient wind or a localized
	/// directional/radial wind volume consumed by WindFieldSystem (grass, particles, cloth).
	/// </summary>
	class WindZoneComponent : public IComponent
	{
	public:
		explicit WindZoneComponent(Actor* owner);
		~WindZoneComponent() override = default;

		std::string GetComponentName() const override { return "WindZoneComponent"; }

		void Update(float deltaTime) override;
		void OnInspectorGUI(GameContext& gameContext) override;
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;

		bool IsEnabled() const { return m_enabled; }
		void SetEnabled(bool enabled) { m_enabled = enabled; }
		WindZoneMode GetMode() const { return m_mode; }
		void SetMode(WindZoneMode mode) { m_mode = mode; }
		bool GetUseActorForward() const { return m_useActorForward; }
		void SetUseActorForward(bool useForward) { m_useActorForward = useForward; }
		int GetPriority() const { return m_priority; }
		void SetPriority(int priority) { m_priority = priority; }

		DirectX::SimpleMath::Vector2 GetResolvedDirectionXZ() const;
		DirectX::SimpleMath::Vector3 GetWorldPosition() const;
		float GetWindSpeed() const { return m_windSpeed; }
		float GetWindStrength() const { return m_windStrength; }
		float GetGustStrength() const { return m_gustStrength; }
		float GetNoiseScale() const { return m_noiseScale; }
		float GetTurbulence() const { return m_turbulence; }
		float GetRadius() const { return m_radius; }

	private:
		bool m_enabled = true;
		WindZoneMode m_mode = WindZoneMode::GlobalDirectional;
		bool m_useActorForward = false;
		int m_priority = 0;
		DirectX::SimpleMath::Vector2 m_directionXZ = DirectX::SimpleMath::Vector2(1.0f, 0.35f);
		float m_windSpeed = 1.85f;
		float m_windStrength = 0.72f;
		float m_gustStrength = 0.80f;
		float m_noiseScale = 0.018f;
		float m_turbulence = 0.35f;
		float m_radius = 24.0f;
	};
}
