#pragma once
#include "Common/json.hpp"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

namespace HEIN
{
	using AssetID = uint64_t;
	constexpr AssetID INVALID_ASSET_ID = 0ull;

	enum class AssetType : uint8_t
	{
		Unknown = 0,
		StaticMesh,
		SkinnedMesh,
		Animation,
		Texture,
		Audio,
		Shader,
		Font,
		Scene,
		Prefab,
		AnimSet,
		MotionDB,
		Stance,
		CombatConfig,
		VFX,
		PostProcess,
		FoliageData,
		CollisionMesh,
		SoundBank
	};

	struct AssetMetadata
	{
		AssetID id = INVALID_ASSET_ID;
		AssetType type = AssetType::Unknown;
		std::string virtualPath;
		std::string fileName;
		std::string extension;
		uint64_t fileSizeBytes = 0;
		int64_t lastWriteTicks = 0;
	};

	// Serializable reference carrying both a stable AssetID and a fallback virtual path
	// so existing plain-string scene JSON files upgrade cleanly without breaking.
	struct AssetRef
	{
		AssetID id = INVALID_ASSET_ID;
		std::string cachedPath;

		bool IsValid() const noexcept
		{
			return id != INVALID_ASSET_ID || !cachedPath.empty();
		}

		void Clear()
		{
			id = INVALID_ASSET_ID;
			cachedPath.clear();
		}

		nlohmann::json Serialize() const
		{
			nlohmann::json j;
			j["AssetID"] = id;
			j["Path"] = cachedPath;
			return j;
		}

		void Deserialize(const nlohmann::json& data)
		{
			Clear();
			if (data.is_string())
			{
				cachedPath = data.get<std::string>();
			}
			else if (data.is_object())
			{
				if (data.contains("AssetID") && data["AssetID"].is_number_unsigned())
				{
					id = data["AssetID"].get<AssetID>();
				}
				if (data.contains("Path") && data["Path"].is_string())
				{
					cachedPath = data["Path"].get<std::string>();
				}
			}
		}
	};

	inline std::string ToLowerAscii(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}

	inline std::string NormalizeVirtualPath(std::string path)
	{
		for (char& c : path)
		{
			if (c == '\\') c = '/';
		}
		while (path.size() >= 2 && path[0] == '.' && path[1] == '/')
		{
			path.erase(0, 2);
		}
		while (!path.empty() && path.front() == '/')
		{
			path.erase(0, 1);
		}
		// Collapse accidental duplicate slashes into single forward slashes.
		std::string cleaned;
		cleaned.reserve(path.size());
		bool prevSlash = false;
		for (char c : path)
		{
			if (c == '/')
			{
				if (!prevSlash) cleaned.push_back(c);
				prevSlash = true;
			}
			else
			{
				cleaned.push_back(c);
				prevSlash = false;
			}
		}
		while (!cleaned.empty() && cleaned.back() == '/')
		{
			cleaned.pop_back();
		}
		return cleaned;
	}

	inline const char* AssetTypeToDisplayName(AssetType type) noexcept
	{
		switch (type)
		{
		case AssetType::StaticMesh:    return "StaticMesh";
		case AssetType::SkinnedMesh:   return "SkinnedMesh";
		case AssetType::Animation:     return "Animation";
		case AssetType::Texture:       return "Texture";
		case AssetType::Audio:         return "Audio";
		case AssetType::Shader:        return "Shader";
		case AssetType::Font:          return "Font";
		case AssetType::Scene:         return "Scene";
		case AssetType::Prefab:        return "Prefab";
		case AssetType::AnimSet:       return "AnimSet";
		case AssetType::MotionDB:      return "MotionDB";
		case AssetType::Stance:        return "Stance";
		case AssetType::CombatConfig:  return "Combat";
		case AssetType::VFX:           return "VFX";
		case AssetType::PostProcess:   return "PostProcess";
		case AssetType::FoliageData:   return "Foliage";
		case AssetType::CollisionMesh: return "Collider";
		case AssetType::SoundBank:     return "SoundBank";
		default:                       return "Asset";
		}
	}

