#include "pch.h"
#include "PostProcessVolumeComponent.h"
#include "Entities/Actor.h"
#include "Components/TransformComponent.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/SphereColliderComponent.h"
#include "Framework/GameContext.h"
#include "Assets/AssetRegistry.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#if HEIN_WITH_EDITOR
#include <ImGui/imgui.h>
#endif

namespace HEIN
{
	static float LerpScalar(float a, float b, float t) noexcept
	{
		return a + (b - a) * t;
	}

	PostProcessSettings PostProcessSettings::Lerp(const PostProcessSettings& a, const PostProcessSettings& b, float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		if (t <= 0.0001f) return a;
		if (t >= 0.9999f) return b;

		PostProcessSettings out = (t >= 0.5f) ? b : a;
		out.enablePostProcess = a.enablePostProcess || b.enablePostProcess;
		out.splitScreenPosition = LerpScalar(a.splitScreenPosition, b.splitScreenPosition, t);

		// SSAO
		out.enableSSAO    = a.enableSSAO || b.enableSSAO;
		out.ssaoIntensity = LerpScalar(a.enableSSAO ? a.ssaoIntensity : 0.0f, b.enableSSAO ? b.ssaoIntensity : 0.0f, t);
		out.ssaoRadius    = LerpScalar(a.ssaoRadius, b.ssaoRadius, t);
		out.ssaoBias      = LerpScalar(a.ssaoBias, b.ssaoBias, t);

		// Unified Height & Volumetric Fog
		out.enableFog              = a.enableFog || b.enableFog;
		out.enableVolumetricFog    = (t >= 0.5f) ? b.enableVolumetricFog : a.enableVolumetricFog;
		out.fogColor               = DirectX::SimpleMath::Vector3::Lerp(a.fogColor, b.fogColor, t);
		out.fogInscatterColor      = DirectX::SimpleMath::Vector3::Lerp(a.fogInscatterColor, b.fogInscatterColor, t);
		out.fogDensity             = LerpScalar(a.enableFog ? a.fogDensity : 0.0f, b.enableFog ? b.fogDensity : 0.0f, t);
		out.fogStartDistance       = LerpScalar(a.fogStartDistance, b.fogStartDistance, t);
		out.fogMaxDistance         = LerpScalar(a.fogMaxDistance, b.fogMaxDistance, t);
		out.fogBaseHeight          = LerpScalar(a.fogBaseHeight, b.fogBaseHeight, t);
		out.fogHeightFalloff       = LerpScalar(a.fogHeightFalloff, b.fogHeightFalloff, t);
		out.fogAnisotropy          = LerpScalar(a.fogAnisotropy, b.fogAnisotropy, t);
		out.fogLightShaftIntensity = LerpScalar(a.fogLightShaftIntensity, b.fogLightShaftIntensity, t);
		out.fogNoiseAmount         = LerpScalar(a.fogNoiseAmount, b.fogNoiseAmount, t);
		out.fogNoiseScale          = LerpScalar(a.fogNoiseScale, b.fogNoiseScale, t);
		out.fogWindSpeed           = LerpScalar(a.fogWindSpeed, b.fogWindSpeed, t);
		out.fogRaymarchSteps       = static_cast<int>( std::round(LerpScalar(static_cast<float>(a.fogRaymarchSteps), static_cast<float>(b.fogRaymarchSteps), t)) );

		// Bloom
		out.enableBloom    = a.enableBloom || b.enableBloom;
		out.bloomThreshold = LerpScalar(a.bloomThreshold, b.bloomThreshold, t);
		out.bloomSoftKnee  = LerpScalar(a.bloomSoftKnee, b.bloomSoftKnee, t);
		out.bloomIntensity = LerpScalar(a.enableBloom ? a.bloomIntensity : 0.0f, b.enableBloom ? b.bloomIntensity : 0.0f, t);
		out.bloomScatter   = LerpScalar(a.bloomScatter, b.bloomScatter, t);
		out.bloomTint      = DirectX::SimpleMath::Vector3::Lerp(a.bloomTint, b.bloomTint, t);

		// White Balance
		out.enableWhiteBalance = a.enableWhiteBalance || b.enableWhiteBalance;
		out.temperature        = LerpScalar(a.enableWhiteBalance ? a.temperature : 0.0f, b.enableWhiteBalance ? b.temperature : 0.0f, t);
		out.tint               = LerpScalar(a.enableWhiteBalance ? a.tint : 0.0f, b.enableWhiteBalance ? b.tint : 0.0f, t);

		// Color Adjustments
		out.enableColorGrading = a.enableColorGrading || b.enableColorGrading;
		out.postExposure       = LerpScalar(a.postExposure, b.postExposure, t);
		out.contrast           = LerpScalar(a.contrast, b.contrast, t);
		out.saturation         = LerpScalar(a.saturation, b.saturation, t);
		out.hueShift           = LerpScalar(a.hueShift, b.hueShift, t);
		out.colorFilter        = DirectX::SimpleMath::Vector3::Lerp(a.colorFilter, b.colorFilter, t);

		// 3-Way Color Wheels
		out.enableLiftGammaGain = a.enableLiftGammaGain || b.enableLiftGammaGain;
		out.lift  = DirectX::SimpleMath::Vector4::Lerp(a.lift, b.lift, t);
		out.gamma = DirectX::SimpleMath::Vector4::Lerp(a.gamma, b.gamma, t);
		out.gain  = DirectX::SimpleMath::Vector4::Lerp(a.gain, b.gain, t);

		// Split Toning
		out.enableSplitToning = a.enableSplitToning || b.enableSplitToning;
		out.shadowTint        = DirectX::SimpleMath::Vector3::Lerp(a.shadowTint, b.shadowTint, t);
		out.highlightTint     = DirectX::SimpleMath::Vector3::Lerp(a.highlightTint, b.highlightTint, t);
		out.splitBalance      = LerpScalar(a.splitBalance, b.splitBalance, t);

		// Lens & Impact Effects
		out.enableVignette     = a.enableVignette || b.enableVignette;
		out.vignetteIntensity  = LerpScalar(a.enableVignette ? a.vignetteIntensity : 0.0f, b.enableVignette ? b.vignetteIntensity : 0.0f, t);
		out.vignetteSmoothness = LerpScalar(a.vignetteSmoothness, b.vignetteSmoothness, t);
		out.vignetteColor      = DirectX::SimpleMath::Vector3::Lerp(a.vignetteColor, b.vignetteColor, t);

		out.enableChromaticAberration = a.enableChromaticAberration || b.enableChromaticAberration;
		out.chromaticAberration = LerpScalar(
			a.enableChromaticAberration ? a.chromaticAberration : 0.0f,
			b.enableChromaticAberration ? b.chromaticAberration : 0.0f,
			t);

		out.enableRadialBlur = a.enableRadialBlur || b.enableRadialBlur;
		out.radialBlurStrength = LerpScalar(
			a.enableRadialBlur ? a.radialBlurStrength : 0.0f,
			b.enableRadialBlur ? b.radialBlurStrength : 0.0f,
			t);
		out.radialBlurCenter = DirectX::SimpleMath::Vector2::Lerp(a.radialBlurCenter, b.radialBlurCenter, t);

		out.enableSharpen   = a.enableSharpen || b.enableSharpen;
		out.sharpenStrength = LerpScalar(a.enableSharpen ? a.sharpenStrength : 0.0f, b.enableSharpen ? b.sharpenStrength : 0.0f, t);

		out.enableFilmGrain    = a.enableFilmGrain || b.enableFilmGrain;
		out.filmGrainIntensity = LerpScalar(a.enableFilmGrain ? a.filmGrainIntensity : 0.0f, b.enableFilmGrain ? b.filmGrainIntensity : 0.0f, t);

		out.enableFXAA           = a.enableFXAA || b.enableFXAA;
		out.fxaaSubpix           = LerpScalar(a.enableFXAA ? a.fxaaSubpix : 0.0f, b.enableFXAA ? b.fxaaSubpix : 0.0f, t);
		out.fxaaEdgeThreshold    = LerpScalar(a.fxaaEdgeThreshold, b.fxaaEdgeThreshold, t);
		out.fxaaEdgeThresholdMin = LerpScalar(a.fxaaEdgeThresholdMin, b.fxaaEdgeThresholdMin, t);

		out.enableTAA             = a.enableTAA || b.enableTAA;
		out.taaBlendFactor        = LerpScalar(a.enableTAA ? a.taaBlendFactor : 0.0f, b.enableTAA ? b.taaBlendFactor : 0.0f, t);
		out.taaVarianceClampGamma = LerpScalar(a.taaVarianceClampGamma, b.taaVarianceClampGamma, t);

		return out;
	}

