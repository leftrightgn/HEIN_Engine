#include "pch.h"
#include "Components/SoundComponent.h"
#include "Assets/AssetRegistry.h"
#include "Common/StringUtils.h"
#include "Components/TransformComponent.h"
#include "DebugingTools/EditorUtils.h"
#include "DebugingTools/AssetPickerWidget.h"
#include "Entities/Actor.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#include "ImGui/imgui_stdlib.h"
#endif
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace HEIN
{
	SoundComponent::SoundComponent(Actor* owner)
		: IComponent(owner)
	{
	}

	SoundComponent::~SoundComponent()
	{
		if (m_owner != nullptr)
		{
			try
			{
				if (AudioSystem* audio = AudioSystem::GetInstance())
				{
					audio->StopLoopingCue(m_owner->GetID());
				}
			}
			catch (...)
			{
			}
		}
	}

	float SoundComponent::RandomPitchOffset(float variance)
	{
		if (variance <= 0.0001f) return 0.0f;
		float u = (static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX)) * 2.0f - 1.0f;
		return u * variance;
	}

	DirectX::SimpleMath::Vector3 SoundComponent::GetOwnerWorldPosition() const
	{
		if (m_owner)
		{
			if (auto* tr = m_owner->GetComponent<TransformComponent>())
			{
				return tr->GetPosition();
			}
		}
		return DirectX::SimpleMath::Vector3::Zero;
	}

	void SoundComponent::Start()
	{
		m_hasTriggeredPlayOnStart = false;
	}

	void SoundComponent::Update(float deltaTime)
	{
		if (!m_owner) return;

		// - Keep 3D voice positions synced with owning Actor's TransformComponent
		if (auto* tr = m_owner->GetComponent<TransformComponent>())
		{
			if (auto* audio = AudioSystem::GetInstance())
			{
				audio->UpdateActor3DPosition(m_owner->GetID(), tr->GetPosition());
			}
		}

		// - Defer playOnStart cues until active simulation ticks (deltaTime > 0.0f) so Editor Scene View stays quiet while authoring
		if (!m_hasTriggeredPlayOnStart && deltaTime > 0.0f)
		{
			m_hasTriggeredPlayOnStart = true;
			for (const auto& cue : m_cues)
			{
				if (cue.playOnStart && !cue.filePath.empty())
				{
					PlayCue(cue.cueName);
				}
			}
		}
	}

	// Resolve GUID first via AssetRegistry so renamed or moved audio files keep working automatically.
	static std::string ResolveCueAudioPath(const SoundCueEntry& entry)
	{
		if (entry.assetID != INVALID_ASSET_ID)
		{
			if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
			{
				if (const AssetMetadata* meta = registry->FindByID(entry.assetID))
				{
					return meta->virtualPath;
				}
			}
		}
		return entry.filePath;
	}

	bool SoundComponent::PlayCue(const std::string& cueName, float volumeMultiplier)
	{
		if (cueName.empty()) return false;

		const SoundCueEntry* entry = FindCue(cueName);
		if (!entry)
		{
			return false;
		}
		const std::string resolvedCuePath = ResolveCueAudioPath(*entry);
		if (resolvedCuePath.empty())
		{
			return false;
		}

		AudioSystem* audio = AudioSystem::GetInstance();
		if (!audio) return false;

		float finalVol = std::clamp(entry->volume * volumeMultiplier, 0.0f, 2.0f);
		float finalPitch = std::clamp(entry->pitch + RandomPitchOffset(entry->pitchVariance), -1.0f, 1.0f);

		if (entry->bus == AudioBus::BGM)
		{
			if (entry->ducking.enabled)
			{
				audio->TriggerSidechainDuck(entry->ducking);
			}
			return audio->PlayBGM(resolvedCuePath, finalVol, finalPitch, entry->crossfadeDuration, entry->isLooping, false);
		}

		HEIN::ActorID ownerID = (m_owner != nullptr) ? m_owner->GetID() : INVALID_ACTOR_ID;
		return audio->PlayCue(
			resolvedCuePath,
			entry->bus,
			finalVol,
			finalPitch,
			entry->isLooping,
			entry->is3D,
			GetOwnerWorldPosition(),
			entry->minDistance,
			entry->maxDistance,
			entry->ducking,
			ownerID,
			entry->cueName
		);
	}

	bool SoundComponent::PlayEvent(const std::string& eventKey, float volumeMultiplier)
	{
		if (eventKey.empty()) return false;
		const std::string& mappedCue = GetEventCue(eventKey);
		if (!mappedCue.empty() && PlayCue(mappedCue, volumeMultiplier))
		{
			return true;
		}
		return PlayCue(eventKey, volumeMultiplier);
	}

	bool SoundComponent::PlayCueOrFallbackPath(const std::string& cueNameOrFilePath, AudioBus defaultBus, float volumeMultiplier)
	{
		if (cueNameOrFilePath.empty()) return false;

		if (PlayCue(cueNameOrFilePath, volumeMultiplier))
		{
			return true;
		}

		// - Direct file path or bare asset stem fallback if cue is not in m_cues or user typed a .wav name directly
		AudioSystem* audio = AudioSystem::GetInstance();
		if (!audio) return false;

		SidechainDuckConfig noDuck;
		HEIN::ActorID ownerID = (m_owner != nullptr) ? m_owner->GetID() : INVALID_ACTOR_ID;

		if (audio->PlayCue(
			cueNameOrFilePath,
			defaultBus,
			volumeMultiplier,
			RandomPitchOffset(0.03f),
			false,
			false,
			GetOwnerWorldPosition(),
			15.0f,
			160.0f,
			noDuck,
			ownerID,
			cueNameOrFilePath
		))
		{
			return true;
		}

		if (cueNameOrFilePath.find(".wav") == std::string::npos)
		{
			std::string wavCandidate = cueNameOrFilePath + ".wav";
			if (audio->PlayCue(
				wavCandidate,
				defaultBus,
				volumeMultiplier,
				RandomPitchOffset(0.03f),
				false,
				false,
				GetOwnerWorldPosition(),
				15.0f,
				160.0f,
				noDuck,
				ownerID,
				cueNameOrFilePath
			))
			{
				return true;
			}
		}

		return false;
	}

	void SoundComponent::StopCue(const std::string& cueName, float fadeOutDuration)
	{
		const SoundCueEntry* entry = FindCue(cueName);
		AudioSystem* audio = AudioSystem::GetInstance();
		if (!audio) return;

		if (entry && entry->bus == AudioBus::BGM)
		{
			audio->StopBGM(fadeOutDuration);
			return;
		}

		HEIN::ActorID ownerID = (m_owner != nullptr) ? m_owner->GetID() : INVALID_ACTOR_ID;
		audio->StopLoopingCue(ownerID, cueName);
	}

	std::map<std::string, SoundComponent::PresetCallback>& SoundComponent::GetPresetRegistry()
	{
		static std::map<std::string, PresetCallback> s_presets;
		return s_presets;
	}

	void SoundComponent::RegisterPreset(const std::string& presetName, PresetCallback callback)
	{
		if (!presetName.empty() && callback)
		{
			GetPresetRegistry()[presetName] = std::move(callback);
		}
	}

	bool SoundComponent::ApplyPreset(const std::string& presetName)
	{
		auto& registry = GetPresetRegistry();
		auto it = registry.find(presetName);
		if (it == registry.end() || !it->second)
		{
			return false;
		}
		it->second(*this);
		return true;
	}

	void SoundComponent::SetEventCue(const std::string& eventKey, const std::string& cueName)
	{
		if (!eventKey.empty())
		{
			m_eventCueMap[eventKey] = cueName;
		}
	}

	const std::string& SoundComponent::GetEventCue(const std::string& eventKey) const
	{
		static const std::string s_empty;
		auto it = m_eventCueMap.find(eventKey);
		return (it != m_eventCueMap.end()) ? it->second : s_empty;
	}

	bool SoundComponent::PlayEventCue(
		const std::string& eventKey,
		float volumeMultiplier,
		const std::string& fallbackFilePath,
		AudioBus fallbackBus,
		float fallbackVolume,
		float fallbackPitchVariance,
		const SidechainDuckConfig* fallbackDuck)
	{
		// Try mapped cue first, then fall back to caller-supplied asset path so engine stays asset-agnostic.
		const std::string& mappedCue = GetEventCue(eventKey);
		if (!mappedCue.empty() && PlayCue(mappedCue, volumeMultiplier))
		{
			return true;
		}
		if (!eventKey.empty() && PlayCue(eventKey, volumeMultiplier))
		{
			return true;
		}
		if (fallbackFilePath.empty())
		{
			return false;
		}
		AudioSystem* audio = AudioSystem::GetInstance();
		if (!audio)
		{
			return false;
		}
		SidechainDuckConfig duckConfig = fallbackDuck ? *fallbackDuck : SidechainDuckConfig{};
		audio->PlayCue(
			fallbackFilePath,
			fallbackBus,
			std::clamp(fallbackVolume * volumeMultiplier, 0.0f, 1.5f),
			RandomPitchOffset(fallbackPitchVariance),
			false,
			false,
			GetOwnerWorldPosition(),
			15.0f,
			160.0f,
			duckConfig
		);
		return true;
	}

	void SoundComponent::AddOrUpdateCue(const SoundCueEntry& entry)
	{
		for (auto& existing : m_cues)
		{
			if (existing.cueName == entry.cueName)
			{
				existing = entry;
				return;
			}
		}
		m_cues.push_back(entry);
	}

	bool SoundComponent::HasCue(const std::string& cueName) const
	{
		return FindCue(cueName) != nullptr;
	}

	const SoundCueEntry* SoundComponent::FindCue(const std::string& cueName) const
	{
		if (cueName.empty()) return nullptr;

		// - Exact cueName match first
		for (const auto& cue : m_cues)
		{
			if (cue.cueName == cueName)
			{
				return &cue;
			}
		}

		// - Stem / filename match against cue.filePath (e.g. "Slash_Swing" matches "Resources/Audio/Slash_Swing.wav")
		const std::filesystem::path targetPath = StringUtils::Utf8ToPath(cueName);
		const std::string targetStem = StringUtils::PathToUtf8(targetPath.stem());
		const std::string targetFilename = StringUtils::PathToUtf8(targetPath.filename());
		for (const auto& cue : m_cues)
		{
			if (cue.filePath.empty()) continue;
			const std::filesystem::path cueFile = StringUtils::Utf8ToPath(cue.filePath);
			if (cue.filePath == cueName ||
				StringUtils::PathToUtf8(cueFile.filename()) == targetFilename ||
				(!targetStem.empty() && StringUtils::PathToUtf8(cueFile.stem()) == targetStem))
			{
				return &cue;
			}
		}

		return nullptr;
	}
	void SoundComponent::CopyConfigurationFrom(const SoundComponent& other)
	{
		m_soundBankPath = other.m_soundBankPath;
		m_soundBankAssetID = other.m_soundBankAssetID;
		m_cues = other.m_cues;
		m_eventCueMap = other.m_eventCueMap;
	}

	static nlohmann::json SerializeCueEntry(const SoundCueEntry& cue)
	{
		nlohmann::json cJson;
		cJson["CueName"] = cue.cueName;
		cJson["FilePath"] = cue.filePath;
		if (cue.assetID != INVALID_ASSET_ID)
		{
			cJson["AudioAsset"] = AssetRef{ cue.assetID, cue.filePath }.Serialize();
		}
		cJson["Bus"] = AudioSystem::AudioBusToString(cue.bus);
		cJson["Volume"] = cue.volume;
		cJson["Pitch"] = cue.pitch;
		cJson["PitchVariance"] = cue.pitchVariance;
		cJson["IsLooping"] = cue.isLooping;
		cJson["PlayOnStart"] = cue.playOnStart;
		cJson["CrossfadeDuration"] = cue.crossfadeDuration;
		cJson["Is3D"] = cue.is3D;
		cJson["MinDistance"] = cue.minDistance;
		cJson["MaxDistance"] = cue.maxDistance;
		cJson["DuckEnabled"] = cue.ducking.enabled;
		cJson["DuckTargetBus"] = AudioSystem::AudioBusToString(cue.ducking.targetBus);
		cJson["DuckTargetVolume"] = cue.ducking.targetVolume;
		cJson["DuckAttackSpeed"] = cue.ducking.attackSpeed;
		cJson["DuckHoldDuration"] = cue.ducking.holdDuration;
		cJson["DuckReleaseSpeed"] = cue.ducking.releaseSpeed;
		return cJson;
	}

	static SoundCueEntry DeserializeCueEntry(const nlohmann::json& cJson)
	{
		SoundCueEntry cue;
		cue.cueName = cJson.value("CueName", "NewCue");
		if (cJson.contains("AudioAsset"))
		{
			AssetRef ref;
			ref.Deserialize(cJson["AudioAsset"]);
			cue.assetID = ref.id;
			cue.filePath = ref.cachedPath;
		}
		if (cue.filePath.empty())
		{
			cue.filePath = cJson.value("FilePath", "");
		}
		if (cue.assetID == INVALID_ASSET_ID && !cue.filePath.empty())
		{
			if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
			{
				if (const AssetMetadata* meta = registry->FindByPath(cue.filePath))
				{
					cue.assetID = meta->id;
				}
			}
		}
		cue.bus = AudioSystem::StringToAudioBus(cJson.value("Bus", "CombatSFX"));
		cue.volume = cJson.value("Volume", 1.0f);
		cue.pitch = cJson.value("Pitch", 0.0f);
		cue.pitchVariance = cJson.value("PitchVariance", 0.04f);
		cue.isLooping = cJson.value("IsLooping", false);
		cue.playOnStart = cJson.value("PlayOnStart", false);
		cue.crossfadeDuration = cJson.value("CrossfadeDuration", 1.2f);
		cue.is3D = cJson.value("Is3D", false);
		cue.minDistance = cJson.value("MinDistance", 15.0f);
		cue.maxDistance = cJson.value("MaxDistance", 160.0f);
		cue.ducking.enabled = cJson.value("DuckEnabled", false);
		cue.ducking.targetBus = AudioSystem::StringToAudioBus(cJson.value("DuckTargetBus", "BGM"));
		cue.ducking.targetVolume = cJson.value("DuckTargetVolume", 0.25f);
		cue.ducking.attackSpeed = cJson.value("DuckAttackSpeed", 28.0f);
		cue.ducking.holdDuration = cJson.value("DuckHoldDuration", 0.30f);
		cue.ducking.releaseSpeed = cJson.value("DuckReleaseSpeed", 3.2f);
		return cue;
	}

	bool SoundComponent::LoadSoundBank(const std::string& soundBankPath, bool clearExisting)
	{
		if (soundBankPath.empty()) return false;
		const std::string resolvedPath = AssetRegistry::ResolvePath(soundBankPath);
		std::ifstream in(resolvedPath);
		if (!in.is_open() && resolvedPath != soundBankPath)
		{
			in.open(soundBankPath);
		}
		if (!in.is_open()) return false;

		try
		{
			nlohmann::json bankJson;
			in >> bankJson;
			if (!bankJson.is_object()) return false;

			m_soundBankPath = NormalizeVirtualPath(soundBankPath);
			if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
			{
				if (const AssetMetadata* meta = registry->FindByPath(m_soundBankPath))
				{
					m_soundBankAssetID = meta->id;
					m_soundBankPath = meta->virtualPath;
				}
			}

			if (clearExisting)
			{
				m_cues.clear();
				m_eventCueMap.clear();
			}

			if (bankJson.contains("EventCueMap") && bankJson["EventCueMap"].is_object())
			{
				for (auto it = bankJson["EventCueMap"].begin(); it != bankJson["EventCueMap"].end(); ++it)
				{
					if (it.value().is_string())
					{
						m_eventCueMap[it.key()] = it.value().get<std::string>();
					}
				}
			}
			if (bankJson.contains("Cues") && bankJson["Cues"].is_array())
			{
				for (const auto& cJson : bankJson["Cues"])
				{
					AddOrUpdateCue(DeserializeCueEntry(cJson));
				}
			}
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool SoundComponent::SaveSoundBank(const std::string& soundBankPath) const
	{
		if (soundBankPath.empty()) return false;
		const std::string targetPath = AssetRegistry::ResolveWritePath(soundBankPath);
		std::error_code ec;
		std::filesystem::create_directories(std::filesystem::path(targetPath).parent_path(), ec);

		nlohmann::json bankJson;
		nlohmann::json eventMapJson = nlohmann::json::object();
		for (const auto& kv : m_eventCueMap)
		{
			eventMapJson[kv.first] = kv.second;
		}
		bankJson["EventCueMap"] = eventMapJson;
		bankJson["Cues"] = nlohmann::json::array();
		for (const auto& cue : m_cues)
		{
			bankJson["Cues"].push_back(SerializeCueEntry(cue));
		}

		std::ofstream out(targetPath);
		if (!out.is_open()) return false;
		out << bankJson.dump(2);
		out.close();

		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			registry->GetOrRegisterPath(soundBankPath);
		}
		return true;
	}

	nlohmann::json SoundComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		if (!m_soundBankPath.empty() || m_soundBankAssetID != INVALID_ASSET_ID)
		{
			data["SoundBankAsset"] = AssetRef{ m_soundBankAssetID, m_soundBankPath }.Serialize();
		}

		nlohmann::json eventMapJson = nlohmann::json::object();
		for (const auto& kv : m_eventCueMap)
		{
			eventMapJson[kv.first] = kv.second;
		}
		data["EventCueMap"] = eventMapJson;

		data["Cues"] = nlohmann::json::array();
		for (const auto& cue : m_cues)
		{
			data["Cues"].push_back(SerializeCueEntry(cue));
		}
		return data;
	}

	void SoundComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);

		m_soundBankPath.clear();
		m_soundBankAssetID = INVALID_ASSET_ID;
		m_eventCueMap.clear();
		m_cues.clear();

		// Load referenced SoundBank first so per-actor EventCueMap and Cues below cleanly override it.
		if (data.contains("SoundBankAsset"))
		{
			AssetRef bankRef;
			bankRef.Deserialize(data["SoundBankAsset"]);
			m_soundBankAssetID = bankRef.id;
			m_soundBankPath = bankRef.cachedPath;
			if (m_soundBankAssetID != INVALID_ASSET_ID)
			{
				if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
				{
					if (const AssetMetadata* meta = registry->FindByID(m_soundBankAssetID))
					{
						m_soundBankPath = meta->virtualPath;
					}
				}
			}
			if (!m_soundBankPath.empty())
			{
				LoadSoundBank(m_soundBankPath, true);
			}
		}

		if (data.contains("EventCueMap") && data["EventCueMap"].is_object())
		{
			for (auto it = data["EventCueMap"].begin(); it != data["EventCueMap"].end(); ++it)
			{
				if (it.value().is_string())
				{
					m_eventCueMap[it.key()] = it.value().get<std::string>();
				}
			}
		}

		// Legacy plain-key compatibility for older scene JSONs without hardcoding any game cue name.
		if (data.contains("ParryClashCue") && data["ParryClashCue"].is_string()) m_eventCueMap["ParryClash"] = data["ParryClashCue"].get<std::string>();
		if (data.contains("BlockGuardCue") && data["BlockGuardCue"].is_string()) m_eventCueMap["BlockGuard"] = data["BlockGuardCue"].get<std::string>();
		if (data.contains("GuardBreakCue") && data["GuardBreakCue"].is_string()) m_eventCueMap["GuardBreak"] = data["GuardBreakCue"].get<std::string>();
		if (data.contains("FleshHitCue") && data["FleshHitCue"].is_string()) m_eventCueMap["FleshHit"] = data["FleshHitCue"].get<std::string>();
		if (data.contains("HeavyHitCue") && data["HeavyHitCue"].is_string()) m_eventCueMap["HeavyHit"] = data["HeavyHitCue"].get<std::string>();

		if (data.contains("Cues") && data["Cues"].is_array())
		{
			for (const auto& cJson : data["Cues"])
			{
				AddOrUpdateCue(DeserializeCueEntry(cJson));
			}
		}
	}