	inline const char* AssetTypeToShortBadge(AssetType type) noexcept
	{
		switch (type)
		{
		case AssetType::StaticMesh:    return "MESH";
		case AssetType::SkinnedMesh:   return "SKEL";
		case AssetType::Animation:     return "ANIM";
		case AssetType::Texture:       return "TEX";
		case AssetType::Audio:         return "SFX";
		case AssetType::Shader:        return "SHDR";
		case AssetType::Font:          return "FONT";
		case AssetType::Scene:         return "SCNE";
		case AssetType::Prefab:        return "PREF";
		case AssetType::AnimSet:       return "ASET";
		case AssetType::MotionDB:      return "MDB";
		case AssetType::Stance:        return "STNC";
		case AssetType::CombatConfig:  return "CMBT";
		case AssetType::VFX:           return "VFX";
		case AssetType::PostProcess:   return "POST";
		case AssetType::FoliageData:   return "FOLI";
		case AssetType::CollisionMesh: return "COLL";
		case AssetType::SoundBank:     return "BANK";
		default:                       return "FILE";
		}
	}

	// Classifies an asset from its extension and normalized virtual folder path.
	inline AssetType ClassifyAssetType(const std::string& virtualPath, const std::string& extension)
	{
		const std::string ext = ToLowerAscii(extension);
		const std::string lowerPath = ToLowerAscii(virtualPath);

		if (ext == ".sdkmesh_anim") return AssetType::Animation;
		if (ext == ".dds" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" || ext == ".r16")
		{
			return AssetType::Texture;
		}
		if (ext == ".wav" || ext == ".ogg" || ext == ".mp3") return AssetType::Audio;
		if (ext == ".cso" || ext == ".hlsl" || ext == ".hlsli") return AssetType::Shader;
		if (ext == ".spritefont") return AssetType::Font;
		if (ext == ".obj") return AssetType::CollisionMesh;
		if (ext == ".grassbin" || ext == ".foliage") return AssetType::FoliageData;
		if (ext == ".bin" && (lowerPath.find("foliage") != std::string::npos || lowerPath.find("grass") != std::string::npos))
		{
			return AssetType::FoliageData;
		}
		if (ext == ".cmo" || ext == ".sdkmesh")
		{
			// Models that sit alongside animation clips or character folders default to SkinnedMesh when indicated,
			// while stage/prop folders classify as StaticMesh; either can still be dropped or picked freely.
			if (lowerPath.find("/stage/") != std::string::npos || lowerPath.find("weapon") != std::string::npos ||
				lowerPath.find("sword") != std::string::npos || lowerPath.find("shield") != std::string::npos ||
				lowerPath.find("pillar") != std::string::npos || lowerPath.find("stair") != std::string::npos)
			{
				return AssetType::StaticMesh;
			}
			return AssetType::SkinnedMesh;
		}
		if (ext == ".json")
		{
			if (lowerPath.size() >= 12 && lowerPath.compare(lowerPath.size() - 12, 12, ".prefab.json") == 0)
			{
				return AssetType::Prefab;
			}
			if (lowerPath.size() >= 15 && lowerPath.compare(lowerPath.size() - 15, 15, ".soundbank.json") == 0)
			{
				return AssetType::SoundBank;
			}
			if (lowerPath.find("/data/audio/") != std::string::npos) return AssetType::SoundBank;
			if (lowerPath.find("/prefabs/") != std::string::npos) return AssetType::Prefab;
			if (lowerPath.find("/animsets/") != std::string::npos)
			{
				return (lowerPath.find("motiondb") != std::string::npos) ? AssetType::MotionDB : AssetType::AnimSet;
			}
			if (lowerPath.find("/stances/") != std::string::npos) return AssetType::Stance;
			if (lowerPath.find("/combat/") != std::string::npos) return AssetType::CombatConfig;
			if (lowerPath.find("/vfx/") != std::string::npos) return AssetType::VFX;
			if (lowerPath.find("/postprocess/") != std::string::npos) return AssetType::PostProcess;
			if (lowerPath.find("foliage") != std::string::npos) return AssetType::FoliageData;
			if (lowerPath.find("scene") != std::string::npos && lowerPath.find("transition") == std::string::npos)
			{
				return AssetType::Scene;
			}
		}
		return AssetType::Unknown;
	}
}
