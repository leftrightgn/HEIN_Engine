#include "pch.h"
#include "Assets/AssetRegistry.h"
#include "Common/StringUtils.h"
#include <algorithm>
#include <fstream>
#include <random>

namespace HEIN
{
	AssetRegistry* AssetRegistry::s_activeInstance = nullptr;

	// Strip any leading project or relative prefix before "Resources/" so legacy paths resolve identically without hardcoding project names.
	static std::string StripContentRootPrefix(const std::string& rawPath)
	{
		std::string norm = NormalizeVirtualPath(rawPath);
		const std::string lower = ToLowerAscii(norm);
		const size_t resSlashPos = lower.find("resources/");
		if (resSlashPos != std::string::npos && (resSlashPos == 0 || lower[resSlashPos - 1] == '/'))
		{
			return norm.substr(resSlashPos + 10);
		}
		if (lower == "resources" || (lower.size() > 10 && lower.compare(lower.size() - 10, 10, "/resources") == 0))
		{
			return "";
		}
		return norm;
	}

	// Generic content-root finder that checks cwd, parent folders, and executable siblings for a Resources directory.
	static std::filesystem::path DiscoverContentRootDirectory()
	{
		std::error_code ec;
		const std::filesystem::path directCandidates[] = {
			"Resources",
			"../Resources",
			"../../Resources"
		};
		for (const auto& cand : directCandidates)
		{
			if (std::filesystem::exists(cand, ec) && std::filesystem::is_directory(cand, ec))
			{
				return std::filesystem::weakly_canonical(cand, ec);
			}
		}

		WCHAR exeBuf[MAX_PATH] = {};
		const DWORD len = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
		std::vector<std::filesystem::path> searchBases = { ".", "..", "../.." };
		if (len > 0 && len < MAX_PATH)
		{
			const std::filesystem::path exeDir = std::filesystem::path(exeBuf).parent_path();
			if (std::filesystem::exists(exeDir / "Resources", ec) && std::filesystem::is_directory(exeDir / "Resources", ec))
			{
				return std::filesystem::weakly_canonical(exeDir / "Resources", ec);
			}
			searchBases.push_back(exeDir);
			searchBases.push_back(exeDir.parent_path());
			searchBases.push_back(exeDir.parent_path().parent_path());
		}

		// Scan immediate child project folders (e.g. <Solution>/<GameProject>/Resources) without hardcoding any project name.
		for (const auto& base : searchBases)
		{
			if (!std::filesystem::exists(base, ec) || !std::filesystem::is_directory(base, ec)) continue;
			for (const auto& entry : std::filesystem::directory_iterator(base, std::filesystem::directory_options::skip_permission_denied, ec))
			{
				if (!entry.is_directory(ec)) continue;
				const std::filesystem::path resDir = entry.path() / "Resources";
				if (std::filesystem::exists(resDir, ec) && std::filesystem::is_directory(resDir, ec))
				{
					return std::filesystem::weakly_canonical(resDir, ec);
				}
			}
		}
		return {};
	}

	std::string AssetRegistry::CanonicalLookupKey(const std::string& virtualPath)
	{
		const std::string rel = StripContentRootPrefix(virtualPath);
		return rel.empty() ? "resources" : ToLowerAscii("resources/" + rel);
	}

	bool AssetRegistry::Initialize(const std::filesystem::path& explicitContentRoot)
	{
		s_activeInstance = this;
		m_initialized = false;
		m_contentRootDiskPath.clear();

		std::error_code ec;
		if (!explicitContentRoot.empty() && std::filesystem::exists(explicitContentRoot, ec))
		{
			m_contentRootDiskPath = std::filesystem::weakly_canonical(explicitContentRoot, ec);
		}
		else
		{
			m_contentRootDiskPath = DiscoverContentRootDirectory();
		}

		if (m_contentRootDiskPath.empty())
		{
			m_contentRootDiskPath = std::filesystem::absolute("Resources", ec);
		}

		m_registryIndexDiskPath = m_contentRootDiskPath / "Data" / "AssetRegistry.json";
		std::filesystem::create_directories(m_registryIndexDiskPath.parent_path(), ec);

		Refresh();
		m_initialized = true;
		return true;
	}