	void PostProcessSettings::ApplyPreset(PostProcessPreset preset)
	{
		*this = PostProcessSettings{};

		switch (preset)
		{
		case PostProcessPreset::DefaultCinematic:
			tonemapMode       = static_cast<int>(TonemapMode::ACESFilmic);
			enableSSAO        = true;
			ssaoIntensity     = 0.75f;
			enableBloom       = true;
			bloomThreshold    = 1.05f;
			bloomIntensity    = 0.28f;
			postExposure      = 0.05f;
			contrast          = 1.04f;
			saturation        = 1.04f;
			enableVignette    = true;
			vignetteIntensity = 0.22f;
			enableSharpen     = true;
			sharpenStrength   = 0.22f;
			break;

		case PostProcessPreset::DarkFantasyAsh:
			tonemapMode            = static_cast<int>(TonemapMode::ACESFilmic);
			enableSSAO             = true;
			ssaoIntensity          = 0.95f;
			enableFog              = true;
			enableVolumetricFog    = true;
			fogColor               = { 0.14f, 0.17f, 0.22f };
			fogInscatterColor      = { 0.95f, 0.78f, 0.52f };
			fogDensity             = 0.0042f;
			fogStartDistance       = 18.0f;
			fogMaxDistance         = 420.0f;
			fogBaseHeight          = 2.0f;
			fogHeightFalloff       = 0.045f;
			fogAnisotropy          = 0.60f;
			fogLightShaftIntensity = 1.45f;
			fogNoiseAmount         = 0.45f;
			enableWhiteBalance     = true;
			temperature            = -12.0f;
			tint                   = 4.0f;
			postExposure           = -0.05f;
			contrast               = 1.14f;
			saturation             = 0.86f;
			enableLiftGammaGain    = true;
			lift                   = { -0.02f, 0.00f, 0.03f, -0.01f };
			gamma                  = { 0.98f, 0.99f, 1.02f, 0.00f };
			gain                   = { 1.06f, 1.01f, 0.92f, 0.02f };
			enableBloom            = true;
			bloomThreshold         = 0.92f;
			bloomIntensity         = 0.36f;
			enableVignette         = true;
			vignetteIntensity      = 0.34f;
			enableFilmGrain        = true;
			filmGrainIntensity     = 0.025f;
			break;

		case PostProcessPreset::CrimsonBossArena:
			tonemapMode            = static_cast<int>(TonemapMode::ACESFilmic);
			enableSSAO             = true;
			ssaoIntensity          = 1.05f;
			enableFog              = true;
			enableVolumetricFog    = true;
			fogColor               = { 0.22f, 0.07f, 0.09f };
			fogInscatterColor      = { 1.00f, 0.38f, 0.22f };
			fogDensity             = 0.0050f;
			fogStartDistance       = 14.0f;
			fogMaxDistance         = 380.0f;
			fogBaseHeight          = 4.0f;
			fogHeightFalloff       = 0.04f;
			fogAnisotropy          = 0.65f;
			fogLightShaftIntensity = 1.75f;
			fogNoiseAmount         = 0.55f;
			enableWhiteBalance     = true;
			temperature            = 18.0f;
			tint                   = 16.0f;
			postExposure           = 0.10f;
			contrast               = 1.18f;
			saturation             = 1.12f;
			enableLiftGammaGain    = true;
			lift                   = { 0.03f, -0.02f, -0.01f, -0.02f };
			gamma                  = { 1.04f, 0.96f, 0.95f, 0.00f };
			gain                   = { 1.15f, 0.92f, 0.85f, 0.04f };
			enableBloom            = true;
			bloomThreshold         = 0.85f;
			bloomIntensity         = 0.45f;
			bloomTint              = { 1.0f, 0.78f, 0.68f };
			enableVignette         = true;
			vignetteIntensity      = 0.40f;
			vignetteColor          = { 0.12f, 0.01f, 0.02f };
			enableChromaticAberration = true;
			chromaticAberration    = 0.004f;
			break;

		case PostProcessPreset::GoldenOrder:
			tonemapMode            = static_cast<int>(TonemapMode::ACESFilmic);
			enableSSAO             = true;
			ssaoIntensity          = 0.70f;
			enableFog              = true;
			enableVolumetricFog    = true;
			fogColor               = { 0.28f, 0.24f, 0.15f };
			fogInscatterColor      = { 1.00f, 0.90f, 0.55f };
			fogDensity             = 0.0035f;
			fogLightShaftIntensity = 1.85f;
			enableWhiteBalance     = true;
			temperature            = 26.0f;
			tint                   = -4.0f;
			postExposure           = 0.22f;
			contrast               = 1.08f;
			saturation             = 1.10f;
			lift                   = { 0.01f, 0.00f, -0.02f, 0.0f };
			gamma                  = { 1.03f, 1.01f, 0.96f, 0.0f };
			gain                   = { 1.14f, 1.06f, 0.88f, 0.05f };
			enableBloom            = true;
			bloomThreshold         = 0.88f;
			bloomIntensity         = 0.42f;
			bloomTint              = { 1.0f, 0.93f, 0.75f };
			break;

		case PostProcessPreset::ColdMoonlight:
			tonemapMode            = static_cast<int>(TonemapMode::PBRNeutral);
			enableSSAO             = true;
			ssaoIntensity          = 0.90f;
			enableFog              = true;
			enableVolumetricFog    = true;
			fogColor               = { 0.08f, 0.14f, 0.26f };
			fogInscatterColor      = { 0.55f, 0.78f, 1.00f };
			fogDensity             = 0.0048f;
			fogLightShaftIntensity = 1.50f;
			enableWhiteBalance     = true;
			temperature            = -34.0f;
			tint                   = -6.0f;
			postExposure           = -0.08f;
			contrast               = 1.12f;
			saturation             = 0.88f;
			lift                   = { -0.03f, -0.01f, 0.04f, -0.01f };
			gamma                  = { 0.95f, 1.00f, 1.06f, 0.0f };
			gain                   = { 0.88f, 0.98f, 1.14f, 0.02f };
			enableBloom            = true;
			bloomThreshold         = 0.95f;
			bloomIntensity         = 0.34f;
			bloomTint              = { 0.78f, 0.90f, 1.0f };
			break;

		case PostProcessPreset::HighContrastNoir:
			tonemapMode            = static_cast<int>(TonemapMode::FilmicPunchy);
			enableSSAO             = true;
			ssaoIntensity          = 1.15f;
			postExposure           = 0.05f;
			contrast               = 1.38f;
			saturation             = 0.08f;
			lift                   = { 0.0f, 0.0f, 0.0f, -0.03f };
			gamma                  = { 0.96f, 0.96f, 0.98f, 0.0f };
			gain                   = { 1.12f, 1.10f, 1.06f, 0.04f };
			enableVignette         = true;
			vignetteIntensity      = 0.48f;
			enableFilmGrain        = true;
			filmGrainIntensity     = 0.06f;
			break;

		case PostProcessPreset::SoulRealm:
			tonemapMode               = static_cast<int>(TonemapMode::ACESFilmic);
			enablePostProcess         = true;
			enableWhiteBalance        = true;
			temperature               = -72.0f;
			tint                      = -8.0f;
			enableColorGrading        = true;
			postExposure              = -0.14f;
			contrast                  = 1.12f;
			saturation                = 0.52f;
			colorFilter               = { 0.52f, 0.82f, 1.32f };
			enableSplitToning         = true;
			shadowTint                = { 0.08f, 0.22f, 0.52f };
			highlightTint             = { 0.45f, 0.88f, 1.00f };
			splitBalance              = -0.15f;
			enableBloom               = true;
			bloomThreshold            = 0.85f;
			bloomIntensity            = 0.48f;
			bloomTint                 = { 0.42f, 0.82f, 1.00f };
			enableVignette            = true;
			vignetteSmoothness        = 0.62f;
			vignetteIntensity         = 0.46f;
			vignetteColor             = { 0.02f, 0.14f, 0.34f };
			enableChromaticAberration = true;
			chromaticAberration       = 0.0045f;
			enableRadialBlur          = false;
			radialBlurStrength        = 0.0f;
			break;
		}
	}

