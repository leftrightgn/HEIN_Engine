#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <Windows.h>

namespace HEIN
{
	// Central UTF-8 <-> UTF-16 conversion utility kept inside flat single-level namespace HEIN.
	struct StringUtils
	{
		// Convert UTF-8 narrow string to UTF-16 wide string.
		static inline std::wstring ToWString(std::string_view str)
		{
			if (str.empty())
			{
				return std::wstring();
			}
			const int wideLen = ::MultiByteToWideChar(
				CP_UTF8,
				0,
				str.data(),
				static_cast<int>(str.size()),
				nullptr,
				0
			);
			if (wideLen <= 0)
			{
				return std::wstring();
			}
			std::wstring result(static_cast<size_t>(wideLen), L'\0');
			::MultiByteToWideChar(
				CP_UTF8,
				0,
				str.data(),
				static_cast<int>(str.size()),
				result.data(),
				wideLen
			);
			return result;
		}

		// Convert UTF-16 wide string to UTF-8 narrow string.
		static inline std::string ToString(std::wstring_view wstr)
		{
			if (wstr.empty())
			{
				return std::string();
			}
			const int utf8Len = ::WideCharToMultiByte(
				CP_UTF8,
				0,
				wstr.data(),
				static_cast<int>(wstr.size()),
				nullptr,
				0,
				nullptr,
				nullptr
			);
			if (utf8Len <= 0)
			{
				return std::string();
			}
			std::string result(static_cast<size_t>(utf8Len), '\0');
			::WideCharToMultiByte(
				CP_UTF8,
				0,
				wstr.data(),
				static_cast<int>(wstr.size()),
				result.data(),
				utf8Len,
				nullptr,
				nullptr
			);
			return result;
		}

		// Convert a filesystem path directly from UTF-16 native storage to UTF-8.
		// Avoids std::filesystem::path::string(), which uses Windows CP_ACP and throws
		// ERROR_NO_UNICODE_TRANSLATION when any directory or filename contains characters
		// outside the host system ANSI code page.
		static inline std::string PathToUtf8(const std::filesystem::path& path)
		{
			return ToString(path.wstring());
		}

		// Convert a filesystem path to a forward-slash UTF-8 string without touching CP_ACP.
		static inline std::string PathToGenericUtf8(const std::filesystem::path& path)
		{
			return ToString(path.generic_wstring());
		}

		// Construct a UTF-16 Windows filesystem path explicitly from a UTF-8 narrow string
		// so narrow path inputs never depend on the host system ANSI code page.
		static inline std::filesystem::path Utf8ToPath(std::string_view utf8Path)
		{
			return std::filesystem::path(ToWString(utf8Path));
		}
	};
}
