#include "pch.h"
#include "EditorUtils.h"
#include "Assets/AssetRegistry.h"
#include "Common/StringUtils.h"
#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <filesystem>
#include <vector>

namespace HEIN
{
	std::wstring EditorUtils::SelectFolder(HWND owner)
	{
		std::wstring folderPath;
		IFileOpenDialog* pFileOpen = nullptr;
		HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL, IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen));

		if (SUCCEEDED(hr))
		{
			DWORD dwOptions;
			if (SUCCEEDED(pFileOpen->GetOptions(&dwOptions))) pFileOpen->SetOptions(dwOptions | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);

			if (SUCCEEDED(pFileOpen->Show(owner))) // <--- Uses the passed HWND
			{
				IShellItem* pItem;
				if (SUCCEEDED(pFileOpen->GetResult(&pItem)))
				{
					PWSTR pszFilePath;
					if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath)))
					{
						folderPath = pszFilePath;
						CoTaskMemFree(pszFilePath);
					}
					pItem->Release();
				}
			}
			pFileOpen->Release();
		}
		return folderPath;
	}

	std::wstring EditorUtils::OpenFileDialog(const wchar_t* filter, HWND owner)
	{
		WCHAR szFile[260] = { 0 };
		OPENFILENAMEW ofn = { 0 };
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = owner; // <--- Uses the passed HWND
		ofn.lpstrFile = szFile;
		ofn.nMaxFile = sizeof(szFile) / sizeof(WCHAR);
		ofn.lpstrFilter = filter;
		ofn.nFilterIndex = 1;
		ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

		if (GetOpenFileNameW(&ofn) == TRUE) return std::wstring(szFile);

		return L"";
	}

	std::wstring EditorUtils::MakeRelativePath(const std::wstring& absolutePath)
	{
		if (absolutePath.empty()) return L"";

		std::wstring result = absolutePath;
		size_t pos = result.find(L"Resources");
		if (pos == std::wstring::npos) pos = result.find(L"resources");

		if (pos != std::wstring::npos)
		{
			result = result.substr(pos);
		}
		else
		{
			try
			{
				std::filesystem::path fullPath(absolutePath);
				std::filesystem::path currentDir = std::filesystem::current_path();
				result = std::filesystem::relative(fullPath, currentDir).wstring();
			}
			catch (...) { result = absolutePath; }
		}

		for (wchar_t& c : result) if (c == L'\\') c = L'/';
		return result;
	}

	bool EditorUtils::DoesFontFileExistOnDisk(const std::wstring& path)
	{
		if (path.empty()) return false;

		std::error_code ec;
		const std::wstring resolved = AssetRegistry::ResolvePathW(path);
		if (!resolved.empty() && std::filesystem::exists(resolved, ec) && std::filesystem::is_regular_file(resolved, ec))
		{
			return true;
		}
		const std::wstring filename = std::filesystem::path(path).filename().wstring();
		const std::wstring byFontDir = AssetRegistry::ResolvePathW(L"Resources/Font/" + filename);
		if (!byFontDir.empty() && std::filesystem::exists(byFontDir, ec) && std::filesystem::is_regular_file(byFontDir, ec))
		{
			return true;
		}
		return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
	}

	std::wstring EditorUtils::ImportFontFileToResources(const std::wstring& sourceFilePath)
	{
		if (sourceFilePath.empty()) return L"";

		try
		{
			std::filesystem::path src(sourceFilePath);
			if (!std::filesystem::exists(src) || !std::filesystem::is_regular_file(src))
			{
				return L"";
			}

			if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
			{
				const AssetID id = registry->ImportExternalFile(src, "Resources/Font");
				if (const AssetMetadata* meta = registry->FindByID(id))
				{
					return StringUtils::ToWString(meta->virtualPath);
				}
			}

			const std::wstring filename = src.filename().wstring();
			const std::wstring relResult = std::wstring(L"Resources/Font/") + filename;
			const std::filesystem::path dest = StringUtils::Utf8ToPath(AssetRegistry::ResolveWritePath("Resources/Font/" + StringUtils::PathToUtf8(src.filename())));
			std::error_code ec;
			std::filesystem::create_directories(dest.parent_path(), ec);
			if (std::filesystem::absolute(src, ec) != std::filesystem::absolute(dest, ec))
			{
				std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing, ec);
			}
			return relResult;
		}
		catch (...)
		{
			return MakeRelativePath(sourceFilePath);
		}
	}
}