	nlohmann::json PostProcessSettings::ToJson() const
	{
		nlohmann::json j;
		j["EnablePostProcess"]   = enablePostProcess;
		j["TonemapMode"]         = tonemapMode;
		j["DebugViewMode"]       = debugViewMode;
		j["SplitScreenPosition"] = splitScreenPosition;

		j["EnableSSAO"]    = enableSSAO;
		j["SSAOIntensity"] = ssaoIntensity;
		j["SSAORadius"]    = ssaoRadius;
		j["SSAOBias"]      = ssaoBias;

		j["EnableFog"]              = enableFog;
		j["EnableVolumetricFog"]    = enableVolumetricFog;
		j["FogColor"]               = { fogColor.x, fogColor.y, fogColor.z };
		j["FogInscatterColor"]      = { fogInscatterColor.x, fogInscatterColor.y, fogInscatterColor.z };
		j["FogDensity"]             = fogDensity;
		j["FogStartDistance"]       = fogStartDistance;
		j["FogMaxDistance"]         = fogMaxDistance;
		j["FogBaseHeight"]          = fogBaseHeight;
		j["FogHeightFalloff"]       = fogHeightFalloff;
		j["FogAnisotropy"]          = fogAnisotropy;
		j["FogLightShaftIntensity"] = fogLightShaftIntensity;
		j["FogNoiseAmount"]         = fogNoiseAmount;
		j["FogNoiseScale"]          = fogNoiseScale;
		j["FogWindSpeed"]           = fogWindSpeed;
		j["FogRaymarchSteps"]       = fogRaymarchSteps;

		j["EnableBloom"]    = enableBloom;
		j["BloomThreshold"] = bloomThreshold;
		j["BloomSoftKnee"]  = bloomSoftKnee;
		j["BloomIntensity"] = bloomIntensity;
		j["BloomScatter"]   = bloomScatter;
		j["BloomTint"]      = { bloomTint.x, bloomTint.y, bloomTint.z };

		j["EnableWhiteBalance"] = enableWhiteBalance;
		j["Temperature"]        = temperature;
		j["Tint"]               = tint;

		j["EnableColorGrading"] = enableColorGrading;
		j["PostExposure"]       = postExposure;
		j["Contrast"]           = contrast;
		j["Saturation"]         = saturation;
		j["HueShift"]           = hueShift;
		j["ColorFilter"]        = { colorFilter.x, colorFilter.y, colorFilter.z };

		j["EnableLiftGammaGain"] = enableLiftGammaGain;
		j["Lift"]                = { lift.x, lift.y, lift.z, lift.w };
		j["Gamma"]               = { gamma.x, gamma.y, gamma.z, gamma.w };
		j["Gain"]                = { gain.x, gain.y, gain.z, gain.w };

		j["EnableSplitToning"] = enableSplitToning;
		j["ShadowTint"]        = { shadowTint.x, shadowTint.y, shadowTint.z };
		j["HighlightTint"]     = { highlightTint.x, highlightTint.y, highlightTint.z };
		j["SplitBalance"]      = splitBalance;

		j["EnableVignette"]     = enableVignette;
		j["VignetteIntensity"]  = vignetteIntensity;
		j["VignetteSmoothness"] = vignetteSmoothness;
		j["VignetteColor"]      = { vignetteColor.x, vignetteColor.y, vignetteColor.z };

		j["EnableChromaticAberration"] = enableChromaticAberration;
		j["ChromaticAberration"]       = chromaticAberration;

		j["EnableRadialBlur"]   = enableRadialBlur;
		j["RadialBlurStrength"] = radialBlurStrength;
		j["RadialBlurCenter"]   = { radialBlurCenter.x, radialBlurCenter.y };

		j["EnableSharpen"]   = enableSharpen;
		j["SharpenStrength"] = sharpenStrength;

		j["EnableFilmGrain"]    = enableFilmGrain;
		j["FilmGrainIntensity"] = filmGrainIntensity;

		j["EnableFXAA"]           = enableFXAA;
		j["FXAASubpix"]           = fxaaSubpix;
		j["FXAAEdgeThreshold"]    = fxaaEdgeThreshold;
		j["FXAAEdgeThresholdMin"] = fxaaEdgeThresholdMin;

		j["EnableTAA"]             = enableTAA;
		j["TAABlendFactor"]        = taaBlendFactor;
		j["TAAVarianceClampGamma"] = taaVarianceClampGamma;

		return j;
	}

