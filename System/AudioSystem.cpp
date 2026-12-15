#include "pch.h"
#include "System/AudioSystem.h"
#include "Assets/AssetRegistry.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>

namespace HEIN
{
	static constexpr float kHalfPi = 1.57079632679f;
	static constexpr float kMinRetriggerInterval = 0.035f;

	static std::string NormalizeSlashes(const std::string& path)
	{
		std::string result = path;
		for (char& ch : result)
		{
			if (ch == '\\') ch = '/';
		}
		return result;
	}

	AudioSystem::~AudioSystem()
	{
		Shutdown();
	}

	AudioSystem* AudioSystem::GetInstance()
	{
		if (s_isTerminated)
		{
			return nullptr;
		}

		if (!s_instance)
		{
			s_instance = std::unique_ptr<AudioSystem>(new AudioSystem());
		}
		return s_instance.get();
	}

	void AudioSystem::DestroyInstance()
	{
		s_isTerminated = true;
		if (s_instance)
		{
			s_instance->Shutdown();
			s_instance.reset();
		}
	}

	void AudioSystem::Initialize()
	{
		if (m_isInitialized) return;
		m_isInitialized = true;
		s_isTerminated = false;

		for (size_t i = 0; i < m_buses.size(); ++i)
		{
			m_buses[i].baseVolume = 1.0f;
			m_buses[i].muted = false;
			m_buses[i].currentDuckGain = 1.0f;
			m_buses[i].targetDuckGain = 1.0f;
			m_buses[i].duckAttackSpeed = 28.0f;
			m_buses[i].duckHoldTimer = 0.0f;
			m_buses[i].duckReleaseSpeed = 3.2f;
		}
		m_buses[static_cast<size_t>(AudioBus::BGM)].baseVolume = 0.75f;
		m_buses[static_cast<size_t>(AudioBus::Ambient)].baseVolume = 0.80f;
		m_buses[static_cast<size_t>(AudioBus::CombatSFX)].baseVolume = 1.0f;
		m_buses[static_cast<size_t>(AudioBus::CharacterSFX)].baseVolume = 0.90f;
		m_buses[static_cast<size_t>(AudioBus::UISFX)].baseVolume = 0.90f;

		// Ensure the audio directory exists inside the active content root without hardcoding any project folder.
		std::error_code ec;
		const std::filesystem::path audioDir = AssetRegistry::ResolveWritePath("Resources/Audio");
		std::filesystem::create_directories(audioDir, ec);

		try
		{
			DirectX::AUDIO_ENGINE_FLAGS eflags = DirectX::AudioEngine_Default;
#ifdef _DEBUG
			eflags = eflags | DirectX::AudioEngine_Debug;
#endif
			m_audioEngine = std::make_unique<DirectX::AudioEngine>(eflags);
			m_isAudioDeviceAvailable = (m_audioEngine != nullptr && m_audioEngine->IsAudioDevicePresent());
		}
		catch (...)
		{
			m_audioEngine.reset();
			m_isAudioDeviceAvailable = false;
		}

		RefreshDiscoveredAudioFiles();
	}

	void AudioSystem::Shutdown()
	{
		if (!m_isInitialized && !m_audioEngine)
		{
			return;
		}

		// - Stop all active SoundEffectInstance playback immediately
		if (m_currentBgm.instance)
		{
			try { m_currentBgm.instance->Stop(true); } catch (...) {}
		}
		if (m_fadingOutBgm.instance)
		{
			try { m_fadingOutBgm.instance->Stop(true); } catch (...) {}
		}
		for (auto& voice : m_activeVoices)
		{
			if (voice.instance)
			{
				try { voice.instance->Stop(true); } catch (...) {}
			}
		}

		// - Flush pending stop requests through AudioEngine and suspend rendering threads
		if (m_audioEngine)
		{
			try
			{
				m_audioEngine->Update();
				m_audioEngine->Suspend();
			}
			catch (...)
			{
			}
		}

		// - Release all SoundEffectInstance pointers prior to freeing wave data
		m_currentBgm.instance.reset();
		m_currentBgm.normalizedPath.clear();

		m_fadingOutBgm.instance.reset();
		m_fadingOutBgm.normalizedPath.clear();
		m_isCrossfading = false;

		for (auto& voice : m_activeVoices)
		{
			voice.instance.reset();
		}
		m_activeVoices.clear();

		// - Release wave audio buffers in sound cache
		m_soundCache.clear();
		m_failedPaths.clear();
		m_bgmPaths.clear();
		m_lastPlayTimestamp.clear();

		// - Safely destroy AudioEngine instance
		if (m_audioEngine)
		{
			try
			{
				m_audioEngine.reset();
			}
			catch (...)
			{
			}
		}

		m_isAudioDeviceAvailable = false;
		m_isInitialized = false;
	}

