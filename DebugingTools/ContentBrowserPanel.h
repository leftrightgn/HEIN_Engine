#pragma once
#include "Assets/AssetTypes.h"
#include <d3d11.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

struct GameContext;

namespace HEIN
{
	class Actor;
	class ActorManager;

	struct ContentBrowserAction
	{
		enum class Kind : uint8_t
		{
			None = 0,
			InstantiatePrefab,
			InstantiateStaticMesh,
			InstantiateSkinnedMesh,
			OpenScene
		};

		Kind kind = Kind::None;
		AssetID assetID = INVALID_ASSET_ID;
		std::string virtualPath;
	};

	/**
	 * @class ContentBrowserPanel
	 * @brief Dockable Unreal/Unity-style ImGui Content Browser backed by AssetRegistry with drag-and-drop and lazy thumbnails.
	 */
	class ContentBrowserPanel
	{
	public:
		ContentBrowserPanel() = default;
		~ContentBrowserPanel() = default;

		void ReleaseGPUResources();

		ContentBrowserAction Draw(
			GameContext& gameContext,
			ActorManager& actorManager,
			Actor* selectedActor,
			bool* pOpen = nullptr
		);

		const std::string& GetCurrentFolder() const noexcept { return m_currentFolder; }
		void SetCurrentFolder(const std::string& virtualFolder);
		void NotifyStatus(const std::string& message, float durationSec = 3.0f);

	private:
		std::string m_currentFolder = "Resources";
		char m_searchBuffer[128] = {};
		int m_typeFilterIndex = 0;
		float m_tileSize = 84.0f;

		// Modal state for Rename / New Folder / Delete confirmation.
		AssetID m_pendingRenameID = INVALID_ASSET_ID;
		char m_renameBuffer[128] = {};
		bool m_openRenameModal = false;

		AssetID m_pendingDeleteID = INVALID_ASSET_ID;
		std::string m_pendingDeleteName;
		bool m_openDeleteModal = false;

		char m_newFolderBuffer[128] = {};
		bool m_openNewFolderModal = false;

		std::string m_statusMessage;
		float m_statusTimer = 0.0f;

		// Lazy GPU thumbnail cache for texture tiles (capped per frame to avoid UI hitches).
		ID3D11Device* m_thumbnailDevice = nullptr;
		std::unordered_map<AssetID, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> m_thumbnails;
		std::unordered_map<AssetID, bool> m_thumbnailFailed;

		ID3D11ShaderResourceView* GetOrQueueThumbnail(
			ID3D11Device* device,
			const AssetMetadata& meta,
			int& remainingLoadsThisFrame
		);

		void DrawFolderTreeNode(const std::string& virtualFolder, GameContext& gameContext);
		void DrawBreadcrumbs();
		void DrawModals(GameContext& gameContext);
	};
}
