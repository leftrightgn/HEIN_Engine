//
// pch.h
// Header for standard system include files.
//

#pragma once

#ifndef HEIN_WITH_EDITOR
#define HEIN_WITH_EDITOR 1
#endif
#pragma warning(disable : 4244)

#include <winsdkver.h>
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0603
#endif
#include <sdkddkver.h>

// Use the C++ standard templated min/max
#define NOMINMAX

// DirectX apps don't need GDI
#define NODRAWTEXT
//#define NOGDI
//#define NOBITMAP

// Exclude modem configuration (<mcx.h>)
#define NOMCX

// Exclude Windows services (<winsvc.h>)
#define NOSERVICE

// WinHelp is deprecated
#define NOHELP

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <wrl/client.h>

#include <d3d11_1.h>
#include <dxgi1_6.h>

#include <DirectXMath.h>
#include <DirectXColors.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <tuple>

#ifdef _DEBUG
#include <dxgidebug.h>
#endif

namespace DX
{
    // Helper class for COM exceptions
    class com_exception : public std::exception
    {
    public:
        com_exception(HRESULT hr) noexcept : result(hr) {}

        const char* what() const noexcept override
        {
            static char s_str[64] = {};
            sprintf_s(s_str, "Failure with HRESULT of %08X", static_cast<unsigned int>(result));
            return s_str;
        }

    private:
        HRESULT result;
    };

    // Helper utility converts D3D API failures into exceptions.
    inline void ThrowIfFailed(HRESULT hr)
    {
        if (FAILED(hr))
        {
            throw com_exception(hr);
        }
    }
}

// DirectXTK
#include "Keyboard.h"
#include "Mouse.h"
#include "SimpleMath.h"
#include "CommonStates.h"
#include "Effects.h"
#include "DDSTextureLoader.h"
#include "SpriteBatch.h"
#include "SpriteFont.h"
#include "Model.h"
#include "PrimitiveBatch.h"
#include "VertexTypes.h"
#include "DirectXHelpers.h"
#include "GeometricPrimitive.h"

// DirectXTK_Utilities
#include "DirectXTK_Utilities/DebugDraw.h"

// Json
#include "Common/json.hpp"
#include "Common/StringUtils.h"

#pragma comment(lib, "d3dcompiler.lib")
