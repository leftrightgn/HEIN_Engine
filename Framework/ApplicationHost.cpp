#include "pch.h"
#include "Framework/ApplicationHost.h"
#include "Framework/Game.h"
#include "Common/StringUtils.h"
#include "Scene/WorldScene.h"
#include <cstdio>
#include <filesystem>
#include <shellapi.h>
#include <vector>

#if HEIN_WITH_EDITOR
#include "ImGui/imgui_impl_win32.h"
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
#endif

// Global exit hook referenced by Game::Update when no SceneManager handles Escape.
void ExitGame() noexcept
{
	PostQuitMessage(0);
}

namespace HEIN
{
	struct ParsedCommandLine
	{
		bool hasEditorFlag = false;
		bool hasProjectOverride = false;
		std::wstring projectPath;
		bool hasSceneOverride = false;
		std::string sceneOverride;
	};

	// Tracks the non-fullscreen window style so ALT+ENTER restores the caller's chosen chrome.
	static DWORD s_baseWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

	static ParsedCommandLine ParseCommandLineArgs()
	{
		ParsedCommandLine parsed;
		int argc = 0;
		LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
		if (!argv)
		{
			return parsed;
		}
		for (int i = 1; i < argc; ++i)
		{
			if (!argv[i])
			{
				continue;
			}
			if (_wcsicmp(argv[i], L"--editor") == 0)
			{
				parsed.hasEditorFlag = true;
			}
			else if (_wcsicmp(argv[i], L"--project") == 0 && (i + 1) < argc && argv[i + 1])
			{
				parsed.hasProjectOverride = true;
				parsed.projectPath = argv[++i];
			}
			else if (_wcsicmp(argv[i], L"--scene") == 0 && (i + 1) < argc && argv[i + 1])
			{
				parsed.hasSceneOverride = true;
				parsed.sceneOverride = StringUtils::ToString(argv[++i]);
			}
		}
		LocalFree(argv);
		return parsed;
	}

	static void ResolveWorkingDirectory(const ApplicationDesc& desc, const ParsedCommandLine& cli)
	{
		namespace fs = std::filesystem;
		std::error_code ec;

		// Explicit --project override allows standalone tools to open any project folder directly.
		if (cli.hasProjectOverride && !cli.projectPath.empty())
		{
			const fs::path projPath(cli.projectPath);
			if (fs::exists(projPath / L"Resources", ec))
			{
				fs::current_path(projPath, ec);
				return;
			}
			if (!desc.resourceSubdir.empty() && fs::exists(projPath / desc.resourceSubdir / L"Resources", ec))
			{
				fs::current_path(projPath / desc.resourceSubdir, ec);
				return;
			}
			if (fs::exists(projPath, ec))
			{
				fs::current_path(projPath, ec);
				return;
			}
		}

		WCHAR exePathBuffer[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, exePathBuffer, MAX_PATH);
		const fs::path exeDir = fs::path(exePathBuffer).parent_path();
		const fs::path cwd = fs::current_path(ec);

		std::vector<fs::path> candidatePaths;
		candidatePaths.push_back(exeDir);
		if (!desc.resourceSubdir.empty())
		{
			candidatePaths.push_back(exeDir / L"../.." / desc.resourceSubdir);
			candidatePaths.push_back(exeDir / L"../../.." / desc.resourceSubdir);
			candidatePaths.push_back(exeDir / L".." / desc.resourceSubdir);
		}
		candidatePaths.push_back(cwd);
		if (!desc.resourceSubdir.empty())
		{
			candidatePaths.push_back(cwd / desc.resourceSubdir);
		}
		candidatePaths.push_back(exeDir / L"../.." / L"Sandbox");
		candidatePaths.push_back(exeDir / L"../../.." / L"Sandbox");
		candidatePaths.push_back(exeDir / L".." / L"Sandbox");

		for (const fs::path& candidate : candidatePaths)
		{
			if (!candidate.empty() && fs::exists(candidate / L"Resources", ec))
			{
				fs::current_path(candidate, ec);
				return;
			}
		}
	}

	static LRESULT CALLBACK ApplicationWndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
#if HEIN_WITH_EDITOR
		if (ImGui_ImplWin32_WndProcHandler(hWnd, message, wParam, lParam))
		{
			return true;
		}
#endif
		static bool s_inSizeMove = false;
		static bool s_inSuspend = false;
		static bool s_minimized = false;
		static bool s_fullscreen = false;

		auto* game = reinterpret_cast<Game*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
		switch (message)
		{
		case WM_CREATE:
			if (lParam)
			{
				auto* params = reinterpret_cast<LPCREATESTRUCTW>(lParam);
				SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(params->lpCreateParams));
			}
			break;

		case WM_PAINT:
			if (s_inSizeMove && game)
			{
				game->Tick();
			}
			else
			{
				PAINTSTRUCT ps;
				std::ignore = BeginPaint(hWnd, &ps);
				EndPaint(hWnd, &ps);
			}
			break;

