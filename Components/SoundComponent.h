#pragma once
#include "Components/IComponent.h"
#include "Assets/AssetTypes.h"
#include "System/AudioSystem.h"
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace HEIN
{
	/**
	 * @struct SoundCueEntry
	 * @brief Serializable configuration for a single named sound cue on an Actor's SoundComponent.
	 */
	struct SoundCueEntry
	{
		std::string cueName = "NewCue";
		AssetID assetID = INVALID_ASSET_ID;
		std::string filePath = "";
		AudioBus bus = AudioBus::CombatSFX;
		float volume = 1.0f;
		float pitch = 0.0f;
		float pitchVariance = 0.04f;
		bool isLooping = false;
		bool playOnStart = false;
		float crossfadeDuration = 1.2f;

		// - 3D Spatialization settings
		bool is3D = false;
		float minDistance = 15.0f;
		float maxDistance = 160.0f;

		// - Dynamic Sidechain Ducking settings (e.g. loud impacts lower BGM and blend back)
		SidechainDuckConfig ducking;
	};

	/**
	 * @class SoundComponent
	 * @brief Actor-agnostic component for authoring, serializing, and triggering BGM, SFX, 3D audio, and UI sounds.
	 *
	 * Design Philosophy (Golden Rule Compliance):
	 * - Attaches to ANY Actor without hardcoding game-specific enums, actor types, or audio asset paths.
	 * - Sibling components query their owning Actor's SoundComponent by logical cue name or event key.
	 * - Game modules register named cue presets dynamically via SoundComponent::RegisterPreset.
	 */
	class SoundComponent : public IComponent
	{
	public:
		using PresetCallback = std::function<void(SoundComponent&)>;

	private:
		std::string m_soundBankPath;
		AssetID m_soundBankAssetID = INVALID_ASSET_ID;
		std::vector<SoundCueEntry> m_cues;
		bool m_hasTriggeredPlayOnStart = false;

		// Generic logical event-key to cue-name map (e.g. "ParryClash" -> "Clash_Parry").
		std::map<std::string, std::string> m_eventCueMap;

		static std::map<std::string, PresetCallback>& GetPresetRegistry();
		static float RandomPitchOffset(float variance);
		DirectX::SimpleMath::Vector3 GetOwnerWorldPosition() const;

	public:
		SoundComponent(Actor* owner);
		~SoundComponent() override;

		void Start() override;
		void Update(float deltaTime) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		std::string GetComponentName() const override { return "SoundComponent"; }

		// - Primary Cue Playback API
		bool PlayCue(const std::string& cueName, float volumeMultiplier = 1.0f);
		bool PlayEvent(const std::string& eventKey, float volumeMultiplier = 1.0f);
		bool PlayCueOrFallbackPath(const std::string& cueNameOrFilePath, AudioBus defaultBus = AudioBus::CombatSFX, float volumeMultiplier = 1.0f);
		void StopCue(const std::string& cueName, float fadeOutDuration = 0.5f);

		// Data-driven SoundBank (.soundbank.json) authoring and loading.
		bool LoadSoundBank(const std::string& soundBankPath, bool clearExisting = false);
		bool SaveSoundBank(const std::string& soundBankPath) const;
		const std::string& GetSoundBankPath() const noexcept { return m_soundBankPath; }

		// Plays the cue mapped to eventKey, or falls back to a caller-supplied audio file path if unmapped.
		bool PlayEventCue(
			const std::string& eventKey,
			float volumeMultiplier = 1.0f,
			const std::string& fallbackFilePath = "",
			AudioBus fallbackBus = AudioBus::CombatSFX,
			float fallbackVolume = 1.0f,
			float fallbackPitchVariance = 0.04f,
			const SidechainDuckConfig* fallbackDuck = nullptr);

		// - Cue Table Management & Extensible Presets
		void AddOrUpdateCue(const SoundCueEntry& entry);
		bool HasCue(const std::string& cueName) const;
		const SoundCueEntry* FindCue(const std::string& cueName) const;
		const std::vector<SoundCueEntry>& GetCues() const { return m_cues; }
		void SetCues(const std::vector<SoundCueEntry>& cues) { m_cues = cues; }

		static void RegisterPreset(const std::string& presetName, PresetCallback callback);
		bool ApplyPreset(const std::string& presetName);

		void CopyConfigurationFrom(const SoundComponent& other);

		// - Generic Logical Event Mapping Accessors
		void SetEventCue(const std::string& eventKey, const std::string& cueName);
		const std::string& GetEventCue(const std::string& eventKey) const;
		const std::map<std::string, std::string>& GetEventCueMap() const { return m_eventCueMap; }
	};
}
