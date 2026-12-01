#include "pch.h"
#include "Assets/PrefabAsset.h"
#include "Assets/AssetRegistry.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include <filesystem>
#include <fstream>

namespace HEIN
{
	static std::string EnsurePrefabExtension(std::string path)
	{
		path = NormalizeVirtualPath(path);
		const std::string lower = ToLowerAscii(path);
		constexpr const char* suffix = ".prefab.json";
		if (lower.size() >= 12 && lower.compare(lower.size() - 12, 12, suffix) == 0)
		{
			return path;
		}
		if (lower.size() >= 5 && lower.compare(lower.size() - 5, 5, ".json") == 0)
		{
			return path.substr(0, path.size() - 5) + suffix;
		}
		return path + suffix;
	}

	bool PrefabAsset::SaveActorTreeToPrefab(
		Actor* rootActor,
		ActorManager& manager,
		AssetRegistry& registry,
		const std::string& virtualPath,
		AssetID* outAssetID,
		std::string* outError
	)
	{
		if (!rootActor)
		{
			if (outError) *outError = "Cannot save null actor as prefab.";
			return false;
		}

		const std::string finalVirtualPath = EnsurePrefabExtension(virtualPath);
		const std::filesystem::path diskPath = registry.ResolveDiskPath(finalVirtualPath);
		std::error_code ec;
		std::filesystem::create_directories(diskPath.parent_path(), ec);

		// Reuse existing AssetID if overwriting an existing prefab so scene references remain intact.
		AssetID prefabID = INVALID_ASSET_ID;
		if (const AssetMetadata* existing = registry.FindByPath(finalVirtualPath))
		{
			prefabID = existing->id;
		}

		nlohmann::json prefabDoc;
		prefabDoc["PrefabVersion"] = kCurrentPrefabVersion;
		prefabDoc["PrefabAssetID"] = prefabID;
		prefabDoc["RootActor"] = rootActor->Serialize(&manager);

		{
			std::ofstream out(diskPath);
			if (!out.is_open())
			{
				if (outError) *outError = "Failed to open prefab file for writing.";
				return false;
			}
			out << prefabDoc.dump(4);
		}

		const AssetID registeredID = registry.GetOrRegisterPath(finalVirtualPath);
		if (registeredID != INVALID_ASSET_ID && prefabID == INVALID_ASSET_ID)
		{
			// Stamp the newly allocated AssetID back into the saved prefab header.
			prefabDoc["PrefabAssetID"] = registeredID;
			std::ofstream rewrite(diskPath);
			if (rewrite.is_open())
			{
				rewrite << prefabDoc.dump(4);
			}
		}

		if (outAssetID) *outAssetID = registeredID;
		return registeredID != INVALID_ASSET_ID;
	}

	bool PrefabAsset::LoadPrefabJson(
		const AssetRef& prefabRef,
		AssetRegistry& registry,
		nlohmann::json& outPrefabJson,
		std::string* outError
	)
	{
		std::error_code ec;
		const std::filesystem::path diskPath = registry.ResolveDiskPath(prefabRef);
		if (diskPath.empty() || !std::filesystem::exists(diskPath, ec))
		{
			if (outError) *outError = "Prefab file does not exist on disk.";
			return false;
		}

		std::ifstream file(diskPath);
		if (!file.is_open())
		{
			if (outError) *outError = "Failed to open prefab file.";
			return false;
		}

		try
		{
			nlohmann::json parsed;
			file >> parsed;
			if (!parsed.is_object() || !parsed.contains("RootActor") || !parsed["RootActor"].is_object())
			{
				if (outError) *outError = "Invalid prefab schema: missing RootActor object.";
				return false;
			}
			outPrefabJson = std::move(parsed);
			return true;
		}
		catch (const std::exception& e)
		{
			if (outError) *outError = e.what();
			return false;
		}
	}
}
