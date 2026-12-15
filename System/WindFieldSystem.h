#pragma once
#include "SimpleMath.h"
#include <cstdint>
#include <d3d11.h>
#include <vector>
#include <wrl/client.h>

namespace HEIN
{
	class ActorManager;

	/// <summary>
	/// GPU-layout local wind volume or transient radial/directional wind burst.
	/// </summary>
	struct WindImpulseGPU
	{
		DirectX::SimpleMath::Vector4 posAndRadius;   // xyz: world center, w: influence radius
		DirectX::SimpleMath::Vector4 dirAndStrength; // xz: directional push, y: radialWeight (0=dir, 1=radial), w: live strength
	};
	static_assert(sizeof(WindImpulseGPU) == 32, "WindImpulseGPU must match HLSL layout.");

	/// <summary>
	/// Shared engine-wide 2D world-space wind vector field service.
	/// Drives foliage waves, particle drift, and future cloth/trees from a single
	/// synchronized gust + local WindZoneComponent + transient impulse simulation.
	/// </summary>
	class WindFieldSystem
	{
	public:
		static constexpr uint32_t kFieldResolution = 256u;
		static constexpr uint32_t kMaxGpuImpulses = 32u;

		WindFieldSystem() = default;
		~WindFieldSystem() = default;

		bool Initialize(ID3D11Device* device);
		void Release();

		void StepTime(float deltaTime);
		void SetFallbackWindParams(
			const DirectX::SimpleMath::Vector2& directionXZ,
			float windSpeed,
			float windStrength,
			float noiseScale,
			float gustStrength,
			float turbulence = 0.35f
		);

		void AddImpulse(
			const DirectX::SimpleMath::Vector3& worldPos,
			const DirectX::SimpleMath::Vector2& dirXZ,
			float radius,
			float strength,
			float durationSeconds,
			bool radial = true
		);

		void UpdateGPUField(
			ID3D11DeviceContext* context,
			ActorManager* actorManager,
			const DirectX::SimpleMath::Vector3& focusPos
		);

		ID3D11ShaderResourceView* GetWindFieldSRV() const { return m_windFieldSRV.Get(); }
		ID3D11ShaderResourceView* GetBaseNoiseSRV() const { return m_baseNoiseSRV.Get(); }
		DirectX::SimpleMath::Vector4 GetFieldOriginAndSize() const
		{
			return DirectX::SimpleMath::Vector4(m_fieldOriginX, m_fieldOriginZ, m_fieldWorldSize, m_elapsedTime);
		}
		DirectX::SimpleMath::Vector2 GetActiveWindDirectionXZ() const { return m_activeDirectionXZ; }
		float GetActiveWindStrength() const { return m_activeWindStrength; }
		float GetActiveWindSpeed() const { return m_activeWindSpeed; }
		float GetActiveGustStrength() const { return m_activeGustStrength; }
		float GetActiveNoiseScale() const { return m_activeNoiseScale; }
		float GetActiveTurbulence() const { return m_activeTurbulence; }
		float GetElapsedTime() const { return m_elapsedTime; }
		bool HasActiveGlobalZone() const { return m_hasActiveGlobalZone; }
		bool IsInitialized() const { return m_isInitialized; }

		/// <summary>
		/// Fast CPU evaluation mirroring the active global wind + local volumes + transient impulses.
		/// </summary>
		DirectX::SimpleMath::Vector3 SampleWindCPU(const DirectX::SimpleMath::Vector3& worldPos) const;

	private:
		struct TransientImpulse
		{
			DirectX::SimpleMath::Vector3 worldPos = DirectX::SimpleMath::Vector3::Zero;
			DirectX::SimpleMath::Vector2 dirXZ = DirectX::SimpleMath::Vector2(1.0f, 0.0f);
			float radius = 8.0f;
			float peakStrength = 1.0f;
			float remainingTime = 0.0f;
			float totalDuration = 0.5f;
			bool radial = true;
		};

		void BuildBaseNoiseTexture(ID3D11Device* device);

		Microsoft::WRL::ComPtr<ID3D11ComputeShader> m_updateShader;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_constantBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_impulseBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_impulseSRV;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> m_samplerWrap;

		Microsoft::WRL::ComPtr<ID3D11Texture2D> m_baseNoiseTex;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_baseNoiseSRV;

		Microsoft::WRL::ComPtr<ID3D11Texture2D> m_windFieldTex;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_windFieldSRV;
		Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_windFieldUAV;

		// Active resolved global wind settings (driven by highest-priority WindZoneComponent or fallback)
		DirectX::SimpleMath::Vector2 m_fallbackDirectionXZ = DirectX::SimpleMath::Vector2(1.0f, 0.35f);
		float m_fallbackWindSpeed = 1.85f;
		float m_fallbackWindStrength = 0.72f;
		float m_fallbackNoiseScale = 0.018f;
		float m_fallbackGustStrength = 0.80f;
		float m_fallbackTurbulence = 0.35f;

		DirectX::SimpleMath::Vector2 m_activeDirectionXZ = DirectX::SimpleMath::Vector2(1.0f, 0.35f);
		float m_activeWindSpeed = 1.85f;
		float m_activeWindStrength = 0.72f;
		float m_activeNoiseScale = 0.018f;
		float m_activeGustStrength = 0.80f;
		float m_activeTurbulence = 0.35f;
		bool m_hasActiveGlobalZone = false;

		float m_fieldWorldSize = 256.0f;
		float m_fieldOriginX = 0.0f;
		float m_fieldOriginZ = 0.0f;
		float m_elapsedTime = 0.0f;
		bool m_isInitialized = false;

		std::vector<TransientImpulse> m_transientImpulses;
		std::vector<WindImpulseGPU> m_cachedGpuImpulses;
	};
}