	void PostProcessSettings::FromJson(const nlohmann::json& j)
	{
		if (j.contains("EnablePostProcess"))   enablePostProcess   = j["EnablePostProcess"].get<bool>();
		if (j.contains("TonemapMode"))         tonemapMode         = j["TonemapMode"].get<int>();
		if (j.contains("DebugViewMode"))       debugViewMode       = j["DebugViewMode"].get<int>();
		if (j.contains("SplitScreenPosition")) splitScreenPosition = j["SplitScreenPosition"].get<float>();

		if (j.contains("EnableSSAO"))    enableSSAO    = j["EnableSSAO"].get<bool>();
		if (j.contains("SSAOIntensity")) ssaoIntensity = j["SSAOIntensity"].get<float>();
		if (j.contains("SSAORadius"))    ssaoRadius    = j["SSAORadius"].get<float>();
		if (j.contains("SSAOBias"))      ssaoBias      = j["SSAOBias"].get<float>();

		if (j.contains("EnableFog"))              enableFog              = j["EnableFog"].get<bool>();
		if (j.contains("EnableVolumetricFog"))    enableVolumetricFog    = j["EnableVolumetricFog"].get<bool>();
		if (j.contains("FogColor") && j["FogColor"].is_array() && j["FogColor"].size() >= 3)
			fogColor = { j["FogColor"][0].get<float>(), j["FogColor"][1].get<float>(), j["FogColor"][2].get<float>() };
		if (j.contains("FogInscatterColor") && j["FogInscatterColor"].is_array() && j["FogInscatterColor"].size() >= 3)
			fogInscatterColor = { j["FogInscatterColor"][0].get<float>(), j["FogInscatterColor"][1].get<float>(), j["FogInscatterColor"][2].get<float>() };
		if (j.contains("FogDensity"))             fogDensity             = j["FogDensity"].get<float>();
		if (j.contains("FogStartDistance"))       fogStartDistance       = j["FogStartDistance"].get<float>();
		if (j.contains("FogMaxDistance"))         fogMaxDistance         = j["FogMaxDistance"].get<float>();
		if (j.contains("FogBaseHeight"))          fogBaseHeight          = j["FogBaseHeight"].get<float>();
		if (j.contains("FogHeightFalloff"))       fogHeightFalloff       = j["FogHeightFalloff"].get<float>();
		if (j.contains("FogAnisotropy"))          fogAnisotropy          = j["FogAnisotropy"].get<float>();
		if (j.contains("FogLightShaftIntensity")) fogLightShaftIntensity = j["FogLightShaftIntensity"].get<float>();
		if (j.contains("FogNoiseAmount"))         fogNoiseAmount         = j["FogNoiseAmount"].get<float>();
		if (j.contains("FogNoiseScale"))          fogNoiseScale          = j["FogNoiseScale"].get<float>();
		if (j.contains("FogWindSpeed"))           fogWindSpeed           = j["FogWindSpeed"].get<float>();
		if (j.contains("FogRaymarchSteps"))       fogRaymarchSteps       = j["FogRaymarchSteps"].get<int>();

		if (j.contains("EnableBloom"))    enableBloom    = j["EnableBloom"].get<bool>();
		if (j.contains("BloomThreshold")) bloomThreshold = j["BloomThreshold"].get<float>();
		if (j.contains("BloomSoftKnee"))  bloomSoftKnee  = j["BloomSoftKnee"].get<float>();
		if (j.contains("BloomIntensity")) bloomIntensity = j["BloomIntensity"].get<float>();
		if (j.contains("BloomScatter"))   bloomScatter   = j["BloomScatter"].get<float>();
		if (j.contains("BloomTint") && j["BloomTint"].is_array() && j["BloomTint"].size() >= 3)
			bloomTint = { j["BloomTint"][0].get<float>(), j["BloomTint"][1].get<float>(), j["BloomTint"][2].get<float>() };

		if (j.contains("EnableWhiteBalance")) enableWhiteBalance = j["EnableWhiteBalance"].get<bool>();
		if (j.contains("Temperature"))        temperature        = j["Temperature"].get<float>();
		if (j.contains("Tint"))               tint               = j["Tint"].get<float>();

		if (j.contains("EnableColorGrading")) enableColorGrading = j["EnableColorGrading"].get<bool>();
		if (j.contains("PostExposure"))       postExposure       = j["PostExposure"].get<float>();
		if (j.contains("Contrast"))           contrast           = j["Contrast"].get<float>();
		if (j.contains("Saturation"))         saturation         = j["Saturation"].get<float>();
		if (j.contains("HueShift"))           hueShift           = j["HueShift"].get<float>();
		if (j.contains("ColorFilter") && j["ColorFilter"].is_array() && j["ColorFilter"].size() >= 3)
			colorFilter = { j["ColorFilter"][0].get<float>(), j["ColorFilter"][1].get<float>(), j["ColorFilter"][2].get<float>() };

		if (j.contains("EnableLiftGammaGain")) enableLiftGammaGain = j["EnableLiftGammaGain"].get<bool>();
		if (j.contains("Lift") && j["Lift"].is_array() && j["Lift"].size() >= 4)
			lift = { j["Lift"][0].get<float>(), j["Lift"][1].get<float>(), j["Lift"][2].get<float>(), j["Lift"][3].get<float>() };
		if (j.contains("Gamma") && j["Gamma"].is_array() && j["Gamma"].size() >= 4)
			gamma = { j["Gamma"][0].get<float>(), j["Gamma"][1].get<float>(), j["Gamma"][2].get<float>(), j["Gamma"][3].get<float>() };
		if (j.contains("Gain") && j["Gain"].is_array() && j["Gain"].size() >= 4)
			gain = { j["Gain"][0].get<float>(), j["Gain"][1].get<float>(), j["Gain"][2].get<float>(), j["Gain"][3].get<float>() };

		if (j.contains("EnableSplitToning")) enableSplitToning = j["EnableSplitToning"].get<bool>();
		if (j.contains("ShadowTint") && j["ShadowTint"].is_array() && j["ShadowTint"].size() >= 3)
			shadowTint = { j["ShadowTint"][0].get<float>(), j["ShadowTint"][1].get<float>(), j["ShadowTint"][2].get<float>() };
		if (j.contains("HighlightTint") && j["HighlightTint"].is_array() && j["HighlightTint"].size() >= 3)
			highlightTint = { j["HighlightTint"][0].get<float>(), j["HighlightTint"][1].get<float>(), j["HighlightTint"][2].get<float>() };
		if (j.contains("SplitBalance")) splitBalance = j["SplitBalance"].get<float>();

		if (j.contains("EnableVignette"))     enableVignette     = j["EnableVignette"].get<bool>();
		if (j.contains("VignetteIntensity"))  vignetteIntensity  = j["VignetteIntensity"].get<float>();
		if (j.contains("VignetteSmoothness")) vignetteSmoothness = j["VignetteSmoothness"].get<float>();
		if (j.contains("VignetteColor") && j["VignetteColor"].is_array() && j["VignetteColor"].size() >= 3)
			vignetteColor = { j["VignetteColor"][0].get<float>(), j["VignetteColor"][1].get<float>(), j["VignetteColor"][2].get<float>() };

		if (j.contains("EnableChromaticAberration")) enableChromaticAberration = j["EnableChromaticAberration"].get<bool>();
		if (j.contains("ChromaticAberration"))       chromaticAberration       = j["ChromaticAberration"].get<float>();

		if (j.contains("EnableRadialBlur"))   enableRadialBlur   = j["EnableRadialBlur"].get<bool>();
		if (j.contains("RadialBlurStrength")) radialBlurStrength = j["RadialBlurStrength"].get<float>();
		if (j.contains("RadialBlurCenter") && j["RadialBlurCenter"].is_array() && j["RadialBlurCenter"].size() >= 2)
			radialBlurCenter = { j["RadialBlurCenter"][0].get<float>(), j["RadialBlurCenter"][1].get<float>() };

		if (j.contains("EnableSharpen"))   enableSharpen   = j["EnableSharpen"].get<bool>();
		if (j.contains("SharpenStrength")) sharpenStrength = j["SharpenStrength"].get<float>();

		if (j.contains("EnableFilmGrain"))    enableFilmGrain    = j["EnableFilmGrain"].get<bool>();
		if (j.contains("FilmGrainIntensity")) filmGrainIntensity = j["FilmGrainIntensity"].get<float>();

		if (j.contains("EnableFXAA"))           enableFXAA           = j["EnableFXAA"].get<bool>();
		if (j.contains("FXAASubpix"))           fxaaSubpix           = j["FXAASubpix"].get<float>();
		if (j.contains("FXAAEdgeThreshold"))    fxaaEdgeThreshold    = j["FXAAEdgeThreshold"].get<float>();
		if (j.contains("FXAAEdgeThresholdMin")) fxaaEdgeThresholdMin = j["FXAAEdgeThresholdMin"].get<float>();

		if (j.contains("EnableTAA"))             enableTAA             = j["EnableTAA"].get<bool>();
		if (j.contains("TAABlendFactor"))        taaBlendFactor        = j["TAABlendFactor"].get<float>();
		if (j.contains("TAAVarianceClampGamma")) taaVarianceClampGamma = j["TAAVarianceClampGamma"].get<float>();
	}

