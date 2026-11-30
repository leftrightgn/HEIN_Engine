//
// Game.cpp
//

#include "pch.h"
#include "Game.h"
#include "Factory/ComponentFactory.h"
#include "Message/Messenger.h"
#include "Components/UIButtonComponent.h"
#include "Components/GaugeComponent.h"
#include "Components/ParticleComponent.h"
#include "Camera/CameraController.h"
#include "System/AudioSystem.h"
#include "System/SceneRenderer.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#include "ImGui/imgui_impl_dx11.h"
#include "ImGui/imgui_impl_win32.h"
#include "ImGui/imnodes.h"
#endif

extern void ExitGame() noexcept;

using namespace DirectX;

using Microsoft::WRL::ComPtr;

namespace
{
    std::vector<std::function<void()>>& GetDeviceCleanupRegistry()
    {
        static std::vector<std::function<void()>> s_callbacks;
        return s_callbacks;
    }
}

void Game::RegisterDeviceCleanupCallback(std::function<void()> callback)
{
    if (callback)
    {
        GetDeviceCleanupRegistry().push_back(std::move(callback));
    }
}

void Game::FlushDeviceCleanupCallbacks()
{
    for (auto& cb : GetDeviceCleanupRegistry())
    {
        if (cb)
        {
            cb();
        }
    }
}

Game::Game() noexcept(false)
    : m_keyboardTracker{}
    , m_mouseButtonTracker{}
    , m_states{}
    , m_gameContext{}
    , m_sceneManager{}
{
    m_deviceResources = std::make_unique<DX::DeviceResources>(
        DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_FORMAT_D32_FLOAT,
        2,
        D3D_FEATURE_LEVEL_10_0,
        DX::DeviceResources::c_FlipPresent | DX::DeviceResources::c_AllowTearing
    );
    // TODO: Provide parameters for swapchain format, depth/stencil format, and backbuffer count.
    //   Add DX::DeviceResources::c_AllowTearing to opt-in to variable rate displays.
    //   Add DX::DeviceResources::c_EnableHDR for HDR10 display.
    m_deviceResources->RegisterDeviceNotify(this);
}

Game::~Game()
{
    if (m_gameContext)
    {
        m_sceneManager.ClearAllScenes(&*m_gameContext);
    }
    else
    {
        m_sceneManager.ClearAllScenes(nullptr);
    }

    m_debugCollisionRenderer.ReleaseGPUResources();
    m_sharedSpriteBatch.reset();
    HEIN::UIButtonComponent::ReleaseStaticGPUResources();
    HEIN::GaugeComponent::ReleaseStaticGPUResources();
    HEIN::ParticleComponent::ReleaseStaticGPUResources();
    FlushDeviceCleanupCallbacks();
    HEIN::Messenger::DestroyInstance();
    HEIN::AudioSystem::DestroyInstance();
    m_assetRegistry.Shutdown();
    m_memoryProfiler.Shutdown();
#if HEIN_WITH_EDITOR
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImNodes::DestroyContext();
    ImGui::DestroyContext();
#endif
}

// Initialize the Direct3D resources required to run.
void Game::Initialize(HWND window, int width, int height)
{
    m_deviceResources->SetWindow(window, width, height);

    m_deviceResources->CreateDeviceResources();
    CreateDeviceDependentResources();

    m_deviceResources->CreateWindowSizeDependentResources();
    CreateWindowSizeDependentResources();

    // Step timer configuration: default mode uses variable timestep.
    // Example: for 60 FPS fixed timestep update logic, call:
    /*
    m_timer.SetFixedTimeStep(true);
    m_timer.SetTargetElapsedSeconds(1.0 / 60);
    */

   

    // ゲームコンテキストの設定
    m_gameContext.emplace(
        m_timer,                 // <- StepTimer
        *m_deviceResources,      // <- DeviceResources
        m_keyboardTracker,       // <- KeyboardTracker
        m_mouseButtonTracker,    // <- MouseButtonTracker
        *m_states               // <- CommonStates
    );

    HEIN::Messenger::ResetTermination();
    m_assetRegistry.Initialize();
    m_gameContext->assetRegistry = &m_assetRegistry;
    m_gameContext->spriteBatch = m_sharedSpriteBatch.get();
    m_gameContext->inputManager = &m_inputManager;
    m_gameContext->debugRenderer = &m_debugRenderer;
    m_gameContext->debugCollisionRenderer = &m_debugCollisionRenderer;
    m_gameContext->eventManager = &m_eventManager;
    m_gameContext->messenger = HEIN::Messenger::GetInstance();
    m_gameContext->sceneManager = &m_sceneManager;
    m_gameContext->memoryProfiler = &m_memoryProfiler;

    HEIN::AudioSystem::GetInstance()->Initialize();

#if HEIN_WITH_EDITOR
    // --- SETUP IMGUI ---
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImNodes::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImGui::StyleColorsDark();

    ImGui_ImplWin32_Init(window);

    // Explicitly grab the pointers to pass to the backend
    ID3D11Device* device = m_deviceResources->GetD3DDevice();
    ID3D11DeviceContext* context = m_deviceResources->GetD3DDeviceContext();
    ImGui_ImplDX11_Init(device, context);
#endif
}

