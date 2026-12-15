#pragma once
#include "IComponent.h"
#include "Common/EngineTypes.h"
#include "SimpleMath.h"
#include "Common/json.hpp"
#include <string>

namespace HEIN
{
	enum class TonemapMode : int
	{
		ACESFilmic   = 0,
		PBRNeutral   = 1,
		FilmicPunchy = 2,
		Reinhard     = 3,
		None         = 4
	};

	enum class RenderDebugViewMode : int
	{
		FinalPostProcess = 0,
		RawSceneHDR      = 1,
		LinearDepth      = 2,
		SSAOMask         = 3,
		FogScattering    = 4,
		BloomExtract     = 5,
		LuminanceHeatMap = 6,
		SplitComparison  = 7
	};

	enum class PostProcessPreset : int
	{
		DefaultCinematic = 0,
		DarkFantasyAsh   = 1,
		CrimsonBossArena = 2,
		GoldenOrder      = 3,
		ColdMoonlight    = 4,
		HighContrastNoir = 5,
		SoulRealm        = 6
	};

	enum class PostProcessActivationScope : int
	{
		Spatial          = 0,
		ActorActive      = 1,
		ActiveViewerOnly = 2
	};

	/**
	 * @struct PostProcessSettings
	 * @brief Complete parameter block for the Linear HDR Forward + Screen-Space Depth & Color Grading Pipeline.
	 *
	 * Supports spatial volume interpolation (Lerp), JSON preset persistence, Depth-Reconstructed SSAO,
	 * Analytical & Volumetric Raymarched Fog with Shadow-Map God Rays, Dual-Filter 4-Mip HDR Bloom,
	 * CIE/LMS White Balance, DaVinci 3-Way Color Grading Wheels (Lift/Gamma/Gain), Split Toning,
	 * Selectable Filmic Tonemapping, and Lens/Combat Impact effects.
	 */
	struct PostProcessSettings
	{
		// Master & Viewport Buffer Visualization
		bool  enablePostProcess   = true;
		int   tonemapMode         = static_cast<int>(TonemapMode::ACESFilmic);
		int   debugViewMode       = static_cast<int>(RenderDebugViewMode::FinalPostProcess);
		float splitScreenPosition = 0.5f;

		// Screen-Space Ambient Occlusion (Depth-Reconstructed)
		bool  enableSSAO          = true;
		float ssaoIntensity       = 0.75f;
		float ssaoRadius          = 0.45f;
		float ssaoBias            = 0.025f;

		// Unified Atmospheric & Volumetric Fog (Height Falloff + 3D Wind + Shadow-Map God Rays)
		bool  enableFog              = false;
		bool  enableVolumetricFog    = false;
		DirectX::SimpleMath::Vector3 fogColor          = { 0.16f, 0.20f, 0.28f };
		DirectX::SimpleMath::Vector3 fogInscatterColor = { 1.00f, 0.82f, 0.55f };
		float fogDensity             = 0.0045f;
		float fogStartDistance       = 15.0f;
		float fogMaxDistance         = 450.0f;
		float fogBaseHeight          = 0.0f;
		float fogHeightFalloff       = 0.035f;
		float fogAnisotropy          = 0.55f;
		float fogLightShaftIntensity = 1.35f;
		float fogNoiseAmount         = 0.42f;
		float fogNoiseScale          = 0.04f;
		float fogWindSpeed           = 0.55f;
		int   fogRaymarchSteps       = 16;

		// Dual-Filter 4-Mip HDR Bloom
		bool  enableBloom            = true;
		float bloomThreshold         = 1.05f;
		float bloomSoftKnee          = 0.50f;
		float bloomIntensity         = 0.28f;
		float bloomScatter           = 0.68f;
		DirectX::SimpleMath::Vector3 bloomTint = { 1.0f, 1.0f, 1.0f };

		// White Balance (CIE / LMS Chromatic Adaptation)
		bool  enableWhiteBalance     = true;
		float temperature            = 0.0f; // -100 (Cool Blue) to +100 (Warm Amber)
		float tint                   = 0.0f; // -100 (Green) to +100 (Magenta)

		// Global Color Adjustments
		bool  enableColorGrading     = true;
		float postExposure           = 0.0f; // EV stops (-4.0 to +4.0)
		float contrast               = 1.04f;
		float saturation             = 1.04f;
		float hueShift               = 0.0f; // -180 to +180 degrees
		DirectX::SimpleMath::Vector3 colorFilter = { 1.0f, 1.0f, 1.0f };

		// DaVinci 3-Way Color Grading Wheels: Lift (Shadows), Gamma (Midtones), Gain (Highlights)
		// XYZ stores RGB wheel tint; W stores Master luminance offset (-1.0 to +1.0)
		bool  enableLiftGammaGain    = true;
		DirectX::SimpleMath::Vector4 lift  = { 0.0f, 0.0f, 0.0f, 0.0f };
		DirectX::SimpleMath::Vector4 gamma = { 1.0f, 1.0f, 1.0f, 0.0f };
		DirectX::SimpleMath::Vector4 gain  = { 1.0f, 1.0f, 1.0f, 0.0f };