	bool PostProcessSettings::SaveToFile(const std::string& filePath) const
	{
		try
		{
			std::filesystem::path p(filePath);
			if (p.has_parent_path())
			{
				std::filesystem::create_directories(p.parent_path());
			}
			std::ofstream ofs(filePath);
			if (!ofs.is_open()) return false;
			ofs << ToJson().dump(4);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool PostProcessSettings::LoadFromFile(const std::string& filePath)
	{
		try
		{
			std::ifstream ifs(filePath);
			if (!ifs.is_open()) return false;
			nlohmann::json j;
			ifs >> j;
			FromJson(j);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	PostProcessVolumeComponent::PostProcessVolumeComponent(Actor* owner)
		: IComponent(owner)
	{
	}

	void PostProcessVolumeComponent::Update(float deltaTime)
	{
		if (m_pulseTimer > 0.0f)
		{
			m_pulseTimer -= deltaTime;
			if (m_pulseTimer < 0.0f)
			{
				m_pulseTimer = 0.0f;
			}
		}
	}

	void PostProcessVolumeComponent::TriggerImpactPulse(float chromaticPeak, float radialBlurPeak, float exposurePeak, float duration)
	{
		m_pulseChromaticPeak  = chromaticPeak;
		m_pulseRadialBlurPeak = radialBlurPeak;
		m_pulseExposurePeak   = exposurePeak;
		m_pulseDuration       = std::max(0.01f, duration);
		m_pulseTimer          = m_pulseDuration;
	}

	PostProcessSettings PostProcessVolumeComponent::GetEffectiveSettings() const noexcept
	{
		PostProcessSettings effective = m_settings;
		if (m_pulseTimer > 0.0f && m_pulseDuration > 0.0f)
		{
			float env = std::clamp(m_pulseTimer / m_pulseDuration, 0.0f, 1.0f);
			env = env * env; // Smooth quadratic decay
			if (m_pulseChromaticPeak > 0.0f)
			{
				effective.enableChromaticAberration = true;
				effective.chromaticAberration += m_pulseChromaticPeak * env;
			}
			if (m_pulseRadialBlurPeak > 0.0f)
			{
				effective.enableRadialBlur = true;
				effective.radialBlurStrength += m_pulseRadialBlurPeak * env;
			}
			effective.postExposure += m_pulseExposurePeak * env;
		}
		return effective;
	}

	bool PostProcessVolumeComponent::ShouldEvaluateForViewer(ActorID activeViewerID) const noexcept
	{
		if (!m_owner || !m_owner->IsActive()) return false;
		if (m_activationScope == PostProcessActivationScope::ActiveViewerOnly)
		{
			return (activeViewerID != INVALID_ACTOR_ID && m_owner->GetID() == activeViewerID);
		}
		return true;
	}

	float PostProcessVolumeComponent::ComputeSpatialWeight(const DirectX::SimpleMath::Vector3& cameraPos) const
	{
		if (!m_owner || !m_owner->IsActive()) return 0.0f;

		float masterW = std::clamp(m_blendWeight, 0.0f, 1.0f);
		if (masterW <= 0.0001f) return 0.0f;
		// Actor-bound scopes (ActorActive / ActiveViewerOnly) apply scene-wide whenever their actor condition passes.
		if (m_activationScope != PostProcessActivationScope::Spatial || m_isGlobal) return masterW;

		float signedDistOutside = 0.0f;
		bool evaluatedCollider  = false;

		// Check if the Actor has an AABBColliderComponent to define box volume bounds
		if (auto* aabbComp = m_owner->GetComponent<AABBColliderComponent>())
		{
			const auto& box = aabbComp->GetWorldAABB();
			float dx = std::max(0.0f, std::abs(cameraPos.x - box.Center.x) - box.Extents.x);
			float dy = std::max(0.0f, std::abs(cameraPos.y - box.Center.y) - box.Extents.y);
			float dz = std::max(0.0f, std::abs(cameraPos.z - box.Center.z) - box.Extents.z);
			signedDistOutside = std::sqrt(dx * dx + dy * dy + dz * dz);
			evaluatedCollider = true;
		}
		else if (auto* sphereComp = m_owner->GetComponent<SphereColliderComponent>())
		{
			const auto& sph = sphereComp->GetWorldSphere();
			float dist = DirectX::SimpleMath::Vector3::Distance(cameraPos, sph.Center);
			signedDistOutside = std::max(0.0f, dist - sph.Radius);
			evaluatedCollider = true;
		}

		if (!evaluatedCollider)
		{
			DirectX::SimpleMath::Vector3 volCenter = DirectX::SimpleMath::Vector3::Zero;
			if (auto* trans = m_owner->GetComponent<TransformComponent>())
			{
				volCenter = trans->GetWorldMatrix().Translation();
			}
			float dist = DirectX::SimpleMath::Vector3::Distance(cameraPos, volCenter);
			signedDistOutside = std::max(0.0f, dist - std::max(0.0f, m_blendRadius));
		}

		if (signedDistOutside <= 0.0f)
		{
			return masterW;
		}

		float falloffDist = std::max(0.01f, m_blendDistance);
		if (signedDistOutside >= falloffDist)
		{
			return 0.0f;
		}

		float t = 1.0f - (signedDistOutside / falloffDist);
		// Smoothstep falloff for seamless spatial transitions
		float smoothT = t * t * (3.0f - 2.0f * t);
		return smoothT * masterW;
	}

	nlohmann::json PostProcessVolumeComponent::Serialize()
	{
		nlohmann::json data;
		data["ActivationScope"] = static_cast<int>(m_activationScope);
		data["OverrideGlobal"]  = m_overrideGlobal;
		data["IsGlobal"]        = m_isGlobal;
		data["Priority"]        = m_priority;
		data["BlendRadius"]     = m_blendRadius;
		data["BlendDistance"]   = m_blendDistance;
		data["BlendWeight"]     = m_blendWeight;
		data["Settings"]        = m_settings.ToJson();
		return data;
	}

	void PostProcessVolumeComponent::Deserialize(const nlohmann::json& data)
	{
		if (data.contains("ActivationScope"))
		{
			int rawScope = data["ActivationScope"].get<int>();
			rawScope = std::clamp(rawScope, 0, static_cast<int>(PostProcessActivationScope::ActiveViewerOnly));
			m_activationScope = static_cast<PostProcessActivationScope>(rawScope);
		}
		if (data.contains("OverrideGlobal")) m_overrideGlobal = data["OverrideGlobal"].get<bool>();
		if (data.contains("IsGlobal"))       m_isGlobal       = data["IsGlobal"].get<bool>();
		if (data.contains("Priority"))       m_priority       = data["Priority"].get<int>();
		if (data.contains("BlendRadius"))    m_blendRadius    = data["BlendRadius"].get<float>();
		if (data.contains("BlendDistance"))  m_blendDistance  = data["BlendDistance"].get<float>();
		if (data.contains("BlendWeight"))    m_blendWeight    = data["BlendWeight"].get<float>();
		if (data.contains("Settings"))       m_settings.FromJson(data["Settings"]);
	}

	void PostProcessVolumeComponent::DrawSettingsEditorGUI(PostProcessSettings& settings, const char* idScope)
	{
#if HEIN_WITH_EDITOR
		ImGui::PushID(idScope);

		// ------------------------------------------------------------------
		// MASTER TOGGLE & BUFFER VISUALIZER BAR
		// ------------------------------------------------------------------
		ImGui::Checkbox("Enable Post-Process Pipeline", &settings.enablePostProcess);

		const char* debugModes[] = {
			"Final Lit (Post-Processed)",
			"Raw Scene HDR (Pre-PostProcess)",
			"Scene Linear Depth",
			"SSAO Contact Occlusion Mask",
			"Atmospheric / Volumetric Fog Only",
			"Bloom Bright-Pass Extract",
			"Luminance / Exposure Heat-Map",
			"Split-Screen Wipe (Before vs After)"
		};
		ImGui::Combo("Render View Mode", &settings.debugViewMode, debugModes, IM_ARRAYSIZE(debugModes));

		if (settings.debugViewMode == static_cast<int>(RenderDebugViewMode::SplitComparison))
		{
			ImGui::SliderFloat("Split Wipe Position", &settings.splitScreenPosition, 0.0f, 1.0f, "Left: Raw | %.2f | Right: Graded");
		}

		const char* tonemapModes[] = {
			"ACES Filmic (Cinematic S-Curve)",
			"PBR Neutral (True Hue Fidelity)",
			"Filmic Punchy (High-Contrast Rolloff)",
			"Smooth Compression (Reinhard Soft Shoulder)",
			"None (Linear Clamped)"
		};
		ImGui::Combo("Tonemapper Curve", &settings.tonemapMode, tonemapModes, IM_ARRAYSIZE(tonemapModes));

		ImGui::Separator();

		// ------------------------------------------------------------------
		// ONE-CLICK CINEMATIC PRESETS & JSON PROFILE SAVE/LOAD
		// ------------------------------------------------------------------
		ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Cinematic Look Presets:");
		float availW = ImGui::GetContentRegionAvail().x;
		float btnW = std::max(72.0f, (availW - 10.0f) / 3.0f);

		if (ImGui::Button("Default ACES", ImVec2(btnW, 24.0f)))
			settings.ApplyPreset(PostProcessPreset::DefaultCinematic);
		ImGui::SameLine();
		if (ImGui::Button("Dark Ash", ImVec2(btnW, 24.0f)))
			settings.ApplyPreset(PostProcessPreset::DarkFantasyAsh);
		ImGui::SameLine();
		if (ImGui::Button("Crimson Arena", ImVec2(btnW, 24.0f)))
			settings.ApplyPreset(PostProcessPreset::CrimsonBossArena);

		if (ImGui::Button("Golden Order", ImVec2(btnW, 24.0f)))
			settings.ApplyPreset(PostProcessPreset::GoldenOrder);
		ImGui::SameLine();
		if (ImGui::Button("Cold Moonlight", ImVec2(btnW, 24.0f)))
			settings.ApplyPreset(PostProcessPreset::ColdMoonlight);
		ImGui::SameLine();
		if (ImGui::Button("Noir Contrast", ImVec2(btnW, 24.0f)))
			settings.ApplyPreset(PostProcessPreset::HighContrastNoir);
		if (ImGui::Button("Soul Realm", ImVec2(-1.0f, 24.0f)))
			settings.ApplyPreset(PostProcessPreset::SoulRealm);

		static char s_profileFileName[128] = "CustomLook.json";
		ImGui::SetNextItemWidth(availW * 0.48f);
		ImGui::InputText("##ProfileFile", s_profileFileName, sizeof(s_profileFileName));
		ImGui::SameLine();
		if (ImGui::Button("Save JSON", ImVec2(availW * 0.24f, 0.0f)))
		{
			std::string path = AssetRegistry::ResolveWritePath(std::string("Resources/Data/PostProcess/") + s_profileFileName);
			settings.SaveToFile(path);
		}
		ImGui::SameLine();
		if (ImGui::Button("Load JSON", ImVec2(-1.0f, 0.0f)))
		{
			std::string path = AssetRegistry::ResolvePath(std::string("Resources/Data/PostProcess/") + s_profileFileName);
			settings.LoadFromFile(path);
		}

		ImGui::Separator();

		// ------------------------------------------------------------------
		// DAVINCI 3-WAY COLOR GRADING WHEELS (LIFT / GAMMA / GAIN)
		// ------------------------------------------------------------------
		if (ImGui::CollapsingHeader("3-Way Color Grading Wheels (Shadows / Midtones / Highlights)", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Enable Lift / Gamma / Gain Wheels", &settings.enableLiftGammaGain);

			ImGuiColorEditFlags wheelFlags =
				ImGuiColorEditFlags_PickerHueWheel |
				ImGuiColorEditFlags_NoSidePreview |
				ImGuiColorEditFlags_NoInputs |
				ImGuiColorEditFlags_NoAlpha |
				ImGuiColorEditFlags_Float;

			float colWidth = std::max(85.0f, (ImGui::GetContentRegionAvail().x - 16.0f) / 3.0f);

			ImGui::Columns(3, "ColorWheelsGrid", false);

			// Wheel: Shadows (Lift)
			ImGui::TextColored(ImVec4(0.65f, 0.78f, 1.0f, 1.0f), "Shadows (Lift)");
			// Map Lift [-0.5..+0.5] around neutral 0.5 for intuitive hue wheel picking
			float liftWheel[3] = {
				std::clamp(settings.lift.x + 0.5f, 0.0f, 1.0f),
				std::clamp(settings.lift.y + 0.5f, 0.0f, 1.0f),
				std::clamp(settings.lift.z + 0.5f, 0.0f, 1.0f)
			};
			ImGui::SetNextItemWidth(colWidth);
			if (ImGui::ColorPicker3("##LiftWheel", liftWheel, wheelFlags))
			{
				settings.lift.x = liftWheel[0] - 0.5f;
				settings.lift.y = liftWheel[1] - 0.5f;
				settings.lift.z = liftWheel[2] - 0.5f;
			}
			ImGui::SetNextItemWidth(colWidth);
			ImGui::SliderFloat("##LiftMaster", &settings.lift.w, -0.35f, 0.35f, "Lum: %.2f");
			if (ImGui::Button("Reset Lift", ImVec2(colWidth, 20.0f)))
			{
				settings.lift = { 0.0f, 0.0f, 0.0f, 0.0f };
			}
			ImGui::NextColumn();

			// Wheel: Midtones (Gamma)
			ImGui::TextColored(ImVec4(0.85f, 0.90f, 0.85f, 1.0f), "Midtones (Gamma)");
			float gammaWheel[3] = {
				std::clamp(settings.gamma.x * 0.5f, 0.0f, 1.0f),
				std::clamp(settings.gamma.y * 0.5f, 0.0f, 1.0f),
				std::clamp(settings.gamma.z * 0.5f, 0.0f, 1.0f)
			};
			ImGui::SetNextItemWidth(colWidth);
			if (ImGui::ColorPicker3("##GammaWheel", gammaWheel, wheelFlags))
			{
				settings.gamma.x = std::max(0.1f, gammaWheel[0] * 2.0f);
				settings.gamma.y = std::max(0.1f, gammaWheel[1] * 2.0f);
				settings.gamma.z = std::max(0.1f, gammaWheel[2] * 2.0f);
			}
			ImGui::SetNextItemWidth(colWidth);
			ImGui::SliderFloat("##GammaMaster", &settings.gamma.w, -0.50f, 0.50f, "Lum: %.2f");
			if (ImGui::Button("Reset Gamma", ImVec2(colWidth, 20.0f)))
			{
				settings.gamma = { 1.0f, 1.0f, 1.0f, 0.0f };
			}
			ImGui::NextColumn();

			// Wheel: Highlights (Gain)
			ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.60f, 1.0f), "Highlights (Gain)");
			float gainWheel[3] = {
				std::clamp(settings.gain.x * 0.5f, 0.0f, 1.0f),
				std::clamp(settings.gain.y * 0.5f, 0.0f, 1.0f),
				std::clamp(settings.gain.z * 0.5f, 0.0f, 1.0f)
			};
			ImGui::SetNextItemWidth(colWidth);
			if (ImGui::ColorPicker3("##GainWheel", gainWheel, wheelFlags))
			{
				settings.gain.x = std::max(0.0f, gainWheel[0] * 2.0f);
				settings.gain.y = std::max(0.0f, gainWheel[1] * 2.0f);
				settings.gain.z = std::max(0.0f, gainWheel[2] * 2.0f);
			}
			ImGui::SetNextItemWidth(colWidth);
			ImGui::SliderFloat("##GainMaster", &settings.gain.w, -0.50f, 0.50f, "Lum: %.2f");
			if (ImGui::Button("Reset Gain", ImVec2(colWidth, 20.0f)))
			{
				settings.gain = { 1.0f, 1.0f, 1.0f, 0.0f };
			}

			ImGui::Columns(1);
		}

		// ------------------------------------------------------------------
		// WHITE BALANCE, EXPOSURE & COLOR ADJUSTMENTS
		// ------------------------------------------------------------------
		if (ImGui::CollapsingHeader("White Balance & Global Color Adjustments", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Enable White Balance", &settings.enableWhiteBalance);
			ImGui::SliderFloat("Temperature (Cool / Warm)", &settings.temperature, -100.0f, 100.0f, "%.1f");
			ImGui::SliderFloat("Tint (Green / Magenta)", &settings.tint, -100.0f, 100.0f, "%.1f");

			ImGui::Separator();
			ImGui::Checkbox("Enable Global Color Grading", &settings.enableColorGrading);
			ImGui::SliderFloat("Post Exposure (EV)", &settings.postExposure, -4.0f, 4.0f, "%+.2f EV");
			ImGui::SliderFloat("Contrast", &settings.contrast, 0.25f, 2.25f, "%.2f");
			ImGui::SliderFloat("Saturation", &settings.saturation, 0.0f, 2.0f, "%.2f");
			ImGui::SliderFloat("Hue Shift (Deg)", &settings.hueShift, -180.0f, 180.0f, "%.1f deg");
			ImGui::ColorEdit3("HDR Color Filter", &settings.colorFilter.x);

			ImGui::Separator();
			ImGui::Checkbox("Enable Split Toning", &settings.enableSplitToning);
			if (settings.enableSplitToning)
			{
				ImGui::ColorEdit3("Shadow Split Tint", &settings.shadowTint.x);
				ImGui::ColorEdit3("Highlight Split Tint", &settings.highlightTint.x);
				ImGui::SliderFloat("Split Balance", &settings.splitBalance, -1.0f, 1.0f, "%.2f");
			}
		}

		// ------------------------------------------------------------------
		// UNIFIED ATMOSPHERIC & VOLUMETRIC FOG (GOD RAYS + HEIGHT FALLOFF)
		// ------------------------------------------------------------------
		if (ImGui::CollapsingHeader("Atmospheric & Volumetric Fog (God Rays & Height Mist)", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Enable Atmospheric Fog", &settings.enableFog);
			ImGui::SameLine();
			ImGui::Checkbox("Volumetric Raymarching (God Rays)", &settings.enableVolumetricFog);

			ImGui::ColorEdit3("Ambient Mist Color", &settings.fogColor.x);
			ImGui::ColorEdit3("Light Shaft / Sun Glow Color", &settings.fogInscatterColor.x);
			ImGui::SliderFloat("Fog Density", &settings.fogDensity, 0.0f, 0.04f, "%.4f");
			ImGui::SliderFloat("Start Distance", &settings.fogStartDistance, 0.0f, 150.0f, "%.1f m");
			ImGui::SliderFloat("Max Distance", &settings.fogMaxDistance, 40.0f, 1200.0f, "%.1f m");
			ImGui::SliderFloat("Ground Mist Base Y", &settings.fogBaseHeight, -50.0f, 100.0f, "%.1f m");
			ImGui::SliderFloat("Height Falloff", &settings.fogHeightFalloff, 0.001f, 0.25f, "%.3f");
			ImGui::SliderFloat("Directional Anisotropy (g)", &settings.fogAnisotropy, -0.85f, 0.88f, "%.2f");
			ImGui::SliderFloat("God-Ray Shaft Intensity", &settings.fogLightShaftIntensity, 0.0f, 4.0f, "%.2f");

			if (settings.enableVolumetricFog)
			{
				ImGui::SliderFloat("3D Mist Turbulence", &settings.fogNoiseAmount, 0.0f, 1.0f, "%.2f");
				ImGui::SliderFloat("Turbulence Scale", &settings.fogNoiseScale, 0.005f, 0.25f, "%.3f");
				ImGui::SliderFloat("Wind Drift Speed", &settings.fogWindSpeed, 0.0f, 3.0f, "%.2f");
				ImGui::SliderInt("Raymarch Quality Steps", &settings.fogRaymarchSteps, 8, 32);
			}
		}

		// ------------------------------------------------------------------
		// DEPTH-RECONSTRUCTED SSAO & DUAL-FILTER 4-MIP HDR BLOOM
		// ------------------------------------------------------------------
		if (ImGui::CollapsingHeader("Depth SSAO & Dual-Filter 4-Mip HDR Bloom", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Enable Screen-Space Ambient Occlusion (SSAO)", &settings.enableSSAO);
			if (settings.enableSSAO)
			{
				ImGui::SliderFloat("SSAO Intensity", &settings.ssaoIntensity, 0.0f, 2.5f, "%.2f");
				ImGui::SliderFloat("SSAO Sample Radius", &settings.ssaoRadius, 0.05f, 2.0f, "%.2f");
				ImGui::SliderFloat("SSAO Depth Bias", &settings.ssaoBias, 0.001f, 0.15f, "%.3f");
			}

			ImGui::Separator();
			ImGui::Checkbox("Enable 4-Mip HDR Bloom", &settings.enableBloom);
			if (settings.enableBloom)
			{
				ImGui::SliderFloat("Bloom HDR Threshold", &settings.bloomThreshold, 0.1f, 3.5f, "%.2f");
				ImGui::SliderFloat("Bloom Soft Knee", &settings.bloomSoftKnee, 0.0f, 1.0f, "%.2f");
				ImGui::SliderFloat("Bloom Intensity", &settings.bloomIntensity, 0.0f, 2.0f, "%.2f");
				ImGui::SliderFloat("Bloom Mip Scatter", &settings.bloomScatter, 0.1f, 0.95f, "%.2f");
				ImGui::ColorEdit3("Bloom Tint", &settings.bloomTint.x);
			}
		}

		// ------------------------------------------------------------------
		// LENS, VIGNETTE, CHROMATIC ABERRATION, RADIAL BLUR, CAS SHARPEN
		// ------------------------------------------------------------------
		if (ImGui::CollapsingHeader("Lens, Impact & Sharpness (Vignette / CA / Radial Blur / CAS)"))
		{
			ImGui::Checkbox("Enable Vignette", &settings.enableVignette);
			if (settings.enableVignette)
			{
				ImGui::SliderFloat("Vignette Intensity", &settings.vignetteIntensity, 0.0f, 1.0f, "%.2f");
				ImGui::SliderFloat("Vignette Smoothness", &settings.vignetteSmoothness, 0.05f, 1.0f, "%.2f");
				ImGui::ColorEdit3("Vignette Color", &settings.vignetteColor.x);
			}

			ImGui::Separator();
			ImGui::Checkbox("Enable Chromatic Aberration", &settings.enableChromaticAberration);
			if (settings.enableChromaticAberration)
			{
				ImGui::SliderFloat("Chromatic Fringe", &settings.chromaticAberration, 0.0f, 0.05f, "%.4f");
			}

			ImGui::Separator();
			ImGui::Checkbox("Enable Radial Impact Blur", &settings.enableRadialBlur);
			if (settings.enableRadialBlur)
			{
				ImGui::SliderFloat("Radial Blur Strength", &settings.radialBlurStrength, 0.0f, 0.15f, "%.3f");
				ImGui::SliderFloat2("Radial Blur Center UV", &settings.radialBlurCenter.x, 0.0f, 1.0f, "%.2f");
			}

			ImGui::Separator();
			ImGui::Checkbox("Enable Contrast-Adaptive Sharpening (CAS)", &settings.enableSharpen);
			if (settings.enableSharpen)
			{
				ImGui::SliderFloat("Sharpen Strength", &settings.sharpenStrength, 0.0f, 1.0f, "%.2f");
			}

			ImGui::Separator();
			ImGui::Checkbox("Enable Film Grain", &settings.enableFilmGrain);
			if (settings.enableFilmGrain)
			{
				ImGui::SliderFloat("Film Grain Intensity", &settings.filmGrainIntensity, 0.0f, 0.25f, "%.3f");
			}

			ImGui::Separator();
			ImGui::Checkbox("Enable Temporal Anti-Aliasing (TAA)", &settings.enableTAA);
			if (settings.enableTAA)
			{
				ImGui::SliderFloat("TAA History Weight", &settings.taaBlendFactor, 0.50f, 0.96f, "%.2f");
				ImGui::SliderFloat("TAA Variance Clamp Gamma", &settings.taaVarianceClampGamma, 0.75f, 2.0f, "%.2f");
			}

			ImGui::Separator();
			ImGui::Checkbox("Enable Anti-Aliasing (Tone-Weighted FXAA)", &settings.enableFXAA);
			if (settings.enableFXAA)
			{
				ImGui::SliderFloat("FXAA Subpixel Smoothing", &settings.fxaaSubpix, 0.0f, 1.0f, "%.2f");
				ImGui::SliderFloat("FXAA Edge Threshold", &settings.fxaaEdgeThreshold, 0.063f, 0.333f, "%.3f");
				ImGui::SliderFloat("FXAA Dark Threshold", &settings.fxaaEdgeThresholdMin, 0.015f, 0.083f, "%.3f");
			}
		}

		ImGui::PopID();
#else
		(void)settings;
		(void)idScope;
#endif
	}

	void PostProcessVolumeComponent::OnInspectorGUI(GameContext& /*gameContext*/)
	{
#if HEIN_WITH_EDITOR
		if (ImGui::CollapsingHeader("PostProcessVolumeComponent", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Volume Scope & Priority Override:");
			const char* scopeLabels[] = {
				"Spatial (Global / Local Zone)",
				"Actor Active (Follows Owner Active)",
				"Active Viewer Only (Controlled Actor)"
			};
			int scopeIdx = static_cast<int>(m_activationScope);
			if (ImGui::Combo("Activation Scope", &scopeIdx, scopeLabels, IM_ARRAYSIZE(scopeLabels)))
			{
				m_activationScope = static_cast<PostProcessActivationScope>(scopeIdx);
			}
			ImGui::Checkbox("Override Global Volume (Exclusive)", &m_overrideGlobal);
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("When active, suppresses lower-priority / Global volumes (zero extra GPU passes).");
			}
			ImGui::InputInt("Volume Priority", &m_priority);
			ImGui::SliderFloat("Master Blend Weight", &m_blendWeight, 0.0f, 1.0f, "%.2f");

			if (m_activationScope == PostProcessActivationScope::Spatial)
			{
				ImGui::Checkbox("Is Global (Unbound Whole Scene)", &m_isGlobal);
				if (!m_isGlobal)
				{
					ImGui::SliderFloat("Inner Sphere Radius", &m_blendRadius, 1.0f, 500.0f, "%.1f m");
					ImGui::SliderFloat("Outer Falloff Distance", &m_blendDistance, 0.5f, 200.0f, "%.1f m");
					ImGui::TextDisabled("(Tip: Add an AABB or Sphere Collider to use exact box/sphere bounds)");
				}
			}

			if (ImGui::Button("Test Combat Impact Pulse", ImVec2(-1.0f, 24.0f)))
			{
				TriggerImpactPulse(0.018f, 0.045f, 0.35f, 0.35f);
			}

			ImGui::Separator();
			DrawSettingsEditorGUI(m_settings, "VolumeInspector");
		}
#endif
	}
}