	void AssetRegistry::Shutdown()
	{
		if (m_initialized)
		{
			SaveRegistryIndex();
		}
		m_byID.clear();
		m_byLowerVirtualPath.clear();
		m_initialized = false;
		if (s_activeInstance == this)
		{
			s_activeInstance = nullptr;
		}
	}

	bool AssetRegistry::LoadRegistryIndex()
	{
		std::error_code ec;
		if (!std::filesystem::exists(m_registryIndexDiskPath, ec)) return false;

		std::ifstream file(m_registryIndexDiskPath);
		if (!file.is_open()) return false;

		try
		{
			nlohmann::json doc;
			file >> doc;
			if (!doc.contains("Assets") || !doc["Assets"].is_array()) return false;

			for (const auto& entry : doc["Assets"])
			{
				if (!entry.contains("AssetID") || !entry.contains("VirtualPath")) continue;
				const AssetID id = entry["AssetID"].get<AssetID>();
				const std::string vpath = NormalizeVirtualPath(entry["VirtualPath"].get<std::string>());
				if (id == INVALID_ASSET_ID || vpath.empty()) continue;

				AssetMetadata meta;
				meta.id = id;
				meta.virtualPath = vpath;
				const std::filesystem::path p = StringUtils::Utf8ToPath(vpath);
				meta.fileName = StringUtils::PathToUtf8(p.filename());
				meta.extension = StringUtils::PathToUtf8(p.extension());
				meta.type = ClassifyAssetType(vpath, meta.extension);
				m_byID[id] = meta;
				m_byLowerVirtualPath[CanonicalLookupKey(vpath)] = id;
			}
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool AssetRegistry::SaveRegistryIndex() const
	{
		if (m_registryIndexDiskPath.empty()) return false;

		std::error_code ec;
		std::filesystem::create_directories(m_registryIndexDiskPath.parent_path(), ec);

		std::vector<const AssetMetadata*> sorted;
		sorted.reserve(m_byID.size());
		for (const auto& [id, meta] : m_byID)
		{
			sorted.push_back(&meta);
		}
		std::sort(sorted.begin(), sorted.end(), [](const AssetMetadata* a, const AssetMetadata* b)
		{
			return ToLowerAscii(a->virtualPath) < ToLowerAscii(b->virtualPath);
		});

		nlohmann::json doc;
		doc["RegistryVersion"] = 1;
		nlohmann::json arr = nlohmann::json::array();
		for (const AssetMetadata* meta : sorted)
		{
			nlohmann::json item;
			item["AssetID"] = meta->id;
			item["VirtualPath"] = meta->virtualPath;
			item["Type"] = AssetTypeToDisplayName(meta->type);
			arr.push_back(std::move(item));
		}
		doc["Assets"] = std::move(arr);

		std::ofstream out(m_registryIndexDiskPath);
		if (!out.is_open()) return false;
		out << doc.dump(2);
		return true;
	}

	void AssetRegistry::Refresh()
	{
		// Preserve previously assigned AssetIDs from memory and disk index before re-scanning.
		std::unordered_map<std::string, AssetID> preservedPathToID;
		for (const auto& [key, id] : m_byLowerVirtualPath)
		{
			preservedPathToID[key] = id;
		}

		std::error_code ec;
		if (std::filesystem::exists(m_registryIndexDiskPath, ec))
		{
			std::ifstream file(m_registryIndexDiskPath);
			if (file.is_open())
			{
				try
				{
					nlohmann::json doc;
					file >> doc;
					if (doc.contains("Assets") && doc["Assets"].is_array())
					{
						for (const auto& item : doc["Assets"])
						{
							if (item.contains("AssetID") && item.contains("VirtualPath"))
							{
								const AssetID id = item["AssetID"].get<AssetID>();
								const std::string key = CanonicalLookupKey(item["VirtualPath"].get<std::string>());
								if (id != INVALID_ASSET_ID && preservedPathToID.find(key) == preservedPathToID.end())
								{
									preservedPathToID[key] = id;
								}
							}
						}
					}
				}
				catch (...) {}
			}
		}

		const size_t prevCount = preservedPathToID.size();
		m_byID.clear();
		m_byLowerVirtualPath.clear();

		if (!std::filesystem::exists(m_contentRootDiskPath, ec)) return;

		const std::filesystem::path indexCanonical = std::filesystem::weakly_canonical(m_registryIndexDiskPath, ec);
		bool assignedNewID = false;
		for (const auto& entry : std::filesystem::recursive_directory_iterator(
			m_contentRootDiskPath, std::filesystem::directory_options::skip_permission_denied, ec))
		{
			if (!entry.is_regular_file(ec)) continue;
			const std::filesystem::path fileCanonical = std::filesystem::weakly_canonical(entry.path(), ec);
			if (fileCanonical == indexCanonical) continue;

			const std::string vpath = MakeVirtualPath(entry.path());
			const std::string key = CanonicalLookupKey(vpath);
			AssetID preferred = INVALID_ASSET_ID;
			auto it = preservedPathToID.find(key);
			if (it != preservedPathToID.end())
			{
				preferred = it->second;
			}
			else
			{
				assignedNewID = true;
			}
			IndexFileEntry(entry.path(), preferred);
		}

		if (assignedNewID || m_byID.size() != prevCount || !std::filesystem::exists(m_registryIndexDiskPath, ec))
		{
			SaveRegistryIndex();
		}
	}

	AssetID AssetRegistry::GenerateUniqueAssetID() const
	{
		static std::random_device rd;
		static std::mt19937_64 gen(rd());
		// Keep IDs positive in signed 64-bit space for safe JSON/ImGui interoperability.
		std::uniform_int_distribution<AssetID> dist(1ull, 0x7FFFFFFFFFFFFFFFull);
		AssetID id = INVALID_ASSET_ID;
		do
		{
			id = dist(gen);
		} while (id == INVALID_ASSET_ID || m_byID.find(id) != m_byID.end());
		return id;
	}

	void AssetRegistry::ScanDirectoryRecursive(const std::filesystem::path& dir)
	{
		std::error_code ec;
		if (!std::filesystem::exists(dir, ec)) return;
		const std::filesystem::path indexCanonical = std::filesystem::weakly_canonical(m_registryIndexDiskPath, ec);
		for (const auto& entry : std::filesystem::recursive_directory_iterator(
			dir, std::filesystem::directory_options::skip_permission_denied, ec))
		{
			if (!entry.is_regular_file(ec)) continue;
			if (std::filesystem::weakly_canonical(entry.path(), ec) == indexCanonical) continue;
			IndexFileEntry(entry.path(), INVALID_ASSET_ID);
		}
	}

	void AssetRegistry::IndexFileEntry(const std::filesystem::path& filePath, AssetID preferredID)
	{
		std::error_code ec;
		const std::string vpath = MakeVirtualPath(filePath);
		const std::string key = CanonicalLookupKey(vpath);

		AssetID id = preferredID;
		if (id == INVALID_ASSET_ID || m_byID.find(id) != m_byID.end())
		{
			auto existing = m_byLowerVirtualPath.find(key);
			id = (existing != m_byLowerVirtualPath.end()) ? existing->second : GenerateUniqueAssetID();
		}

		AssetMetadata meta;
		meta.id = id;
		meta.virtualPath = vpath;
		meta.fileName = StringUtils::PathToUtf8(filePath.filename());
		meta.extension = StringUtils::PathToUtf8(filePath.extension());
		meta.type = ClassifyAssetType(vpath, meta.extension);
		meta.fileSizeBytes = std::filesystem::file_size(filePath, ec);
		const auto ftime = std::filesystem::last_write_time(filePath, ec);
		meta.lastWriteTicks = ec ? 0ll : static_cast<int64_t>(ftime.time_since_epoch().count());

		m_byID[id] = std::move(meta);
		m_byLowerVirtualPath[key] = id;
	}

	std::string AssetRegistry::MakeVirtualPath(const std::filesystem::path& diskOrRelativePath) const
	{
		std::error_code ec;
		if (!m_contentRootDiskPath.empty())
		{
			const std::filesystem::path absPath = std::filesystem::weakly_canonical(diskOrRelativePath, ec);
			const std::filesystem::path rel = std::filesystem::relative(absPath, m_contentRootDiskPath, ec);
			if (!ec && !rel.empty())
			{
				const std::string relStr = NormalizeVirtualPath(StringUtils::PathToGenericUtf8(rel));
				if (!relStr.empty() && relStr != "." && relStr.rfind("..", 0) != 0)
				{
					return "Resources/" + relStr;
				}
			}
		}

		const std::string stripped = StripContentRootPrefix(StringUtils::PathToGenericUtf8(diskOrRelativePath));
		return stripped.empty() ? "Resources" : ("Resources/" + stripped);
	}

	std::filesystem::path AssetRegistry::ResolveDiskPath(AssetID id) const
	{
		if (id == INVALID_ASSET_ID) return {};
		const AssetMetadata* meta = FindByID(id);
		if (!meta) return {};
		return ResolveDiskPath(meta->virtualPath);
	}

	std::filesystem::path AssetRegistry::ResolveDiskPath(const AssetRef& ref) const
	{
		if (ref.id != INVALID_ASSET_ID)
		{
			const std::filesystem::path byId = ResolveDiskPath(ref.id);
			if (!byId.empty()) return byId;
		}
		return ResolveDiskPath(ref.cachedPath);
	}

	std::filesystem::path AssetRegistry::ResolveDiskPath(const std::string& virtualOrLegacyPath) const
	{
		if (virtualOrLegacyPath.empty()) return {};

		std::error_code ec;
		const std::string rel = StripContentRootPrefix(virtualOrLegacyPath);
		if (!m_contentRootDiskPath.empty())
		{
			const std::filesystem::path candidate = rel.empty() ? m_contentRootDiskPath : (m_contentRootDiskPath / StringUtils::Utf8ToPath(rel));
			if (std::filesystem::exists(candidate, ec))
			{
				return candidate;
			}
		}

		const std::filesystem::path raw = StringUtils::Utf8ToPath(virtualOrLegacyPath);
		if (std::filesystem::exists(raw, ec))
		{
			return std::filesystem::weakly_canonical(raw, ec);
		}

		if (!m_contentRootDiskPath.empty())
		{
			return rel.empty() ? m_contentRootDiskPath : (m_contentRootDiskPath / StringUtils::Utf8ToPath(rel));
		}
		return raw;
	}

	std::wstring AssetRegistry::ResolveDiskPathW(const std::wstring& virtualOrLegacyPath) const
	{
		if (virtualOrLegacyPath.empty()) return L"";
		const std::filesystem::path resolved = ResolveDiskPath(StringUtils::ToString(virtualOrLegacyPath));
		return resolved.wstring();
	}

	std::string AssetRegistry::ResolvePath(const std::string& virtualOrLegacyPath)
	{
		if (virtualOrLegacyPath.empty()) return "";
		if (s_activeInstance != nullptr)
		{
			const std::filesystem::path resolved = s_activeInstance->ResolveDiskPath(virtualOrLegacyPath);
			if (!resolved.empty())
			{
				return StringUtils::PathToGenericUtf8(resolved);
			}
		}
		return NormalizeVirtualPath(virtualOrLegacyPath);
	}

	std::wstring AssetRegistry::ResolvePathW(const std::wstring& virtualOrLegacyPath)
	{
		if (virtualOrLegacyPath.empty()) return L"";
		if (s_activeInstance != nullptr)
		{
			const std::wstring resolved = s_activeInstance->ResolveDiskPathW(virtualOrLegacyPath);
			if (!resolved.empty())
			{
				return resolved;
			}
		}
		return virtualOrLegacyPath;
	}

	std::wstring AssetRegistry::ResolveShaderPathW(const std::wstring& csoFilename)
	{
		if (csoFilename.empty()) return L"";
		std::error_code ec;
		const std::wstring shaderVirtual = (csoFilename.find(L'/') == std::wstring::npos && csoFilename.find(L'\\') == std::wstring::npos)
			? (L"Resources/Shaders/" + csoFilename)
			: csoFilename;
		const std::wstring viaRegistry = ResolvePathW(shaderVirtual);
		if (!viaRegistry.empty() && std::filesystem::exists(viaRegistry, ec))
		{
			return viaRegistry;
		}
		if (std::filesystem::exists(csoFilename, ec))
		{
			return csoFilename;
		}
		return !viaRegistry.empty() ? viaRegistry : shaderVirtual;
	}

	std::string AssetRegistry::ResolveWritePath(const std::string& virtualPath)
	{
		if (virtualPath.empty()) return "";
		if (s_activeInstance != nullptr && !s_activeInstance->m_contentRootDiskPath.empty())
		{
			const std::string rel = StripContentRootPrefix(virtualPath);
			const std::filesystem::path dest = rel.empty()
				? s_activeInstance->m_contentRootDiskPath
				: (s_activeInstance->m_contentRootDiskPath / StringUtils::Utf8ToPath(rel));
			return StringUtils::PathToGenericUtf8(dest);
		}
		return NormalizeVirtualPath(virtualPath);
	}

	const AssetMetadata* AssetRegistry::FindByID(AssetID id) const
	{
		auto it = m_byID.find(id);
		return (it != m_byID.end()) ? &it->second : nullptr;
	}

	const AssetMetadata* AssetRegistry::FindByPath(const std::string& virtualOrLegacyPath) const
	{
		if (virtualOrLegacyPath.empty()) return nullptr;
		auto it = m_byLowerVirtualPath.find(CanonicalLookupKey(virtualOrLegacyPath));
		if (it == m_byLowerVirtualPath.end()) return nullptr;
		return FindByID(it->second);
	}

	AssetID AssetRegistry::GetOrRegisterPath(const std::string& virtualOrLegacyPath)
	{
		if (const AssetMetadata* existing = FindByPath(virtualOrLegacyPath))
		{
			return existing->id;
		}
		std::error_code ec;
		const std::filesystem::path diskPath = ResolveDiskPath(virtualOrLegacyPath);
		if (std::filesystem::exists(diskPath, ec) && std::filesystem::is_regular_file(diskPath, ec))
		{
			const AssetID newID = GenerateUniqueAssetID();
			IndexFileEntry(diskPath, newID);
			SaveRegistryIndex();
			return newID;
		}
		return INVALID_ASSET_ID;
	}

	std::vector<std::string> AssetRegistry::GetSubfolders(const std::string& virtualFolder) const
	{
		std::vector<std::string> folders;
		std::error_code ec;
		const std::filesystem::path dir = ResolveDiskPath(virtualFolder);
		if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return folders;

		for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
		{
			if (entry.is_directory(ec))
			{
				folders.push_back(MakeVirtualPath(entry.path()));
			}
		}
		std::sort(folders.begin(), folders.end(), [](const std::string& a, const std::string& b)
		{
			return ToLowerAscii(a) < ToLowerAscii(b);
		});
		return folders;
	}

	std::vector<const AssetMetadata*> AssetRegistry::GetAssetsInFolder(const std::string& virtualFolder, bool recursive) const
	{
		std::vector<const AssetMetadata*> results;
		const std::string folderKey = CanonicalLookupKey(virtualFolder);
		const std::string prefix = folderKey + "/";

		for (const auto& [id, meta] : m_byID)
		{
			const std::string key = CanonicalLookupKey(meta.virtualPath);
			if (key.compare(0, prefix.size(), prefix) != 0) continue;
			if (!recursive)
			{
				const size_t nextSlash = key.find('/', prefix.size());
				if (nextSlash != std::string::npos) continue;
			}
			results.push_back(&meta);
		}
		std::sort(results.begin(), results.end(), [](const AssetMetadata* a, const AssetMetadata* b)
		{
			return ToLowerAscii(a->fileName) < ToLowerAscii(b->fileName);
		});
		return results;
	}

	std::vector<const AssetMetadata*> AssetRegistry::GetAssetsByType(AssetType type) const
	{
		std::vector<const AssetMetadata*> results;
		for (const auto& [id, meta] : m_byID)
		{
			if (type == AssetType::Unknown || meta.type == type)
			{
				results.push_back(&meta);
			}
		}
		std::sort(results.begin(), results.end(), [](const AssetMetadata* a, const AssetMetadata* b)
		{
			return ToLowerAscii(a->virtualPath) < ToLowerAscii(b->virtualPath);
		});
		return results;
	}

	std::vector<const AssetMetadata*> AssetRegistry::SearchAssets(const std::string& query, AssetType filterType) const
	{
		std::vector<const AssetMetadata*> results;
		const std::string qLower = ToLowerAscii(query);
		for (const auto& [id, meta] : m_byID)
		{
			if (filterType != AssetType::Unknown && meta.type != filterType) continue;
			if (!qLower.empty())
			{
				const std::string pathLower = ToLowerAscii(meta.virtualPath);
				if (pathLower.find(qLower) == std::string::npos) continue;
			}
			results.push_back(&meta);
		}
		std::sort(results.begin(), results.end(), [](const AssetMetadata* a, const AssetMetadata* b)
		{
			return ToLowerAscii(a->fileName) < ToLowerAscii(b->fileName);
		});
		return results;
	}

	bool AssetRegistry::CreateFolder(const std::string& virtualFolder)
	{
		if (virtualFolder.empty()) return false;
		std::error_code ec;
		const std::filesystem::path diskPath = ResolveDiskPath(virtualFolder);
		if (std::filesystem::exists(diskPath, ec)) return std::filesystem::is_directory(diskPath, ec);
		return std::filesystem::create_directories(diskPath, ec);
	}

	bool AssetRegistry::RenameAsset(AssetID id, const std::string& newFileName, std::string* outError)
	{
		auto it = m_byID.find(id);
		if (it == m_byID.end())
		{
			if (outError) *outError = "Asset not found.";
			return false;
		}
		if (newFileName.empty() || newFileName.find('/') != std::string::npos || newFileName.find('\\') != std::string::npos)
		{
			if (outError) *outError = "Invalid filename.";
			return false;
		}

		std::error_code ec;
		const std::filesystem::path oldDisk = ResolveDiskPath(it->second.virtualPath);
		std::string finalName = newFileName;
		if (StringUtils::Utf8ToPath(finalName).extension().empty() && !it->second.extension.empty())
		{
			finalName += it->second.extension;
		}
		const std::filesystem::path newDisk = oldDisk.parent_path() / StringUtils::Utf8ToPath(finalName);
		if (std::filesystem::exists(newDisk, ec))
		{
			if (outError) *outError = "An asset with that name already exists.";
			return false;
		}

		std::filesystem::rename(oldDisk, newDisk, ec);
		if (ec)
		{
			if (outError) *outError = ec.message();
			return false;
		}

		// Preserve the exact same AssetID so AssetRef references survive renames intact.
		m_byLowerVirtualPath.erase(CanonicalLookupKey(it->second.virtualPath));
		it->second.virtualPath = MakeVirtualPath(newDisk);
		it->second.fileName = StringUtils::PathToUtf8(newDisk.filename());
		it->second.extension = StringUtils::PathToUtf8(newDisk.extension());
		it->second.type = ClassifyAssetType(it->second.virtualPath, it->second.extension);
		m_byLowerVirtualPath[CanonicalLookupKey(it->second.virtualPath)] = id;
		SaveRegistryIndex();
		return true;
	}

	bool AssetRegistry::MoveAsset(AssetID id, const std::string& destVirtualFolder, std::string* outError)
	{
		auto it = m_byID.find(id);
		if (it == m_byID.end())
		{
			if (outError) *outError = "Asset not found.";
			return false;
		}

		std::error_code ec;
		const std::filesystem::path oldDisk = ResolveDiskPath(it->second.virtualPath);
		const std::filesystem::path destDir = ResolveDiskPath(destVirtualFolder);
		std::filesystem::create_directories(destDir, ec);
		const std::filesystem::path newDisk = destDir / oldDisk.filename();
		if (std::filesystem::weakly_canonical(oldDisk, ec) == std::filesystem::weakly_canonical(newDisk, ec))
		{
			return true;
		}
		if (std::filesystem::exists(newDisk, ec))
		{
			if (outError) *outError = "Destination already contains a file with that name.";
			return false;
		}

		std::filesystem::rename(oldDisk, newDisk, ec);
		if (ec)
		{
			if (outError) *outError = ec.message();
			return false;
		}

		m_byLowerVirtualPath.erase(CanonicalLookupKey(it->second.virtualPath));
		it->second.virtualPath = MakeVirtualPath(newDisk);
		it->second.type = ClassifyAssetType(it->second.virtualPath, it->second.extension);
		m_byLowerVirtualPath[CanonicalLookupKey(it->second.virtualPath)] = id;
		SaveRegistryIndex();
		return true;
	}

	bool AssetRegistry::DeleteAsset(AssetID id, std::string* outError)
	{
		auto it = m_byID.find(id);
		if (it == m_byID.end())
		{
			if (outError) *outError = "Asset not found.";
			return false;
		}

		std::error_code ec;
		const std::filesystem::path diskPath = ResolveDiskPath(it->second.virtualPath);
		if (std::filesystem::exists(diskPath, ec))
		{
			std::filesystem::remove(diskPath, ec);
			if (ec)
			{
				if (outError) *outError = ec.message();
				return false;
			}
		}

		m_byLowerVirtualPath.erase(CanonicalLookupKey(it->second.virtualPath));
		m_byID.erase(it);
		SaveRegistryIndex();
		return true;
	}

	AssetID AssetRegistry::ImportExternalFile(
		const std::filesystem::path& sourceFile,
		const std::string& destVirtualFolder,
		std::string* outError
	)
	{
		std::error_code ec;
		if (sourceFile.empty() || !std::filesystem::exists(sourceFile, ec) || !std::filesystem::is_regular_file(sourceFile, ec))
		{
			if (outError) *outError = "Source file does not exist.";
			return INVALID_ASSET_ID;
		}

		const std::filesystem::path destDir = ResolveDiskPath(destVirtualFolder.empty() ? "Resources" : destVirtualFolder);
		std::filesystem::create_directories(destDir, ec);
		const std::filesystem::path destFile = destDir / sourceFile.filename();

		if (std::filesystem::weakly_canonical(sourceFile, ec) != std::filesystem::weakly_canonical(destFile, ec))
		{
			std::filesystem::copy_file(sourceFile, destFile, std::filesystem::copy_options::overwrite_existing, ec);
			if (ec)
			{
				if (outError) *outError = ec.message();
				return INVALID_ASSET_ID;
			}
		}

		const std::string vpath = MakeVirtualPath(destFile);
		const AssetID id = GetOrRegisterPath(vpath);
		if (id != INVALID_ASSET_ID)
		{
			IndexFileEntry(destFile, id);
			SaveRegistryIndex();
		}
		return id;
	}
}
