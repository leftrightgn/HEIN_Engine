#include "pch.h"
#include "Framework/ApplicationHost.h"

extern "C"
{
	__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
	__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ LPWSTR lpCmdLine, _In_ int nCmdShow)
{
	HEIN::ApplicationDesc desc;
	desc.windowTitle = L"HEIN Engine - Standalone Editor";
	desc.windowClassName = L"HEIN_Engine_StandaloneEditorWindowClass";
	desc.resourceSubdir = L"Sandbox";
	desc.crashLogFileName = "editor_crash_log.txt";
	desc.isEditorApplication = true;
	desc.startMaximized = true;
	desc.resizableWindow = true;
	return HEIN::RunApplication(hInstance, lpCmdLine, nCmdShow, desc);
}