#pragma region Frame Update
// Executes the basic game loop.
void Game::Tick()
{
    LARGE_INTEGER freq = {};
    LARGE_INTEGER tUpdStart = {}, tUpdEnd = {};
    QueryPerformanceFrequency(&freq);
    const double toMs = (freq.QuadPart > 0) ? (1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;

    QueryPerformanceCounter(&tUpdStart);
    m_timer.Tick([&]()
    {
        Update(m_timer);
    });
    QueryPerformanceCounter(&tUpdEnd);
    if (m_gameContext)
    {
        GameContext::FrameTimingStats::SmoothSample(m_gameContext->frameTimings.updateMs, static_cast<double>(tUpdEnd.QuadPart - tUpdStart.QuadPart) * toMs);
    }

    Render();
}

// Updates the world.
void Game::Update(DX::StepTimer const& timer)
{
#if HEIN_WITH_EDITOR
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
#endif


    float elapsedTime = float(timer.GetElapsedSeconds());

    // Update real-time process memory diagnostics and disk profiling
    m_memoryProfiler.Update(elapsedTime);

    // キーボードトラッカーの更新
    auto keyboard = Keyboard::Get().GetState();
    m_keyboardTracker.Update(keyboard);
    if (m_gameContext && m_keyboardTracker.pressed.F2)
    {
        m_gameContext->showPerfWindow = !m_gameContext->showPerfWindow;
    }
 
    // マウスボタントラッカーの更新
    auto mouse = Mouse::Get().GetState();
    m_mouseButtonTracker.Update(mouse);

    m_gameContext->mouseState = mouse ;
    m_gameContext->keyboardState = keyboard;
    m_gameContext->gameViewport = m_deviceResources->GetScreenViewport();
    HEIN::UIButtonComponent::SetActiveUIViewport(m_gameContext->gameViewport);
    if (HEIN::Messenger* messenger = HEIN::Messenger::GetInstance())
    {
        messenger->Update(elapsedTime);
    }
    m_inputManager.Update(*m_gameContext);
    // Escape lifecycle is handled contextually by active Scene and UI systems
    if (!m_gameContext->isEditorApplication && keyboard.Escape && m_gameContext->sceneManager == nullptr)
    {
        ExitGame();
    }

    // シーンの更新
    m_sceneManager.Update(*m_gameContext);

    DirectX::SimpleMath::Vector3 listenerPos = DirectX::SimpleMath::Vector3::Zero;
    if (m_gameContext && m_gameContext->mainCamera)
    {
        listenerPos = m_gameContext->mainCamera->GetPosition();
    }
    if (auto* audio = HEIN::AudioSystem::GetInstance())
    {
        audio->Update(elapsedTime, listenerPos);
    }
}
#pragma endregion

#pragma region Frame Render
// Draws the scene.
void Game::Render()
{
    // Don't try to render anything before the first Update.
    if (m_timer.GetFrameCount() == 0)
    {
        return;
    }

    Clear();

    m_deviceResources->PIXBeginEvent(L"Render");
    auto context = m_deviceResources->GetD3DDeviceContext();

    // Scene drawing pass
    context;

    LARGE_INTEGER freq = {};
    LARGE_INTEGER tRndStart = {}, tRndEnd = {}, tUiEnd = {}, tPresEnd = {};
    QueryPerformanceFrequency(&freq);
    const double toMs = (freq.QuadPart > 0) ? (1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;

    // シーンの描画
    HEIN::SceneRenderer::BeginGpuFrameProfile(*m_gameContext, context);
    QueryPerformanceCounter(&tRndStart);
    m_sceneManager.Render(*m_gameContext);
    QueryPerformanceCounter(&tRndEnd);

#if HEIN_WITH_EDITOR
    if (m_gameContext && m_gameContext->isEditorApplication && m_gameContext->showFPS)
    {
        ImGuiIO& fpsIo = ImGui::GetIO();
        const float fps = (fpsIo.Framerate > 0.0f) ? fpsIo.Framerate : static_cast<float>(m_timer.GetFramesPerSecond());
        const float frameMs = (fps > 0.001f) ? (1000.0f / fps) : static_cast<float>(m_timer.GetElapsedSeconds() * 1000.0);

        if (!m_gameContext->isEditorMode)
        {
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            ImGuiViewport* mainVp = ImGui::GetMainViewport();
            if (fg && mainVp)
            {
                const auto& ft = m_gameContext->frameTimings;
                char fpsBuf[256];
                char profBuf[320];
#if defined(_DEBUG)
                const char* cfgTag = " [DEBUG]";
#else
                const char* cfgTag = " [RELEASE]";
#endif
                snprintf(fpsBuf, sizeof(fpsBuf), "FPS: %.1f (%.2f ms)%s%s [%s | %s]",
                    fps, frameMs,
                    m_gameContext->uncappedFPS ? " [UNCAPPED]" : " [VSYNC]",
                    cfgTag,
                    m_deviceResources->GetAdapterName(),
                    m_deviceResources->IsTearingAllowed() ? "Tear:ON" : "Tear:OFF");
                snprintf(profBuf, sizeof(profBuf), "CPU Upd:%.2f Rnd:%.2f UI:%.2f Pres:%.2f | GPU Tot:%.2f (Sh:%.2f Z:%.2f 3D:%.2f PP:%.2f 2D:%.2f)",
                    ft.updateMs, ft.sceneRenderMs, ft.imguiMs, ft.presentMs,
                    ft.gpuTotalMs, ft.gpuShadowMs, ft.gpuDepthMs, ft.gpu3DMs, ft.gpuPostMs, ft.gpu2DMs);
                ImVec2 textSize = ImGui::CalcTextSize(fpsBuf);
                ImVec2 profSize = ImGui::CalcTextSize(profBuf);
                const float boxW = (textSize.x > profSize.x) ? textSize.x : profSize.x;
                const float boxH = textSize.y + profSize.y + 4.0f;
                ImVec2 badgePos(mainVp->Pos.x + 14.0f, mainVp->Pos.y + 14.0f);
                fg->AddRectFilled(
                    ImVec2(badgePos.x - 6.0f, badgePos.y - 4.0f),
                    ImVec2(badgePos.x + boxW + 6.0f, badgePos.y + boxH + 4.0f),
                    IM_COL32(15, 17, 22, 210),
                    4.0f
                );
                ImU32 fpsColor = (fps >= 58.0f) ? IM_COL32(80, 235, 110, 255) : ((fps >= 30.0f) ? IM_COL32(255, 205, 70, 255) : IM_COL32(255, 85, 85, 255));
                fg->AddText(badgePos, fpsColor, fpsBuf);
                fg->AddText(ImVec2(badgePos.x, badgePos.y + textSize.y + 2.0f), IM_COL32(200, 215, 235, 240), profBuf);
            }
        }
    }

    // Toggleable high-visibility Performance Profiler window (F2 in fullscreen gameplay or Editor mode).
    if (m_gameContext && m_gameContext->showPerfWindow)
    {
        static float s_fpsHistory[120] = {};
        static int s_fpsHistoryIdx = 0;
        ImGuiIO& perfIo = ImGui::GetIO();
        const float fps = (perfIo.Framerate > 0.0f) ? perfIo.Framerate : static_cast<float>(m_timer.GetFramesPerSecond());
        const float frameMs = (fps > 0.001f) ? (1000.0f / fps) : static_cast<float>(m_timer.GetElapsedSeconds() * 1000.0);
        s_fpsHistory[s_fpsHistoryIdx] = fps;
        s_fpsHistoryIdx = (s_fpsHistoryIdx + 1) % 120;

        ImGuiWindowFlags perfFlags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
        if (!m_gameContext->isEditorMode)
        {
            // Keep gameplay input pass-through so the overlay never steals mouse or camera focus during F3 play.
            perfFlags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
            if (ImGuiViewport* mainVp = ImGui::GetMainViewport())
            {
                ImGui::SetNextWindowPos(ImVec2(mainVp->Pos.x + mainVp->Size.x - 420.0f, mainVp->Pos.y + 18.0f), ImGuiCond_Always);
            }
        }
        else
        {
            ImGui::SetNextWindowPos(ImVec2(40.0f, 120.0f), ImGuiCond_FirstUseEver);
        }

        ImGui::SetNextWindowBgAlpha(0.86f);
        bool openFlag = m_gameContext->showPerfWindow;
        if (ImGui::Begin("Performance Profiler [F2]", m_gameContext->isEditorMode ? &openFlag : nullptr, perfFlags))
        {
            ImGui::SetWindowFontScale(1.22f);
            const auto& ft = m_gameContext->frameTimings;
            const ImVec4 fpsCol = (fps >= 58.0f) ? ImVec4(0.30f, 0.95f, 0.45f, 1.0f)
                : ((fps >= 30.0f) ? ImVec4(1.0f, 0.82f, 0.25f, 1.0f) : ImVec4(1.0f, 0.35f, 0.35f, 1.0f));
            ImGui::TextColored(fpsCol, "%.1f FPS  (%.2f ms)  %s", fps, frameMs, m_gameContext->uncappedFPS ? "[UNCAPPED]" : "[VSYNC]");
            ImGui::TextColored(ImVec4(0.72f, 0.84f, 0.98f, 1.0f), "%s | %s",
                m_deviceResources->GetAdapterName(),
                m_deviceResources->IsTearingAllowed() ? "Tear:ON" : "Tear:OFF");

            float maxFps = 120.0f;
            for (float v : s_fpsHistory)
            {
                if (v > maxFps) maxFps = v;
            }
            ImGui::PlotLines("##FpsPlot", s_fpsHistory, 120, s_fpsHistoryIdx, nullptr, 0.0f, maxFps * 1.15f, ImVec2(370.0f, 54.0f));
            ImGui::Separator();

            const float refMs = (frameMs > 1.0f) ? frameMs : 16.67f;
            auto drawMetricBar = [refMs](const char* name, float ms, const ImVec4& col)
            {
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col);
                char overlay[64];
                snprintf(overlay, sizeof(overlay), "%s: %.2f ms", name, ms);
                ImGui::ProgressBar(std::clamp(ms / refMs, 0.0f, 1.0f), ImVec2(370.0f, 18.0f), overlay);
                ImGui::PopStyleColor();
            };

            drawMetricBar("CPU Update ", ft.updateMs, ImVec4(0.28f, 0.68f, 0.95f, 1.0f));
            drawMetricBar("CPU Submit ", ft.sceneRenderMs + ft.imguiMs, ImVec4(0.36f, 0.80f, 0.72f, 1.0f));
            drawMetricBar("PresentWait", ft.presentMs, ImVec4(0.92f, 0.62f, 0.22f, 1.0f));
            ImGui::Separator();
            drawMetricBar("GPU Total  ", ft.gpuTotalMs, ImVec4(0.95f, 0.38f, 0.35f, 1.0f));
            ImGui::Text("  Shadow: %.2f  Z-Pre: %.2f  3D: %.2f", ft.gpuShadowMs, ft.gpuDepthMs, ft.gpu3DMs);
            ImGui::Text("  Post:   %.2f  2D/UI: %.2f", ft.gpuPostMs, ft.gpu2DMs);
            ImGui::TextDisabled("  Sim -> Act:%.2f PM:%.2f IK:%.2f Col:%.2f", ft.simActorMs, ft.simPhysMoveMs, ft.simLateIKMs, ft.simPhysColMs);
            ImGui::SetWindowFontScale(1.0f);
        }
        ImGui::End();
        if (m_gameContext->isEditorMode)
        {
            m_gameContext->showPerfWindow = openFlag;
        }
    }
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    // Update and Render additional Platform Windows (when dragged outside the main editor window)
    ImGuiIO& io = ImGui::GetIO();
    if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
    {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
#endif
    HEIN::SceneRenderer::EndGpuFrameProfile(*m_gameContext, context);
    QueryPerformanceCounter(&tUiEnd);

    m_deviceResources->PIXEndEvent();

    // Show the new frame.
    m_deviceResources->Present();
    QueryPerformanceCounter(&tPresEnd);

    if (m_gameContext)
    {
        GameContext::FrameTimingStats::SmoothSample(m_gameContext->frameTimings.sceneRenderMs, static_cast<double>(tRndEnd.QuadPart - tRndStart.QuadPart) * toMs);
        GameContext::FrameTimingStats::SmoothSample(m_gameContext->frameTimings.imguiMs, static_cast<double>(tUiEnd.QuadPart - tRndEnd.QuadPart) * toMs);
        GameContext::FrameTimingStats::SmoothSample(m_gameContext->frameTimings.presentMs, static_cast<double>(tPresEnd.QuadPart - tUiEnd.QuadPart) * toMs);
    }
}

// Helper method to clear the back buffers.
void Game::Clear()
{
    m_deviceResources->PIXBeginEvent(L"Clear");

    // Clear the views.
    auto context = m_deviceResources->GetD3DDeviceContext();
    auto renderTarget = m_deviceResources->GetRenderTargetView();
    auto depthStencil = m_deviceResources->GetDepthStencilView();

    context->ClearRenderTargetView(renderTarget, Colors::CornflowerBlue);
    context->ClearDepthStencilView(depthStencil, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    context->OMSetRenderTargets(1, &renderTarget, depthStencil);

    // Set the viewport.
    const auto viewport = m_deviceResources->GetScreenViewport();
    context->RSSetViewports(1, &viewport);

    m_deviceResources->PIXEndEvent();
}
#pragma endregion

#pragma region Message Handlers
// Message handlers
void Game::OnActivated()
{
    // TODO: Game is becoming active window.
}

void Game::OnDeactivated()
{
    // TODO: Game is becoming background window.
}

void Game::OnSuspending()
{
    // TODO: Game is being power-suspended (or minimized).
    if (auto* audio = HEIN::AudioSystem::GetInstance())
    {
        audio->Suspend();
    }
}

void Game::OnResuming()
{
    m_timer.ResetElapsedTime();

    // TODO: Game is being power-resumed (or returning from minimize).
    if (auto* audio = HEIN::AudioSystem::GetInstance())
    {
        audio->Resume();
    }
}

void Game::OnWindowMoved()
{
    const auto r = m_deviceResources->GetOutputSize();
    m_deviceResources->WindowSizeChanged(r.right, r.bottom);
}

void Game::OnDisplayChange()
{
    m_deviceResources->UpdateColorSpace();
}

void Game::OnWindowSizeChanged(int width, int height)
{
    if (!m_deviceResources->WindowSizeChanged(width, height))
        return;

    CreateWindowSizeDependentResources();

    // TODO: Game window is being resized.
}

// Properties
void Game::GetDefaultSize(int& width, int& height) const noexcept
{
    // TODO: Change to desired default window size (note minimum size is 320x200).
    width = 1280;
    height = 720;
}
#pragma endregion

#pragma region Direct3D Resources
// These are the resources that depend on the device.
void Game::CreateDeviceDependentResources()
{
    auto device = m_deviceResources->GetD3DDevice();
    auto context = m_deviceResources->GetD3DDeviceContext();

    // TODO: Initialize device dependent objects here (independent of window size).
  
    // コモンステートの作成
    m_states = std::make_unique<CommonStates>(device);
    m_sharedSpriteBatch = std::make_unique<DirectX::SpriteBatch>(context);
    if (m_gameContext)
    {
        m_gameContext->spriteBatch = m_sharedSpriteBatch.get();
    }

    m_debugRenderer.Initialize(device, context);
    m_debugCollisionRenderer.Initialize(device, context);

}

// Allocate all memory resources that change on a window SizeChanged event.
void Game::CreateWindowSizeDependentResources()
{
    // TODO: Initialize windows-size dependent objects here.
    if (!m_gameContext)
    {
        return;
    }
}

void Game::OnDeviceLost()
{
    if (m_gameContext)
    {
        m_gameContext->spriteBatch = nullptr;
    }
    m_sharedSpriteBatch.reset();
    m_debugCollisionRenderer.ReleaseGPUResources();
    HEIN::UIButtonComponent::ReleaseStaticGPUResources();
    HEIN::GaugeComponent::ReleaseStaticGPUResources();
    HEIN::ParticleComponent::ReleaseStaticGPUResources();
    FlushDeviceCleanupCallbacks();
}

void Game::OnDeviceRestored()
{
    CreateDeviceDependentResources();

    CreateWindowSizeDependentResources();

}

void Game::SetEditorApplication(bool isEditor) noexcept
{
    if (m_gameContext)
    {
        m_gameContext->isEditorApplication = isEditor;
        m_gameContext->isEditorMode = isEditor;
    }
#if HEIN_WITH_EDITOR
    ImGuiIO& io = ImGui::GetIO();
    if (isEditor)
    {
        io.IniFilename = "imgui.ini";
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    }
    else
    {
        io.IniFilename = nullptr;
        io.ConfigFlags &= ~ImGuiConfigFlags_DockingEnable;
        io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
    }
#endif
}
#pragma endregion