#if HEIN_WITH_EDITOR
	void SoundComponent::OnInspectorGUI(GameContext& gameContext)
	{
		AudioSystem* audio = AudioSystem::GetInstance();

		if (ImGui::CollapsingHeader("Sound Component (SoundBank, Cues & Sidechain Ducking)", ImGuiTreeNodeFlags_DefaultOpen))
		{
			// Data-driven SoundBank asset slot (drag-and-drop .soundbank.json from Content Browser).
			if (AssetPickerWidget::DrawAssetSlot("SoundBank Asset", m_soundBankPath, AssetType::SoundBank, gameContext))
			{
				if (!m_soundBankPath.empty())
				{
					LoadSoundBank(m_soundBankPath, true);
				}
				else
				{
					m_soundBankAssetID = INVALID_ASSET_ID;
				}
			}
			if (!m_soundBankPath.empty())
			{
				if (ImGui::SmallButton("Reload Bank"))
				{
					LoadSoundBank(m_soundBankPath, true);
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Save Bank"))
				{
					SaveSoundBank(m_soundBankPath);
				}
			}
			else if (!m_cues.empty() && ImGui::SmallButton("Save Cues As SoundBank..."))
			{
				std::string actorName = m_owner ? StringUtils::ToString(m_owner->GetTag()) : "Actor";
				if (actorName.empty()) actorName = "Actor";
				const std::string defaultBankPath = "Resources/Data/Audio/" + actorName + ".soundbank.json";
				if (SaveSoundBank(defaultBankPath))
				{
					m_soundBankPath = defaultBankPath;
				}
			}

			// - Dynamically registered actor audio presets (supplied by the active game module)
			const auto& presets = GetPresetRegistry();
			if (!presets.empty())
			{
				ImGui::TextColored(ImVec4(0.35f, 0.90f, 1.0f, 1.0f), "Registered Audio Presets:");
				bool firstButton = true;
				for (const auto& kv : presets)
				{
					if (!firstButton) ImGui::SameLine();
					firstButton = false;
					std::string btnLabel = "+ " + kv.first + " Preset";
					if (ImGui::Button(btnLabel.c_str()))
					{
						ApplyPreset(kv.first);
					}
				}
			}

			// - Live Global Bus Mixer & Ducking Envelope Monitor
			if (audio && ImGui::TreeNodeEx("Global Audio Bus Mixer & Live Ducking Monitor", ImGuiTreeNodeFlags_DefaultOpen))
			{
				float bgmDuck = audio->GetBusDuckGain(AudioBus::BGM);
				ImVec4 duckColor = (bgmDuck < 0.95f)
					? ImVec4(1.0f, 0.65f, 0.15f, 1.0f)
					: ImVec4(0.30f, 0.95f, 0.45f, 1.0f);
				ImGui::TextColored(duckColor, "BGM Sidechain Ducking Gain: %.0f%%", bgmDuck * 100.0f);
				ImGui::ProgressBar(bgmDuck, ImVec2(-1.0f, 14.0f));

				for (int b = 0; b < static_cast<int>(AudioBus::Count); ++b)
				{
					AudioBus bus = static_cast<AudioBus>(b);
					ImGui::PushID(b);
					float vol = audio->GetBusVolume(bus);
					bool muted = audio->IsBusMuted(bus);
					if (ImGui::Checkbox("##Mute", &muted))
					{
						audio->SetBusMuted(bus, muted);
					}
					ImGui::SameLine();
					if (ImGui::SliderFloat(AudioSystem::AudioBusToString(bus), &vol, 0.0f, 1.5f, "%.2f"))
					{
						audio->SetBusVolume(bus, vol);
					}
					ImGui::PopID();
				}

				if (!m_cues.empty() && ImGui::Button("Preview First Cue"))
				{
					PlayCue(m_cues.front().cueName, 1.0f);
				}
				ImGui::SameLine();
				if (ImGui::Button("Stop BGM"))
				{
					audio->StopBGM(0.5f);
				}
				ImGui::SameLine();
				if (ImGui::Button("Refresh .wav Files"))
				{
					audio->ReloadAllAudioAssets();
				}
				ImGui::TreePop();
			}

			// - Generic Event-to-Cue Mappings
			if (!m_eventCueMap.empty() && ImGui::TreeNode("Logical Event Cue Mappings"))
			{
				for (auto& kv : m_eventCueMap)
				{
					ImGui::InputText(kv.first.c_str(), &kv.second);
				}
				ImGui::TreePop();
			}

			ImGui::Separator();
			ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "Configured Sound Cues (%zu slots):", m_cues.size());

			if (ImGui::Button("+ Add New Sound Cue Slot"))
			{
				SoundCueEntry newEntry;
				newEntry.cueName = "Cue_" + std::to_string(m_cues.size());
				const auto& discovered = AudioSystem::GetDiscoveredAudioFiles();
				if (!discovered.empty())
				{
					newEntry.filePath = discovered.front();
				}
				m_cues.push_back(newEntry);
			}

			const char* busNames[] = { "Master", "BGM", "Ambient", "CombatSFX", "CharacterSFX", "UISFX" };

			int cueToDelete = -1;
			for (int i = 0; i < static_cast<int>(m_cues.size()); ++i)
			{
				SoundCueEntry& cue = m_cues[i];
				ImGui::PushID(i);
				ImGui::Separator();

				std::string headerLabel = cue.cueName + " [" + AudioSystem::AudioBusToString(cue.bus) + "]###CueHeader_" + std::to_string(i);
				bool open = ImGui::TreeNodeEx(headerLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen);

				ImGui::SameLine();
				if (ImGui::SmallButton("Play"))
				{
					PlayCue(cue.cueName);
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Stop"))
				{
					StopCue(cue.cueName, 0.3f);
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Delete"))
				{
					cueToDelete = i;
				}

				if (open)
				{
					ImGui::InputText("Cue Name (ID)", &cue.cueName);

					if (AssetPickerWidget::DrawAssetSlot("Audio Asset", cue.filePath, AssetType::Audio, gameContext))
					{
						if (AssetRegistry* registry = gameContext.assetRegistry ? gameContext.assetRegistry : AssetRegistry::GetActiveInstance())
						{
							const AssetMetadata* meta = registry->FindByPath(cue.filePath);
							cue.assetID = meta ? meta->id : INVALID_ASSET_ID;
						}
					}

					int busIdx = static_cast<int>(cue.bus);
					if (ImGui::Combo("Audio Bus", &busIdx, busNames, IM_ARRAYSIZE(busNames)))
					{
						cue.bus = static_cast<AudioBus>(busIdx);
					}

					ImGui::SliderFloat("Volume", &cue.volume, 0.0f, 1.5f, "%.2f");
					ImGui::SliderFloat("Pitch Offset", &cue.pitch, -0.75f, 0.75f, "%.2f");
					ImGui::SliderFloat("Pitch Variance", &cue.pitchVariance, 0.0f, 0.25f, "%.3f");

					ImGui::Checkbox("Is Looping", &cue.isLooping);
					ImGui::SameLine();
					ImGui::Checkbox("Play On Start", &cue.playOnStart);
					ImGui::SameLine();
					ImGui::Checkbox("3D Spatial", &cue.is3D);

					if (cue.bus == AudioBus::BGM)
					{
						ImGui::SliderFloat("BGM Crossfade (s)", &cue.crossfadeDuration, 0.0f, 5.0f, "%.2f s");
					}

					if (cue.is3D)
					{
						ImGui::DragFloatRange2("3D Falloff Distance", &cue.minDistance, &cue.maxDistance, 1.0f, 1.0f, 1000.0f, "Min: %.1f m", "Max: %.1f m");
					}

					// - Sidechain Ducking Controls (e.g., Clashing Sound Lowers BGM with Blending Effect)
					ImGui::Checkbox("Duck Target Bus on Play (Sidechain Blending)", &cue.ducking.enabled);
					if (cue.ducking.enabled)
					{
						int duckBusIdx = static_cast<int>(cue.ducking.targetBus);
						if (ImGui::Combo("Target Bus to Duck", &duckBusIdx, busNames, IM_ARRAYSIZE(busNames)))
						{
							cue.ducking.targetBus = static_cast<AudioBus>(duckBusIdx);
						}
						ImGui::SliderFloat("Ducked Target Volume", &cue.ducking.targetVolume, 0.0f, 1.0f, "%.2f (Lowered Level)");
						ImGui::SliderFloat("Attack Speed (Drop)", &cue.ducking.attackSpeed, 1.0f, 60.0f, "%.1f /s");
						ImGui::SliderFloat("Hold Duration (s)", &cue.ducking.holdDuration, 0.0f, 2.5f, "%.2f s");
						ImGui::SliderFloat("Release Blend Speed", &cue.ducking.releaseSpeed, 0.5f, 15.0f, "%.2f /s");
					}

					ImGui::TreePop();
				}
				ImGui::PopID();
			}

			if (cueToDelete >= 0 && cueToDelete < static_cast<int>(m_cues.size()))
			{
				m_cues.erase(m_cues.begin() + cueToDelete);
			}
		}
	}
#else
	void SoundComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif
}