		case WM_DISPLAYCHANGE:
			if (game)
			{
				game->OnDisplayChange();
			}
			break;

		case WM_MOVE:
			if (game)
			{
				game->OnWindowMoved();
			}
			break;

		case WM_SIZE:
			if (wParam == SIZE_MINIMIZED)
			{
				if (!s_minimized)
				{
					s_minimized = true;
					if (!s_inSuspend && game)
					{
						game->OnSuspending();
					}
					s_inSuspend = true;
				}
			}
			else if (s_minimized)
			{
				s_minimized = false;
				if (s_inSuspend && game)
				{
					game->OnResuming();
				}
				s_inSuspend = false;
			}
			else if (!s_inSizeMove && game)
			{
				game->OnWindowSizeChanged(LOWORD(lParam), HIWORD(lParam));
			}
			break;

		case WM_ENTERSIZEMOVE:
			s_inSizeMove = true;
			break;

		case WM_EXITSIZEMOVE:
			s_inSizeMove = false;
			if (game)
			{
				RECT rc = {};
				GetClientRect(hWnd, &rc);
				game->OnWindowSizeChanged(rc.right - rc.left, rc.bottom - rc.top);
			}
			break;

		case WM_GETMINMAXINFO:
			if (lParam)
			{
				auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
				info->ptMinTrackSize.x = 320;
				info->ptMinTrackSize.y = 200;
			}
			break;

		case WM_ACTIVATEAPP:
			DirectX::Keyboard::ProcessMessage(message, wParam, lParam);
			DirectX::Mouse::ProcessMessage(message, wParam, lParam);
			if (game)
			{
				if (wParam)
				{
					game->OnActivated();
				}
				else
				{
					game->OnDeactivated();
				}
			}
			break;

		case WM_POWERBROADCAST:
			switch (wParam)
			{
			case PBT_APMQUERYSUSPEND:
				if (!s_inSuspend && game)
				{
					game->OnSuspending();
				}
				s_inSuspend = true;
				return TRUE;

			case PBT_APMRESUMESUSPEND:
				if (!s_minimized)
				{
					if (s_inSuspend && game)
					{
						game->OnResuming();
					}
					s_inSuspend = false;
				}
				return TRUE;

			default:
				break;
			}
			break;

		case WM_DESTROY:
			PostQuitMessage(0);
			break;