	std::string AudioSystem::ResolveAudioFilePath(const AssetRef& audioRef) const
	{
		if (!audioRef.IsValid()) return "";
		std::error_code ec;
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			const std::filesystem::path resolved = registry->ResolveDiskPath(audioRef);
			if (!resolved.empty() && std::filesystem::is_regular_file(resolved, ec))
			{
				return NormalizeSlashes(StringUtils::PathToGenericUtf8(resolved));
			}
		}
		return ResolveAudioFilePath(audioRef.cachedPath);
	}

	std::string AudioSystem::ResolveAudioFilePath(const std::string& relativeOrRawPath) const
	{
		if (relativeOrRawPath.empty()) return "";
		std::error_code ec;

		const std::string clean = NormalizeSlashes(relativeOrRawPath);
		const std::string filename = StringUtils::PathToUtf8(StringUtils::Utf8ToPath(clean).filename());

		// Resolve through the central AssetRegistry first (handles canonical Resources/... and legacy paths).
		const std::string candidates[] = {
			AssetRegistry::ResolvePath(clean),
			AssetRegistry::ResolvePath("Resources/Audio/" + filename),
			clean
		};
		for (const std::string& candidate : candidates)
		{
			if (candidate.empty()) continue;
			const std::filesystem::path candidatePath = StringUtils::Utf8ToPath(candidate);
			if (std::filesystem::exists(candidatePath, ec) && std::filesystem::is_regular_file(candidatePath, ec))
			{
				return NormalizeSlashes(candidate);
			}
		}
		return "";
	}

	DirectX::SoundEffect* AudioSystem::GetOrLoadSound(const std::string& path)
	{
		if (!m_isInitialized) Initialize();
		if (!m_isAudioDeviceAvailable || !m_audioEngine || path.empty()) return nullptr;

		std::string normKey = NormalizeSlashes(path);
		if (m_failedPaths.contains(normKey))
		{
			return nullptr;
		}

		auto it = m_soundCache.find(normKey);
		if (it != m_soundCache.end() && it->second)
		{
			return it->second.get();
		}

		std::string resolved = ResolveAudioFilePath(normKey);
		if (resolved.empty())
		{
			m_failedPaths.insert(normKey);
			return nullptr;
		}

		auto itResolved = m_soundCache.find(resolved);
		if (itResolved != m_soundCache.end() && itResolved->second)
		{
			return itResolved->second.get();
		}

		try
		{
			std::wstring wResolved = StringUtils::ToWString(resolved);
			auto sfx = std::make_unique<DirectX::SoundEffect>(m_audioEngine.get(), wResolved.c_str());
			DirectX::SoundEffect* rawPtr = sfx.get();
			m_soundCache[normKey] = std::move(sfx);
			return rawPtr;
		}
		catch (...)
		{
			m_failedPaths.insert(normKey);
			return nullptr;
		}
	}

	void AudioSystem::ReloadAllAudioAssets()
	{
		if (m_currentBgm.instance)
		{
			m_currentBgm.instance->Stop(true);
			m_currentBgm.instance.reset();
		}
		if (m_fadingOutBgm.instance)
		{
			m_fadingOutBgm.instance->Stop(true);
			m_fadingOutBgm.instance.reset();
		}
		for (auto& voice : m_activeVoices)
		{
			if (voice.instance)
			{
				voice.instance->Stop(true);
				voice.instance.reset();
			}
		}
		m_activeVoices.clear();
		m_soundCache.clear();
		m_failedPaths.clear();
		m_bgmPaths.clear();
		RefreshDiscoveredAudioFiles();

		if (!m_currentBgm.normalizedPath.empty())
		{
			std::string reloadPath = m_currentBgm.normalizedPath;
			float vol = m_currentBgm.baseVolume;
			float pitch = m_currentBgm.pitch;
			bool loop = m_currentBgm.isLooping;
			m_currentBgm.normalizedPath.clear();
			PlayBGM(reloadPath, vol, pitch, 0.2f, loop, true);
		}
	}

	const std::vector<std::string>& AudioSystem::GetDiscoveredAudioFiles()
	{
		if (s_discoveredAudioFiles.empty())
		{
			RefreshDiscoveredAudioFiles();
		}
		return s_discoveredAudioFiles;
	}

	void AudioSystem::RefreshDiscoveredAudioFiles()
	{
		s_discoveredAudioFiles.clear();

		// Delegate audio discovery to the central AssetRegistry so engine code never crawls hardcoded folders.
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			for (const AssetMetadata* meta : registry->GetAssetsByType(AssetType::Audio))
			{
				if (meta)
				{
					s_discoveredAudioFiles.push_back(meta->virtualPath);
				}
			}
			std::sort(s_discoveredAudioFiles.begin(), s_discoveredAudioFiles.end());
			return;
		}

		std::error_code ec;
		const std::filesystem::path audioDir = StringUtils::Utf8ToPath(AssetRegistry::ResolvePath("Resources/Audio"));
		if (std::filesystem::exists(audioDir, ec) && std::filesystem::is_directory(audioDir, ec))
		{
			for (const auto& entry : std::filesystem::recursive_directory_iterator(audioDir, ec))
			{
				if (!entry.is_regular_file(ec)) continue;
				const std::string ext = ToLowerAscii(StringUtils::PathToUtf8(entry.path().extension()));
				if (ext != ".wav") continue;
				const std::string relPath = "Resources/Audio/" + StringUtils::PathToUtf8(entry.path().filename());
				if (std::find(s_discoveredAudioFiles.begin(), s_discoveredAudioFiles.end(), relPath) == s_discoveredAudioFiles.end())
				{
					s_discoveredAudioFiles.push_back(relPath);
				}
			}
		}
		std::sort(s_discoveredAudioFiles.begin(), s_discoveredAudioFiles.end());
	}

	const char* AudioSystem::AudioBusToString(AudioBus bus)
	{
		switch (bus)
		{
		case AudioBus::Master: return "Master";
		case AudioBus::BGM: return "BGM";
		case AudioBus::Ambient: return "Ambient";
		case AudioBus::CombatSFX: return "CombatSFX";
		case AudioBus::CharacterSFX: return "CharacterSFX";
		case AudioBus::UISFX: return "UISFX";
		default: return "CombatSFX";
		}
	}

	AudioBus AudioSystem::StringToAudioBus(const std::string& str)
	{
		if (str == "Master") return AudioBus::Master;
		if (str == "BGM") return AudioBus::BGM;
		if (str == "Ambient") return AudioBus::Ambient;
		if (str == "CharacterSFX") return AudioBus::CharacterSFX;
		if (str == "UISFX") return AudioBus::UISFX;
		return AudioBus::CombatSFX;
	}

	float AudioSystem::Compute3DAttenuation(const DirectX::SimpleMath::Vector3& sourcePos, float minDist, float maxDist) const
	{
		float safeMin = std::max(0.1f, minDist);
		float safeMax = std::max(safeMin + 0.1f, maxDist);
		float dist = DirectX::SimpleMath::Vector3::Distance(sourcePos, m_listenerPosition);
		if (dist <= safeMin) return 1.0f;
		if (dist >= safeMax) return 0.0f;
		float linear = 1.0f - ((dist - safeMin) / (safeMax - safeMin));
		return std::clamp(linear * linear, 0.0f, 1.0f);
	}

	bool AudioSystem::PlayCue(
		const std::string& filePath,
		AudioBus bus,
		float volume,
		float pitch,
		bool isLooping,
		bool is3D,
		const DirectX::SimpleMath::Vector3& worldPos,
		float minDist,
		float maxDist,
		const SidechainDuckConfig& duckConfig,
		HEIN::ActorID ownerActorID,
		const std::string& cueName
	)
	{
		if (!m_isInitialized) Initialize();
		if (filePath.empty()) return false;

		// - Trigger sidechain ducking envelope even if routed to BGM or SFX
		if (duckConfig.enabled)
		{
			TriggerSidechainDuck(duckConfig);
		}

		// - If this cue is routed to the BGM bus, use the equal-power BGM crossfader
		if (bus == AudioBus::BGM)
		{
			return PlayBGM(filePath, volume, pitch, 1.2f, isLooping, false);
		}

		if (!m_isAudioDeviceAvailable || !m_audioEngine) return false;

		std::string normKey = NormalizeSlashes(filePath);

		// - Same-cue anti-stacking cooldown prevents constructive phase clipping on multi-collider same-frame hits
		if (!isLooping)
		{
			auto itTime = m_lastPlayTimestamp.find(normKey);
			if (itTime != m_lastPlayTimestamp.end() && (m_totalUnscaledTime - itTime->second) < kMinRetriggerInterval)
			{
				return false;
			}
			m_lastPlayTimestamp[normKey] = m_totalUnscaledTime;
		}
		else if (ownerActorID != INVALID_ACTOR_ID)
		{
			// - Prevent duplicate looping instances of the same cue on the same actor
			for (const auto& active : m_activeVoices)
			{
				if (active.isLooping && active.ownerActorID == ownerActorID &&
					((!cueName.empty() && active.cueName == cueName) || active.filePath == normKey))
				{
					if (active.instance && active.instance->GetState() == DirectX::PLAYING)
					{
						return true;
					}
				}
			}
		}

		DirectX::SoundEffect* effect = GetOrLoadSound(normKey);
		if (!effect) return false;

		// - Reclaim finished non-looping voices or evict oldest non-looping voice if at capacity
		for (auto it = m_activeVoices.begin(); it != m_activeVoices.end();)
		{
			if (!it->instance || it->instance->GetState() == DirectX::STOPPED)
			{
				it = m_activeVoices.erase(it);
			}
			else
			{
				++it;
			}
		}

		if (m_activeVoices.size() >= kMaxActiveVoices)
		{
			auto oldestOneShot = std::find_if(m_activeVoices.begin(), m_activeVoices.end(), [](const ActiveVoice& v) {
				return !v.isLooping;
			});
			if (oldestOneShot != m_activeVoices.end())
			{
				if (oldestOneShot->instance) oldestOneShot->instance->Stop(true);
				m_activeVoices.erase(oldestOneShot);
			}
			else
			{
				return false;
			}
		}

		try
		{
			auto inst = effect->CreateInstance();
			if (!inst) return false;

			float busGain = GetEffectiveBusGain(bus);
			float spatialGain = is3D ? Compute3DAttenuation(worldPos, minDist, maxDist) : 1.0f;
			float finalVol = std::clamp(volume * busGain * spatialGain, 0.0f, 2.0f);
			float clampedPitch = std::clamp(pitch, -1.0f, 1.0f);

			inst->SetVolume(finalVol);
			inst->SetPitch(clampedPitch);
			inst->Play(isLooping);

			ActiveVoice voice;
			voice.instance = std::move(inst);
			voice.filePath = normKey;
			voice.bus = bus;
			voice.baseVolume = volume;
			voice.pitch = clampedPitch;
			voice.isLooping = isLooping;
			voice.is3D = is3D;
			voice.worldPos = worldPos;
			voice.minDistance = minDist;
			voice.maxDistance = maxDist;
			voice.ownerActorID = ownerActorID;
			voice.cueName = cueName;

			m_activeVoices.push_back(std::move(voice));
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	void AudioSystem::StopLoopingCue(HEIN::ActorID ownerActorID, const std::string& cueName)
	{
		for (auto it = m_activeVoices.begin(); it != m_activeVoices.end();)
		{
			bool matchOwner = (ownerActorID == INVALID_ACTOR_ID || it->ownerActorID == ownerActorID);
			bool matchCue = (cueName.empty() || it->cueName == cueName);
			if (matchOwner && matchCue)
			{
				if (it->instance)
				{
					try
					{
						it->instance->Stop(true);
					}
					catch (...)
					{
					}
					it->instance.reset();
				}
				it = m_activeVoices.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void AudioSystem::StopAllLoopingSFX()
	{
		for (auto it = m_activeVoices.begin(); it != m_activeVoices.end();)
		{
			if (it->isLooping)
			{
				if (it->instance)
				{
					it->instance->Stop(true);
					it->instance.reset();
				}
				it = m_activeVoices.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void AudioSystem::EvictUnusedBgm(const std::string& normKey)
	{
		if (normKey.empty() || !m_bgmPaths.contains(normKey)) return;
		if (normKey == m_currentBgm.normalizedPath || normKey == m_fadingOutBgm.normalizedPath) return;

		for (const auto& voice : m_activeVoices)
		{
			if (voice.filePath == normKey && voice.instance && voice.instance->GetState() != DirectX::STOPPED)
			{
				return;
			}
		}

		// Free multi-megabyte BGM wave buffers once crossfades finish and no voice holds a SoundEffectInstance.
		m_soundCache.erase(normKey);
	}

	bool AudioSystem::PlayBGM(
		const std::string& filePath,
		float volume,
		float pitch,
		float crossfadeDuration,
		bool loop,
		bool forceRestart
	)
	{
		if (!m_isInitialized) Initialize();
		if (!m_isAudioDeviceAvailable || !m_audioEngine || filePath.empty()) return false;

		std::string normKey = NormalizeSlashes(filePath);
		m_bgmPaths.insert(normKey);

		// - Idempotent guard: if the same BGM track is already active and playing, update base volume without restarting
		if (!forceRestart && m_currentBgm.normalizedPath == normKey && m_currentBgm.instance != nullptr)
		{
			if (m_currentBgm.instance->GetState() == DirectX::PLAYING)
			{
				m_currentBgm.baseVolume = volume;
				m_currentBgm.pitch = std::clamp(pitch, -1.0f, 1.0f);
				m_currentBgm.instance->SetPitch(m_currentBgm.pitch);
				return true;
			}
		}

		DirectX::SoundEffect* effect = GetOrLoadSound(normKey);
		if (!effect) return false;

		try
		{
			auto newInstance = effect->CreateInstance();
			if (!newInstance) return false;

			float clampedPitch = std::clamp(pitch, -1.0f, 1.0f);
			newInstance->SetPitch(clampedPitch);

			float bgmBusGain = GetEffectiveBusGain(AudioBus::BGM);
			std::string evictedCurrent;
			std::string evictedFading;

			if (crossfadeDuration > 0.01f && m_currentBgm.instance && m_currentBgm.instance->GetState() == DirectX::PLAYING)
			{
				if (m_fadingOutBgm.instance)
				{
					m_fadingOutBgm.instance->Stop(true);
					m_fadingOutBgm.instance.reset();
				}
				evictedFading = std::move(m_fadingOutBgm.normalizedPath);
				m_fadingOutBgm.normalizedPath.clear();

				m_fadingOutBgm = std::move(m_currentBgm);
				m_crossfadeTimer = 0.0f;
				m_crossfadeDuration = crossfadeDuration;
				m_isCrossfading = true;

				newInstance->SetVolume(0.0f);
				newInstance->Play(loop);
			}
			else
			{
				if (m_currentBgm.instance)
				{
					m_currentBgm.instance->Stop(true);
					m_currentBgm.instance.reset();
				}
				evictedCurrent = std::move(m_currentBgm.normalizedPath);
				m_currentBgm.normalizedPath.clear();

				if (m_fadingOutBgm.instance)
				{
					m_fadingOutBgm.instance->Stop(true);
					m_fadingOutBgm.instance.reset();
				}
				evictedFading = std::move(m_fadingOutBgm.normalizedPath);
				m_fadingOutBgm.normalizedPath.clear();
				m_isCrossfading = false;

				newInstance->SetVolume(std::clamp(volume * bgmBusGain, 0.0f, 2.0f));
				newInstance->Play(loop);
			}

			m_currentBgm.instance = std::move(newInstance);
			m_currentBgm.normalizedPath = normKey;
			m_currentBgm.baseVolume = volume;
			m_currentBgm.pitch = clampedPitch;
			m_currentBgm.isLooping = loop;

			EvictUnusedBgm(evictedCurrent);
			EvictUnusedBgm(evictedFading);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	void AudioSystem::StopBGM(float fadeOutDuration)
	{
		if (!m_currentBgm.instance) return;

		if (fadeOutDuration > 0.01f && m_currentBgm.instance->GetState() == DirectX::PLAYING)
		{
			std::string evictedFading;
			if (m_fadingOutBgm.instance)
			{
				m_fadingOutBgm.instance->Stop(true);
				m_fadingOutBgm.instance.reset();
			}
			evictedFading = std::move(m_fadingOutBgm.normalizedPath);
			m_fadingOutBgm.normalizedPath.clear();

			m_fadingOutBgm = std::move(m_currentBgm);
			m_currentBgm.normalizedPath.clear();
			m_crossfadeTimer = 0.0f;
			m_crossfadeDuration = fadeOutDuration;
			m_isCrossfading = true;
			EvictUnusedBgm(evictedFading);
		}
		else
		{
			m_currentBgm.instance->Stop(true);
			m_currentBgm.instance.reset();
			std::string evictedCurrent = std::move(m_currentBgm.normalizedPath);
			m_currentBgm.normalizedPath.clear();
			std::string evictedFading;
			if (m_fadingOutBgm.instance)
			{
				m_fadingOutBgm.instance->Stop(true);
				m_fadingOutBgm.instance.reset();
			}
			evictedFading = std::move(m_fadingOutBgm.normalizedPath);
			m_fadingOutBgm.normalizedPath.clear();
			m_isCrossfading = false;

			EvictUnusedBgm(evictedCurrent);
			EvictUnusedBgm(evictedFading);
		}
	}

	bool AudioSystem::IsBGMPlaying() const
	{
		return m_currentBgm.instance != nullptr && m_currentBgm.instance->GetState() == DirectX::PLAYING;
	}

	void AudioSystem::TriggerSidechainDuck(const SidechainDuckConfig& config)
	{
		if (!config.enabled) return;
		size_t idx = static_cast<size_t>(config.targetBus);
		if (idx >= m_buses.size()) return;

		AudioBusState& busState = m_buses[idx];
		float clampedTarget = std::clamp(config.targetVolume, 0.0f, 1.0f);

		// - Minimum-floor envelope protection: rapid consecutive clashes hold at the target floor rather than multiplying to zero
		busState.targetDuckGain = std::min(busState.targetDuckGain, clampedTarget);
		busState.duckAttackSpeed = std::max(1.0f, config.attackSpeed);
		busState.duckHoldTimer = std::max(busState.duckHoldTimer, std::max(0.0f, config.holdDuration));
		busState.duckReleaseSpeed = std::max(0.2f, config.releaseSpeed);
	}

	void AudioSystem::ResetAllDucking()
	{
		for (auto& bus : m_buses)
		{
			bus.currentDuckGain = 1.0f;
			bus.targetDuckGain = 1.0f;
			bus.duckHoldTimer = 0.0f;
		}
	}

	void AudioSystem::Update(float unscaledDeltaTime, const DirectX::SimpleMath::Vector3& listenerPos)
	{
		if (!m_isInitialized) Initialize();

		float dt = std::clamp(unscaledDeltaTime, 0.0f, 0.1f);
		m_totalUnscaledTime += dt;
		m_listenerPosition = listenerPos;

		if (m_audioEngine)
		{
			if (!m_audioEngine->Update())
			{
				if (m_audioEngine->IsCriticalError())
				{
					m_isAudioDeviceAvailable = false;
				}
			}
		}

		// - Advance Sidechain Ducking Envelopes (Attack -> Hold -> Release Blend) across all buses
		for (auto& bus : m_buses)
		{
			if (bus.targetDuckGain < 0.999f)
			{
				if (bus.currentDuckGain > bus.targetDuckGain + 0.005f)
				{
					// - Attack phase: rapidly drop volume toward targetDuckGain
					float step = std::min(1.0f, bus.duckAttackSpeed * dt);
					bus.currentDuckGain += (bus.targetDuckGain - bus.currentDuckGain) * step;
				}
				else
				{
					// - Hold phase: sustain ducked gain while clash resonates
					bus.currentDuckGain = bus.targetDuckGain;
					if (bus.duckHoldTimer > 0.0f)
					{
						bus.duckHoldTimer -= dt;
					}
					if (bus.duckHoldTimer <= 0.0f)
					{
						bus.duckHoldTimer = 0.0f;
						bus.targetDuckGain = 1.0f;
					}
				}
			}
			else if (bus.currentDuckGain < 0.999f)
			{
				// - Release phase: smoothly blend volume back to 1.0f
				float step = std::min(1.0f, bus.duckReleaseSpeed * dt);
				bus.currentDuckGain += (1.0f - bus.currentDuckGain) * step;
				if (bus.currentDuckGain >= 0.998f)
				{
					bus.currentDuckGain = 1.0f;
				}
			}
		}

		// - Update Equal-Power BGM Crossfading & Real-Time Bus Ducking Modulation
		float bgmBusGain = GetEffectiveBusGain(AudioBus::BGM);
		if (m_isCrossfading)
		{
			m_crossfadeTimer += dt;
			float u = (m_crossfadeDuration > 0.001f) ? std::clamp(m_crossfadeTimer / m_crossfadeDuration, 0.0f, 1.0f) : 1.0f;

			float outFade = std::cos(u * kHalfPi);
			float inFade = std::sin(u * kHalfPi);

			if (m_fadingOutBgm.instance)
			{
				m_fadingOutBgm.instance->SetVolume(std::clamp(m_fadingOutBgm.baseVolume * bgmBusGain * outFade, 0.0f, 2.0f));
			}
			if (m_currentBgm.instance)
			{
				m_currentBgm.instance->SetVolume(std::clamp(m_currentBgm.baseVolume * bgmBusGain * inFade, 0.0f, 2.0f));
			}

			if (u >= 1.0f)
			{
				if (m_fadingOutBgm.instance)
				{
					m_fadingOutBgm.instance->Stop(true);
					m_fadingOutBgm.instance.reset();
				}
				std::string evictedFading = std::move(m_fadingOutBgm.normalizedPath);
				m_fadingOutBgm.normalizedPath.clear();
				m_isCrossfading = false;
				EvictUnusedBgm(evictedFading);
			}
		}
		else if (m_currentBgm.instance)
		{
			if (m_currentBgm.instance->GetState() == DirectX::PLAYING)
			{
				m_currentBgm.instance->SetVolume(std::clamp(m_currentBgm.baseVolume * bgmBusGain, 0.0f, 2.0f));
			}
		}

		// - Update Active SFX & Ambient Voices (Real-time bus gain + 3D spatial attenuation + finished voice cleanup)
		for (auto it = m_activeVoices.begin(); it != m_activeVoices.end();)
		{
			if (!it->instance || it->instance->GetState() == DirectX::STOPPED)
			{
				it = m_activeVoices.erase(it);
				continue;
			}

			float busGain = GetEffectiveBusGain(it->bus);
			float spatial = it->is3D ? Compute3DAttenuation(it->worldPos, it->minDistance, it->maxDistance) : 1.0f;
			it->instance->SetVolume(std::clamp(it->baseVolume * busGain * spatial, 0.0f, 2.0f));
			++it;
		}
	}

	void AudioSystem::UpdateActor3DPosition(HEIN::ActorID ownerActorID, const DirectX::SimpleMath::Vector3& worldPos)
	{
		if (ownerActorID == INVALID_ACTOR_ID) return;
		for (auto& voice : m_activeVoices)
		{
			if (voice.ownerActorID == ownerActorID && voice.is3D)
			{
				voice.worldPos = worldPos;
			}
		}
	}

	void AudioSystem::Suspend()
	{
		if (m_audioEngine)
		{
			m_audioEngine->Suspend();
		}
	}

	void AudioSystem::Resume()
	{
		if (m_audioEngine)
		{
			m_audioEngine->Resume();
		}
	}

	void AudioSystem::SetBusVolume(AudioBus bus, float volume)
	{
		size_t idx = static_cast<size_t>(bus);
		if (idx < m_buses.size())
		{
			m_buses[idx].baseVolume = std::clamp(volume, 0.0f, 2.0f);
		}
	}

	float AudioSystem::GetBusVolume(AudioBus bus) const
	{
		size_t idx = static_cast<size_t>(bus);
		return (idx < m_buses.size()) ? m_buses[idx].baseVolume : 1.0f;
	}

	void AudioSystem::SetBusMuted(AudioBus bus, bool muted)
	{
		size_t idx = static_cast<size_t>(bus);
		if (idx < m_buses.size())
		{
			m_buses[idx].muted = muted;
		}
	}

	bool AudioSystem::IsBusMuted(AudioBus bus) const
	{
		size_t idx = static_cast<size_t>(bus);
		return (idx < m_buses.size()) ? m_buses[idx].muted : false;
	}

	float AudioSystem::GetBusDuckGain(AudioBus bus) const
	{
		size_t idx = static_cast<size_t>(bus);
		return (idx < m_buses.size()) ? m_buses[idx].currentDuckGain : 1.0f;
	}

	float AudioSystem::GetEffectiveBusGain(AudioBus bus) const
	{
		const AudioBusState& master = m_buses[static_cast<size_t>(AudioBus::Master)];
		if (master.muted) return 0.0f;
		float masterGain = master.baseVolume * master.currentDuckGain;

		size_t idx = static_cast<size_t>(bus);
		if (idx == static_cast<size_t>(AudioBus::Master) || idx >= m_buses.size())
		{
			return masterGain;
		}

		const AudioBusState& target = m_buses[idx];
		if (target.muted) return 0.0f;
		return masterGain * target.baseVolume * target.currentDuckGain;
	}
}