		// Split Toning (Shadows Tint vs Highlights Tint)
		bool  enableSplitToning      = false;
		DirectX::SimpleMath::Vector3 shadowTint    = { 0.5f, 0.5f, 0.5f };
		DirectX::SimpleMath::Vector3 highlightTint = { 0.5f, 0.5f, 0.5f };
		float splitBalance           = 0.0f; // -1.0 to +1.0

		// Lens & Combat Impact Effects
		bool  enableVignette         = true;
		float vignetteIntensity      = 0.24f;
		float vignetteSmoothness     = 0.65f;
		DirectX::SimpleMath::Vector3 vignetteColor = { 0.0f, 0.0f, 0.0f };

		bool  enableChromaticAberration = false;
		float chromaticAberration       = 0.0f;

		bool  enableRadialBlur          = false;
		float radialBlurStrength        = 0.0f;
		DirectX::SimpleMath::Vector2 radialBlurCenter = { 0.5f, 0.5f };

		bool  enableSharpen             = true;
		float sharpenStrength           = 0.22f;

		bool  enableFilmGrain           = false;
		float filmGrainIntensity        = 0.03f;

		// Fast Approximate Anti-Aliasing (Tone-Weighted FXAA)
		bool  enableFXAA                = true;
		float fxaaSubpix                = 0.75f;
		float fxaaEdgeThreshold         = 0.125f;
		float fxaaEdgeThresholdMin      = 0.04f;

		// Temporal Anti-Aliasing (Opt-In: Halton Jitter + Depth-Reprojected YCoCg Variance Clipping)
		bool  enableTAA                 = false;
		float taaBlendFactor            = 0.88f;
		float taaVarianceClampGamma     = 1.15f;

		static PostProcessSettings Lerp(const PostProcessSettings& a, const PostProcessSettings& b, float t);
		void ApplyPreset(PostProcessPreset preset);
		nlohmann::json ToJson() const;
		void FromJson(const nlohmann::json& j);
		bool SaveToFile(const std::string& filePath) const;
		bool LoadFromFile(const std::string& filePath);
	};

	/**
	 * @class PostProcessVolumeComponent
	 * @brief Component-driven spatial or global Post-Process Volume (Unreal / Unity HDRP style).
	 *
	 * Attachable to any Actor in the scene. Supports both Unbound (Global) volumes and Bounded
	 * local volumes with smooth distance-based camera blending and priority ordering.
	 */
	class PostProcessVolumeComponent : public IComponent
	{
	public:
		PostProcessVolumeComponent(Actor* owner);
		~PostProcessVolumeComponent() override = default;

		std::string GetComponentName() const override { return "PostProcessVolumeComponent"; }
		void Update(float deltaTime) override;
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		bool  IsGlobal() const noexcept { return m_isGlobal; }
		void  SetIsGlobal(bool global) noexcept { m_isGlobal = global; }
		int   GetPriority() const noexcept { return m_priority; }
		void  SetPriority(int priority) noexcept { m_priority = priority; }
		float GetBlendRadius() const noexcept { return m_blendRadius; }
		void  SetBlendRadius(float radius) noexcept { m_blendRadius = radius; }
		float GetBlendDistance() const noexcept { return m_blendDistance; }
		void  SetBlendDistance(float dist) noexcept { m_blendDistance = dist; }
		float GetBlendWeight() const noexcept { return m_blendWeight; }
		void  SetBlendWeight(float weight) noexcept { m_blendWeight = weight; }
		PostProcessActivationScope GetActivationScope() const noexcept { return m_activationScope; }
		void  SetActivationScope(PostProcessActivationScope scope) noexcept { m_activationScope = scope; }
		bool  IsOverrideGlobal() const noexcept { return m_overrideGlobal; }
		void  SetOverrideGlobal(bool overrideGlobal) noexcept { m_overrideGlobal = overrideGlobal; }

		PostProcessSettings& GetSettings() noexcept { return m_settings; }
		const PostProcessSettings& GetSettings() const noexcept { return m_settings; }
		PostProcessSettings GetEffectiveSettings() const noexcept;

		bool  ShouldEvaluateForViewer(ActorID activeViewerID) const noexcept;
		float ComputeSpatialWeight(const DirectX::SimpleMath::Vector3& cameraPos) const;
		void  TriggerImpactPulse(float chromaticPeak, float radialBlurPeak, float exposurePeak, float duration);

		static void DrawSettingsEditorGUI(PostProcessSettings& settings, const char* idScope = "PostProcessStudio");

	private:
		PostProcessSettings m_settings;
		PostProcessActivationScope m_activationScope = PostProcessActivationScope::Spatial;
		bool  m_overrideGlobal = false;
		bool  m_isGlobal      = true;
		int   m_priority      = 0;
		float m_blendRadius   = 80.0f;
		float m_blendDistance = 25.0f;
		float m_blendWeight   = 1.0f;

		// Dynamic combat/cinematic impact pulse state
		float m_pulseTimer          = 0.0f;
		float m_pulseDuration       = 0.0f;
		float m_pulseChromaticPeak  = 0.0f;
		float m_pulseRadialBlurPeak = 0.0f;
		float m_pulseExposurePeak   = 0.0f;
	};
}
