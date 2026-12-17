#pragma once
#include <functional>
#include <string>
#include <Windows.h>

class Game;

namespace HEIN
{
	struct ApplicationDesc
	{
		std::wstring windowTitle = L"HEIN Engine";
		std::wstring windowClassName = L"HEIN_Engine_WindowClass";
		std::wstring resourceSubdir = L"";
		std::string crashLogFileName = "crash_log.txt";
		std::string overrideStartupScene = "";
		bool isEditorApplication = false;
		bool startMaximized = false;
		bool resizableWindow = false;
		std::function<void(Game&)> onRegisterGameSystems = nullptr;
	};

	// Runs the complete Win32, DirectX 11, and HEIN_Engine lifecycle until WM_QUIT.
	int RunApplication(
		HINSTANCE hInstance,
		LPWSTR lpCmdLine,
		int nCmdShow,
		const ApplicationDesc& desc);
}
