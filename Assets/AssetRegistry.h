#pragma once
#include "AssetTypes.h"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace HEIN
{
	/**
	 * @class AssetRegistry
	 * @brief Central GUID-backed asset index and path authority mounted on the project's Resources/ directory.
	 */
	class AssetRegistry
	{
	public:
		AssetRegistry() = default;
		~AssetRegistry() = default;

		static AssetRegistry* GetActiveInstance() noexcept { return s_activeInstance; }
		static void SetActiveInstance(AssetRegistry* instance) noexcept { s_activeInstance = instance; }

		bool Initialize(const std::filesystem::path& explicitContentRoot = {});
		void Shutdown();
		void Refresh();

		bool IsInitialized() const noexcept { return m_initialized; }
		const std::filesystem::path& GetContentRootDiskPath() const noexcept { return m_contentRootDiskPath; }
		size_t GetAssetCount() const noexcept { return m_byID.size(); }

		// Resolves an AssetID, AssetRef, or virtual/legacy relative path into a real filesystem path.
		std::filesystem::path ResolveDiskPath(AssetID id) const;
		std::filesystem::path ResolveDiskPath(const AssetRef& ref) const;
		std::filesystem::path ResolveDiskPath(const std::string& virtualOrLegacyPath) const;
		std::wstring ResolveDiskPathW(const std::wstring& virtualOrLegacyPath) const;

		// Global single-authority convenience resolvers backed by the active AssetRegistry instance.
		static std::string ResolvePath(const std::string& virtualOrLegacyPath);
		static std::wstring ResolvePathW(const std::wstring& virtualOrLegacyPath);
		static std::wstring ResolveShaderPathW(const std::wstring& csoFilename);
		static std::string ResolveWritePath(const std::string& virtualPath);

		// Converts an absolute or candidate path under the content root into a canonical "Resources/..." virtual path.
		std::string MakeVirtualPath(const std::filesystem::path& diskOrRelativePath) const;

		const AssetMetadata* FindByID(AssetID id) const;
		const AssetMetadata* FindByPath(const std::string& virtualOrLegacyPath) const;
		AssetID GetOrRegisterPath(const std::string& virtualOrLegacyPath);

		// Folder and query helpers for the Content Browser and Asset Picker widgets.
		std::vector<std::string> GetSubfolders(const std::string& virtualFolder) const;
		std::vector<const AssetMetadata*> GetAssetsInFolder(const std::string& virtualFolder, bool recursive = false) const;
		std::vector<const AssetMetadata*> GetAssetsByType(AssetType type) const;
		std::vector<const AssetMetadata*> SearchAssets(const std::string& query, AssetType filterType = AssetType::Unknown) const;

		// Authoring operations that preserve stable AssetIDs across renames and moves.
		bool CreateFolder(const std::string& virtualFolder);
		bool RenameAsset(AssetID id, const std::string& newFileName, std::string* outError = nullptr);
		bool MoveAsset(AssetID id, const std::string& destVirtualFolder, std::string* outError = nullptr);
		bool DeleteAsset(AssetID id, std::string* outError = nullptr);
		AssetID ImportExternalFile(
			const std::filesystem::path& sourceFile,
			const std::string& destVirtualFolder,
			std::string* outError = nullptr
		);

		bool SaveRegistryIndex() const;
		bool LoadRegistryIndex();

	private:
		static AssetRegistry* s_activeInstance;

		std::filesystem::path m_contentRootDiskPath;
		std::filesystem::path m_registryIndexDiskPath;
		bool m_initialized = false;

		std::unordered_map<AssetID, AssetMetadata> m_byID;
		std::unordered_map<std::string, AssetID> m_byLowerVirtualPath;

		AssetID GenerateUniqueAssetID() const;
		void ScanDirectoryRecursive(const std::filesystem::path& dir);
		void IndexFileEntry(const std::filesystem::path& filePath, AssetID preferredID = INVALID_ASSET_ID);
		static std::string CanonicalLookupKey(const std::string& virtualPath);
	};
}