		case WM_SYSKEYDOWN:
			if (wParam == VK_RETURN && (lParam & 0x60000000) == 0x20000000)
			{
				// Toggle borderless fullscreen on ALT+ENTER while remembering the initial window chrome.
				if (s_fullscreen)
				{
					SetWindowLongPtr(hWnd, GWL_STYLE, static_cast<LONG_PTR>(s_baseWindowStyle));
					SetWindowLongPtr(hWnd, GWL_EXSTYLE, 0);
					int width = 1280;
					int height = 720;
					if (game)
					{
						game->GetDefaultSize(width, height);
					}
					ShowWindow(hWnd, SW_SHOWNORMAL);
					RECT rc = {};
					AdjustWindowRect(&rc, s_baseWindowStyle, FALSE);
					SetWindowPos(
						hWnd,
						HWND_TOP,
						0,
						0,
						width + rc.right - rc.left,
						height + rc.bottom - rc.top,
						SWP_NOMOVE | SWP_NOZORDER | SWP_FRAMECHANGED);
				}
				else
				{
					SetWindowLongPtr(hWnd, GWL_STYLE, WS_POPUP);
					SetWindowLongPtr(hWnd, GWL_EXSTYLE, WS_EX_TOPMOST);
					SetWindowPos(hWnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
					ShowWindow(hWnd, SW_SHOWMAXIMIZED);
				}
				s_fullscreen = !s_fullscreen;
			}
			DirectX::Keyboard::ProcessMessage(message, wParam, lParam);
			break;

		case WM_MENUCHAR:
			return MAKELRESULT(0, MNC_CLOSE);

		case WM_ACTIVATE:
			DirectX::Keyboard::ProcessMessage(message, wParam, lParam);
			DirectX::Mouse::ProcessMessage(message, wParam, lParam);
			break;

		case WM_KEYDOWN:
		case WM_KEYUP:
		case WM_SYSKEYUP:
			DirectX::Keyboard::ProcessMessage(message, wParam, lParam);
			break;

		case WM_INPUT:
		case WM_MOUSEMOVE:
		case WM_LBUTTONDOWN:
		case WM_LBUTTONUP:
		case WM_RBUTTONDOWN:
		case WM_RBUTTONUP:
		case WM_MBUTTONDOWN:
		case WM_MBUTTONUP:
		case WM_MOUSEWHEEL:
		case WM_XBUTTONDOWN:
		case WM_XBUTTONUP:
		case WM_MOUSEHOVER:
			DirectX::Mouse::ProcessMessage(message, wParam, lParam);
			break;

		default:
			break;
		}
		return DefWindowProc(hWnd, message, wParam, lParam);
	}

	int RunApplication(
		HINSTANCE hInstance,
		LPWSTR lpCmdLine,
		int nCmdShow,
		const ApplicationDesc& desc)
	{
		UNREFERENCED_PARAMETER(lpCmdLine);
		if (!DirectX::XMVerifyCPUSupport())
		{
			return 1;
		}

		const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		if (FAILED(comHr))
		{
			return 1;
		}

		int exitCode = 0;
		{
			const ParsedCommandLine cli = ParseCommandLineArgs();
			ResolveWorkingDirectory(desc, cli);

#if HEIN_WITH_EDITOR
			const bool effectiveEditor = desc.isEditorApplication || cli.hasEditorFlag;
#else
			const bool effectiveEditor = false;
#endif
			const DWORD windowStyle = (desc.resizableWindow || effectiveEditor)
				? WS_OVERLAPPEDWINDOW
				: (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX);
			s_baseWindowStyle = windowStyle;

			std::unique_ptr<DirectX::Keyboard> keyboard = std::make_unique<DirectX::Keyboard>();
			std::unique_ptr<DirectX::Mouse> mouse = std::make_unique<DirectX::Mouse>();
			std::unique_ptr<Game> game = std::make_unique<Game>();

			try
			{
				HICON appIcon = LoadIconW(hInstance, L"IDI_ICON");
				if (!appIcon)
				{
					appIcon = LoadIconW(nullptr, IDI_APPLICATION);
				}

				WNDCLASSEXW wcex = {};
				wcex.cbSize = sizeof(WNDCLASSEXW);
				wcex.style = CS_HREDRAW | CS_VREDRAW;
				wcex.lpfnWndProc = ApplicationWndProc;
				wcex.hInstance = hInstance;
				wcex.hIcon = appIcon;
				wcex.hCursor = LoadCursorW(nullptr, IDC_ARROW);
				wcex.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
				wcex.lpszClassName = desc.windowClassName.c_str();
				wcex.hIconSm = appIcon;
				if (!RegisterClassExW(&wcex))
				{
					exitCode = 1;
				}
				else
				{
					int w = 1280;
					int h = 720;
					game->GetDefaultSize(w, h);
					RECT rc = { 0, 0, static_cast<LONG>(w), static_cast<LONG>(h) };
					AdjustWindowRect(&rc, windowStyle, FALSE);

					HWND hwnd = CreateWindowExW(
						0,
						desc.windowClassName.c_str(),
						desc.windowTitle.c_str(),
						windowStyle,
						CW_USEDEFAULT,
						CW_USEDEFAULT,
						rc.right - rc.left,
						rc.bottom - rc.top,
						nullptr,
						nullptr,
						hInstance,
						game.get());
					if (!hwnd)
					{
						exitCode = 1;
					}
					else
					{
						mouse->SetWindow(hwnd);
						const int showCmd = (desc.startMaximized && nCmdShow == SW_SHOWNORMAL) ? SW_SHOWMAXIMIZED : nCmdShow;
						ShowWindow(hwnd, showCmd);
						GetClientRect(hwnd, &rc);

						game->Initialize(hwnd, rc.right - rc.left, rc.bottom - rc.top);
						game->SetEditorApplication(effectiveEditor);
						if (desc.onRegisterGameSystems)
						{
							desc.onRegisterGameSystems(*game);
						}
						game->SetDefaultSceneFactory(WorldScene::CreateDefaultFactory());

						const ProjectConfig projCfg = WorldScene::LoadProjectConfig();
						std::string startupScene = projCfg.startupScene;
						if (effectiveEditor && !projCfg.editorStartupScene.empty())
						{
							startupScene = projCfg.editorStartupScene;
						}
						if (!desc.overrideStartupScene.empty())
						{
							startupScene = desc.overrideStartupScene;
						}
						if (cli.hasSceneOverride && !cli.sceneOverride.empty())
						{
							startupScene = cli.sceneOverride;
						}
						if (!startupScene.empty())
						{
							game->LoadScene(startupScene);
						}

						MSG msg = {};
						while (WM_QUIT != msg.message)
						{
							if (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
							{
								TranslateMessage(&msg);
								DispatchMessage(&msg);
							}
							else
							{
								game->Tick();
							}
						}
						exitCode = static_cast<int>(msg.wParam);
					}
				}
			}
			catch (const std::exception& e)
			{
				FILE* fp = nullptr;
				const char* logName = desc.crashLogFileName.empty() ? "crash_log.txt" : desc.crashLogFileName.c_str();
				fopen_s(&fp, logName, "w");
				if (fp)
				{
					fprintf(fp, "Crash: %s\n", e.what());
					fclose(fp);
				}
				exitCode = -1;
			}

			// Destroy game before DirectXTK input singletons and COM teardown.
			game.reset();
			mouse.reset();
			keyboard.reset();
		}

		CoUninitialize();
		return exitCode;
	}
}
