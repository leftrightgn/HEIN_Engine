#pragma once

#include <string>
#include <string_view>
#include <Windows.h>

namespace HEIN
{
    namespace StringUtils
    {
        // Convert UTF-8 narrow string to UTF-16 wide string
        inline std::wstring ToWString(std::string_view str)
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

        // Convert UTF-16 wide string to UTF-8 narrow string
        inline std::string ToString(std::wstring_view wstr)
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
    }
}
