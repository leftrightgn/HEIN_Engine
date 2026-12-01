#pragma once
#include "AssetTypes.h"
#include "Common/json.hpp"
#include <string>

namespace HEIN
{
	class Actor;
	class ActorManager;
	class AssetRegistry;

	/**
	 * @class PrefabAsset
	 * @brief Saves and loads reusable Actor hierarchies (.prefab.json) through AssetRegistry.
	 */
	class PrefabAsset
	{
	public:
		static constexpr int kCurrentPrefabVersion = 1;

		static bool SaveActorTreeToPrefab(
			Actor* rootActor,
			ActorManager& manager,
			AssetRegistry& registry,
			const std::string& virtualPath,
			AssetID* outAssetID = nullptr,
			std::string* outError = nullptr
		);

		static bool LoadPrefabJson(
			const AssetRef& prefabRef,
			AssetRegistry& registry,
			nlohmann::json& outPrefabJson,
			std::string* outError = nullptr
		);
	};
}
