#pragma once
#include "Assets/AssetTypes.h"
#include <string>

struct GameContext;

namespace HEIN
{
	// ImGui drag-and-drop payload emitted by ContentBrowserPanel and accepted by Inspector slots and Scene View.
	constexpr const char* HEIN_ASSET_DRAG_PAYLOAD = "HEIN_ASSET_PAYLOAD";

	struct AssetDragPayload
	{
		AssetID id = INVALID_ASSET_ID;
		AssetType type = AssetType::Unknown;
		char virtualPath[260] = {};
	};

	/**
	 * @class AssetPickerWidget
	 * @brief Reusable Inspector slot displaying an asset pill, searchable AssetRegistry picker popup, and drag-and-drop target.
	 */
	class AssetPickerWidget
	{
	public:
		// Returns true when the user assigns or clears the asset path.
		static bool DrawAssetSlot(
			const char* label,
			std::string& inOutVirtualPath,
			AssetType filterType,
			GameContext& gameContext,
			AssetID* optionalOutID = nullptr,
			bool allowAnyMeshType = false
		);

		static bool DrawAssetSlotW(
			const char* label,
			std::wstring& inOutVirtualPath,
			AssetType filterType,
			GameContext& gameContext,
			AssetID* optionalOutID = nullptr,
			bool allowAnyMeshType = false
		);

		static bool IsTypeCompatible(AssetType candidate, AssetType required, bool allowAnyMeshType) noexcept;
	};
}
