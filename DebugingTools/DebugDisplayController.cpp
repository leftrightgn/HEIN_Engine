#include "pch.h"
#if HEIN_WITH_EDITOR
#include "pch.h"
#include "Framework/GameContext.h"
#include "Common/InputManager.h"
#include "System/ShadowSystem.h"
#include "System/PostProcessSystem.h"
#include "DebugDisplayController.h"
#include <Camera/DebugCameraMode.h>
#include <Camera/CameraController.h>
#include "Effect/Skybox.h"
#include <Entities/Actor.h>
#include <Components/UIButtonComponent.h>
#include <Components/GaugeComponent.h>
#include <Components/ParticleComponent.h>


namespace HEIN
{
	DebugDisplayController::DebugDisplayController()
		: m_isVisible(true)
		, m_isMagnified(true)
	{
	}

	void DebugDisplayController::Initialize()
	{
        m_isVisible = true;
        m_isMagnified = true;
        m_justInitialized = true;
        m_debugUI.SetSceneViewActive(true);

        HEIN::Actor* cameraActor = m_actorManager.CreateActor(L"MainCamera");
        m_debugCameraID = cameraActor->GetID();
        HEIN::CameraController* cameraComp = cameraActor->AddComponent<HEIN::CameraController>();
        cameraActor->Start();

        cameraComp->RegisterCamera(
            HEIN::CameraType::Debug,
            []()
            { return std::make_unique<HEIN::DebugCameraMode>(); }
        );

        cameraComp->SetFirstCamera(CameraType::Debug);
	}

    void DebugDisplayController::Update(const GameContext& gameContext, HEIN::ActorManager& mainActorManager)
    {
        if (m_justInitialized)
        {
            m_justInitialized = false;
        }
        else if (gameContext.keyboardTracker.pressed.F3)
        {
            m_isVisible = !m_isVisible;
        }

        if (!m_isVisible)
        {
            m_isMagnified = false;
            const_cast<GameContext&>(gameContext).showColliders = false;
            if (gameContext.mainCamera != nullptr && gameContext.isGameViewFocused)
            {
                gameContext.mainCamera->UpdateMouseMode();
            }
            else if (DirectX::Mouse::Get().GetState().positionMode != DirectX::Mouse::MODE_ABSOLUTE)
            {
                try
                {
                    DirectX::Mouse::Get().SetMode(DirectX::Mouse::MODE_ABSOLUTE);
                }
                catch (...)
                {
                    // Handle exception if setting mouse mode fails
                }
            }
            return;
        }
        m_isMagnified = (m_debugUI.GetViewportLayout() != EditorViewportLayout::GameViewOnly);

        HEIN::Actor* cameraActor = m_actorManager.GetActor(m_debugCameraID);
        HEIN::CameraController* cameraComp = nullptr;
        if (cameraActor != nullptr)
        {
            cameraComp = cameraActor->GetComponent<HEIN::CameraController>();
        }

        const float deltaTime = static_cast<float>(gameContext.timer.GetElapsedSeconds());

        bool hasSceneView = (m_debugUI.GetSceneContentSize().x > 10.0f && m_debugUI.GetSceneContentSize().y > 10.0f) ||
                            (m_debugUI.GetViewportLayout() != EditorViewportLayout::GameViewOnly);

        if (hasSceneView && cameraComp != nullptr)
        {
            CameraInputState debugInput;

            ImGuiIO& io = ImGui::GetIO();
            const ImVec2& scenePos = m_debugUI.GetSceneContentPos();
            const ImVec2& sceneSize = m_debugUI.GetSceneContentSize();

            bool isMouseInScene = (sceneSize.x > 10.0f && sceneSize.y > 10.0f &&
                                   io.MousePos.x >= scenePos.x && io.MousePos.x <= scenePos.x + sceneSize.x &&
                                   io.MousePos.y >= scenePos.y && io.MousePos.y <= scenePos.y + sceneSize.y);
            bool isSceneHovered = isMouseInScene || m_debugUI.IsSceneViewHovered();
            bool isGizmoActive = ImGuizmo::IsOver() || ImGuizmo::IsUsing();

            bool isRightDown  = gameContext.mouseState.rightButton || io.MouseDown[ImGuiMouseButton_Right];
            bool isMiddleDown = gameContext.mouseState.middleButton || io.MouseDown[ImGuiMouseButton_Middle];
            bool isCameraNavDown = isRightDown || isMiddleDown;

            // Track drag lifecycle: initiates when pressing inside Scene View and not on a gizmo
            if (isGizmoActive)
            {
                m_isSceneCameraDragging = false;
            }
            else if (isCameraNavDown)
            {
                if (!m_isSceneCameraDragging && isSceneHovered)
                {
                    m_isSceneCameraDragging = true;
                }
            }
            else
            {
                m_isSceneCameraDragging = false;
            }

            // Sub-pixel smooth mouse delta from ImGui (valid across all viewports/monitors)
            float deltaX = io.MouseDelta.x;
            float deltaY = io.MouseDelta.y;

            if (m_isSceneCameraDragging)
            {
                m_virtualMouseX += deltaX;
                m_virtualMouseY += deltaY;
            }

            debugInput.mouseX = m_virtualMouseX;
            debugInput.mouseY = m_virtualMouseY;
            debugInput.isLeftMouseDown = false;
            debugInput.isRightMouseDown = m_isSceneCameraDragging && isRightDown;
            debugInput.isMiddleMouseDown = m_isSceneCameraDragging && isMiddleDown;

            // Scroll wheel handling:
            if (io.MouseWheel != 0.0f && (isSceneHovered || m_isSceneCameraDragging))
            {
                m_lastVirtualScroll += io.MouseWheel * 120.0f;
            }
            debugInput.scrollWheelDelta = m_lastVirtualScroll;
            debugInput.ignoreScroll = !(isSceneHovered || m_isSceneCameraDragging) || isGizmoActive || (io.MouseWheel == 0.0f);

            // Keyboard navigation (WASD, QE, Arrows):
            bool isShiftHeld = gameContext.keyboardState.LeftShift || gameContext.keyboardState.RightShift || io.KeyShift;
            bool isTypingText = io.WantTextInput;
            bool isSceneActive = m_isSceneCameraDragging || m_debugUI.IsSceneViewFocused() || isSceneHovered;

            if (isSceneActive && !isTypingText)
            {
                DirectX::SimpleMath::Vector3 intent = gameContext.inputManager->GetDebugMoveIntent(gameContext);
                if (intent == DirectX::SimpleMath::Vector3::Zero)
                {
                    if (ImGui::IsKeyDown(ImGuiKey_W)) intent.z -= 1.0f;
                    if (ImGui::IsKeyDown(ImGuiKey_S)) intent.z += 1.0f;
                    if (ImGui::IsKeyDown(ImGuiKey_A)) intent.x -= 1.0f;
                    if (ImGui::IsKeyDown(ImGuiKey_D)) intent.x += 1.0f;
                    if (ImGui::IsKeyDown(ImGuiKey_E) || ImGui::IsKeyDown(ImGuiKey_UpArrow)) intent.y += 1.0f;
                    if (ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_DownArrow)) intent.y -= 1.0f;
                }

                if (isShiftHeld)
                {
                    intent *= 2.5f; // Fast fly speed with Shift held
                }
                debugInput.movementIntent = intent;
                debugInput.ignoreMovement = false;
            }
            else
            {
                debugInput.movementIntent = DirectX::SimpleMath::Vector3::Zero;
                debugInput.ignoreMovement = true;
            }

            cameraComp->ProcessInput(debugInput);
        }

        m_actorManager.UpdateAll(deltaTime);

        ImGuiViewport* mainVp = ImGui::GetMainViewport();
        ImVec2 mainPos = mainVp ? mainVp->Pos : ImVec2(0.0f, 0.0f);
        D3D11_VIEWPORT sceneVp = m_debugUI.GetSceneViewport(gameContext);
        const ImVec2& sceneContentSize = m_debugUI.GetSceneContentSize();
        if (sceneContentSize.x > 10.0f && sceneContentSize.y > 10.0f)
        {
            const ImVec2& sceneContentPos = m_debugUI.GetSceneContentPos();
            DebugUIManager::SetActiveViewportRect(sceneContentPos.x, sceneContentPos.y, sceneContentSize.x, sceneContentSize.y);
        }
        else
        {
            DebugUIManager::SetActiveViewportRect(mainPos.x + sceneVp.TopLeftX, mainPos.y + sceneVp.TopLeftY, sceneVp.Width, sceneVp.Height);
        }

        if (cameraComp != nullptr)
        {
            float aspectRatio = (sceneVp.Height > 0.0f) ? (sceneVp.Width / sceneVp.Height) : 1.777f;
            if (!gameContext.isGameViewFocused && DirectX::Mouse::Get().GetState().positionMode != DirectX::Mouse::MODE_ABSOLUTE)
            {
                DirectX::Mouse::Get().SetMode(DirectX::Mouse::MODE_ABSOLUTE);
            }

            m_projMatrix = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(
                cameraComp->GetFov(),
                aspectRatio,
                0.1f,
                5000.0f
            );
        }

        m_debugUI.Update(gameContext, mainActorManager, GetViewMatrix(), m_projMatrix, cameraComp);
        m_isMagnified = (m_debugUI.GetViewportLayout() != EditorViewportLayout::GameViewOnly);
        D3D11_VIEWPORT gameVp = m_debugUI.GetGameViewport(gameContext);
        const_cast<GameContext&>(gameContext).gameViewport = gameVp;
        UIButtonComponent::SetActiveUIViewport(gameVp);
        const_cast<GameContext&>(gameContext).viewportLayout = m_debugUI.GetViewportLayout();
        const_cast<GameContext&>(gameContext).showUI = m_debugUI.IsShowUIEnabled();
        const_cast<GameContext&>(gameContext).showColliders = m_debugUI.IsShowCollidersEnabled();
    }

    void DebugDisplayController::Render(
        GameContext& gameContext,
        HEIN::ActorManager& actorManager, 
        Skybox* skybox,
        DirectX::SimpleMath::Matrix mainView,
        DirectX::SimpleMath::Matrix mainProj
    )
    {
        if (!m_isVisible)
        {
            if (gameContext.debugCollisionRenderer != nullptr) gameContext.debugCollisionRenderer->Clear();
            return;
        }

        EditorViewportLayout layout = m_debugUI.GetViewportLayout();
        gameContext.viewportLayout = layout;
        gameContext.showUI = m_debugUI.IsShowUIEnabled();
        gameContext.showColliders = (layout != EditorViewportLayout::GameViewOnly) && m_debugUI.IsShowCollidersEnabled();

        ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
        ID3D11RenderTargetView* rtv = gameContext.deviceResources.GetRenderTargetView();
        ID3D11DepthStencilView* dsv = gameContext.deviceResources.GetDepthStencilView();
        D3D11_VIEWPORT fullscreen = gameContext.deviceResources.GetScreenViewport();

        // Clear entire backbuffer with editor dark clear color
        const float editorClearColor[4] = { 0.14f, 0.14f, 0.14f, 1.0f };
        context->OMSetRenderTargets(1, &rtv, dsv);
        context->ClearRenderTargetView(rtv, editorClearColor);

        // Debug Camera matrices
        DirectX::SimpleMath::Matrix debugView = DirectX::SimpleMath::Matrix::Identity;
        HEIN::Actor* cameraActor = m_actorManager.GetActor(m_debugCameraID);
        HEIN::CameraController* cameraComp = nullptr;
        if (cameraActor != nullptr)
        {
            cameraComp = cameraActor->GetComponent<HEIN::CameraController>();
            if (cameraComp != nullptr)
            {
                debugView = cameraComp->GetView();
            }
        }

        // Helper: Render Scene View pass (Debug Camera + Colliders + Frustums, NO Game HUD)
        auto RenderSceneViewPass = [&](const D3D11_VIEWPORT& vp)
        {
            ImGuiViewport* mainVp = ImGui::GetMainViewport();
            ImVec2 mainPos = mainVp ? mainVp->Pos : ImVec2(0.0f, 0.0f);
            // Viewport rect is tracked and managed exclusively by DebugUIManager during Scene View rendering
            ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
            int targetW = std::max(1, static_cast<int>(vp.Width));
            int targetH = std::max(1, static_cast<int>(vp.Height));
            m_sceneRenderTarget.Resize(device, targetW, targetH);
            m_sceneRenderTarget.Begin(context, editorClearColor);

            float aspectRatio = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : 1.777f;
            float fov = (cameraComp != nullptr) ? cameraComp->GetFov() : (DirectX::XM_PI / 4.0f);
            m_projMatrix = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(fov, aspectRatio, 0.1f, 5000.0f);

            gameContext.isSceneViewPass = true;
            gameContext.showUI = false; // NO Game HUD in Scene View!
            gameContext.showColliders = m_debugUI.IsShowCollidersEnabled();

            if (gameContext.shadowSystem != nullptr)
            {
                ID3D11ShaderResourceView* shadowSRV = gameContext.shadowSystem->GetShadowMapSRV();
                context->PSSetShaderResources(4, 1, &shadowSRV);
                ID3D11SamplerState* shadowSampler = gameContext.shadowSystem->GetShadowSampler();
                context->PSSetSamplers(1, 1, &shadowSampler);
            }

            // Draw opaque 3D scene geometry
            actorManager.DrawOpaque3D(gameContext, debugView, m_projMatrix);

            // Draw Skybox AFTER opaque geometry so hardware Early-Z rejects occluded pixels
            if (skybox)
            {
                skybox->Draw(gameContext, debugView, m_projMatrix);
            }

            // Draw transparent 3D scene geometry (ghosts, particles) over the skybox
            actorManager.DrawTransparent3D(gameContext, debugView, m_projMatrix);

            // Ensure Scene View RTV and DSV are active for debug wireframes
            ID3D11RenderTargetView* sceneRTV = m_sceneRenderTarget.GetRenderTargetView();
            ID3D11DepthStencilView* sceneDSV = m_sceneRenderTarget.GetDepthStencilView();
            context->OMSetRenderTargets(1, &sceneRTV, sceneDSV);
            context->RSSetViewports(1, &m_sceneRenderTarget.GetViewport());

            // Draw frustum and wireframes in Scene View
            DirectX::BoundingFrustum mainCamFrustum(mainProj, false);
            DirectX::SimpleMath::Matrix mainCamWorld;
            if (std::abs(mainView.Determinant()) < 1e-6f)
            {
                mainCamWorld = DirectX::SimpleMath::Matrix::Identity;
            }
            else
            {
                mainCamWorld = mainView.Invert();
            }
            mainCamFrustum.Transform(mainCamFrustum, mainCamWorld);

            DirectX::XMVECTOR q = DirectX::XMLoadFloat4(&mainCamFrustum.Orientation);
            q = DirectX::XMQuaternionNormalize(q);
            DirectX::XMStoreFloat4(&mainCamFrustum.Orientation, q);

            gameContext.debugRenderer->Begin(debugView, m_projMatrix);
            gameContext.debugRenderer->DrawFrustum(mainCamFrustum, DirectX::XMVectorSet(1.0f, 1.0f, 0.0f, 1.0f));
            DirectX::BoundingSphere camEye(mainCamWorld.Translation(), 0.3f);
            gameContext.debugRenderer->DrawSphere(camEye, DirectX::XMVectorSet(1.0f, 0.0f, 0.0f, 1.0f));
            gameContext.debugRenderer->End();

            if (gameContext.debugCollisionRenderer != nullptr)
            {
                if (m_debugUI.IsShowCollidersEnabled())
                    gameContext.debugCollisionRenderer->RenderAndFlush(context, gameContext.commonStates, debugView, m_projMatrix);
                else
                    gameContext.debugCollisionRenderer->Clear();
            }
            m_sceneRenderTarget.End(context);
        };

        DirectX::SimpleMath::Matrix gameProj = DirectX::SimpleMath::Matrix::Identity;

        // Helper: Render Game View pass (Main Camera + Game HUD + Scene Transitions, NO Colliders/Gizmos)
        auto RenderGameViewPass = [&](const D3D11_VIEWPORT& vp)
        {
            ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
            int targetW = std::max(1, static_cast<int>(vp.Width));
            int targetH = std::max(1, static_cast<int>(vp.Height));
            m_gameRenderTarget.Resize(device, targetW, targetH);
            const float gameClearColor[4] = { 0.10f, 0.10f, 0.12f, 1.0f };

            if (gameContext.postProcessSystem != nullptr)
            {
                gameContext.postProcessSystem->BeginHDRPass(
                    device,
                    context,
                    gameContext.postProcessSystem->GetGameHDRTarget(),
                    targetW,
                    targetH,
                    gameClearColor);
            }
            else
            {
                m_gameRenderTarget.Begin(context, gameClearColor);
            }

            float aspectRatio = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : 1.777f;
            float fov = (gameContext.mainCamera != nullptr) ? gameContext.mainCamera->GetFov() : (DirectX::XM_PI / 4.0f);
            gameProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(fov, aspectRatio, 0.1f, 5000.0f);

            bool isTransitioning = (gameContext.sceneManager && gameContext.sceneManager->IsTransitioning() && gameContext.sceneManager->GetTransitionAlpha() > 0.05f);
            bool isTransitionPaused = (gameContext.sceneManager && gameContext.sceneManager->IsTransitionPaused());

            gameContext.gameViewport = vp;
            UIButtonComponent::SetActiveUIViewport(vp);
            gameContext.isSceneViewPass = false;
            gameContext.showUI = m_debugUI.IsShowUIEnabled() && !isTransitioning; // Suppress HUD underneath active transition
            gameContext.showColliders = false; // NO Colliders in Game View!

            if (gameContext.postProcessSystem != nullptr)
            {
                // Depth Pre-Pass (Z-Prepass)
                ID3D11DepthStencilView* gameDSV = gameContext.postProcessSystem->GetGameHDRTarget().GetDepthStencilView();
                ID3D11RenderTargetView* nullRTV = nullptr;
                context->OMSetRenderTargets(1, &nullRTV, gameDSV);
                context->OMSetDepthStencilState(gameContext.postProcessSystem->GetDepthPrepassDSS(), 0);
                actorManager.DrawDepthPrePass(gameContext, mainView, gameProj);

                // Main 3D Pass: Re-bind Game HDR color RTV with read-only depth
                ID3D11RenderTargetView* gameHDRRTV = gameContext.postProcessSystem->GetGameHDRTarget().GetRenderTargetView();
                context->OMSetRenderTargets(1, &gameHDRRTV, gameDSV);
                context->OMSetDepthStencilState(gameContext.postProcessSystem->GetDepthEqualReadOnlyDSS(), 0);
            }

            if (gameContext.shadowSystem != nullptr)
            {
                ID3D11ShaderResourceView* shadowSRV = gameContext.shadowSystem->GetShadowMapSRV();
                context->PSSetShaderResources(4, 1, &shadowSRV);
                ID3D11SamplerState* shadowSampler = gameContext.shadowSystem->GetShadowSampler();
                context->PSSetSamplers(1, 1, &shadowSampler);
            }

            actorManager.DrawOpaque3D(gameContext, mainView, gameProj);

            // Draw Skybox AFTER opaque geometry so hardware Early-Z skips occluded pixels
            if (skybox)
            {
                skybox->Draw(gameContext, mainView, gameProj);
            }

            // Draw transparent 3D scene geometry (ghosts, particles) over the skybox
            actorManager.DrawTransparent3D(gameContext, mainView, gameProj);

            if (gameContext.postProcessSystem != nullptr)
            {
                gameContext.postProcessSystem->ExecutePostProcess(
                    gameContext,
                    gameContext.postProcessSystem->GetGameHDRTarget(),
                    m_gameRenderTarget.GetRenderTargetView(),
                    m_gameRenderTarget.GetViewport(),
                    mainView,
                    gameProj);

                ID3D11RenderTargetView* gameRTV = m_gameRenderTarget.GetRenderTargetView();
                ID3D11DepthStencilView* gameDSV = gameContext.postProcessSystem->GetGameHDRTarget().GetDepthStencilView();
                context->OMSetRenderTargets(1, &gameRTV, gameDSV);
                context->RSSetViewports(1, &m_gameRenderTarget.GetViewport());
            }

            if (gameContext.debugCollisionRenderer != nullptr)
            {
                gameContext.debugCollisionRenderer->RenderAndFlush(context, gameContext.commonStates, mainView, gameProj);
            }

            // Draw crisp 2D UI on top of the post-processed Game View output
            actorManager.Draw2DAll(gameContext);

            // Render transition overlay ONLY inside the Game View panel
            if (gameContext.sceneManager && gameContext.sceneManager->IsTransitioning())
            {
                D3D11_VIEWPORT texViewport = m_gameRenderTarget.GetViewport();
                gameContext.sceneManager->RenderTransitionOverlay(gameContext, texViewport);

                // When the transition is PAUSED in the editor and Show UI is enabled,
                // render scene UI elements (UI Text / Buttons / Gauges) ON TOP of the paused transition
                // so the user can visually place UI text over the transition screen!
                if (isTransitionPaused && m_debugUI.IsShowUIEnabled())
                {
                    gameContext.showUI = true;
                    context->RSSetViewports(1, &vp);
                    for (const auto& pair : actorManager.GetAllActors())
                    {
                        HEIN::Actor* actor = pair.second.get();
                        if (!actor || !actor->IsVisible() || !actor->IsActive()) continue;
                        auto uiComps = actor->GetComponents<HEIN::UIButtonComponent>();
                        for (auto* ui : uiComps)
                        {
                            if (ui) ui->Draw(gameContext, DirectX::SimpleMath::Matrix::Identity, mainView, gameProj);
                        }
                        auto gaugeComps = actor->GetComponents<HEIN::GaugeComponent>();
                        for (auto* gauge : gaugeComps)
                        {
                            if (gauge) gauge->Draw(gameContext, DirectX::SimpleMath::Matrix::Identity, mainView, gameProj);
                        }
                    }
                }
            }
            m_gameRenderTarget.End(context);
        };

        // Helper: Render Particle View pass (Isolated VFX studio for selected actor's ParticleComponent)
        auto RenderParticleViewPass = [&](const D3D11_VIEWPORT& vp)
        {
            ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
            int targetW = std::max(1, static_cast<int>(vp.Width));
            int targetH = std::max(1, static_cast<int>(vp.Height));
            m_particleRenderTarget.Resize(device, targetW, targetH);
            HEIN::Actor* selectedActor = m_debugUI.GetSelectedActor();
            HEIN::ParticleComponent* particleComp = selectedActor ? selectedActor->GetComponent<HEIN::ParticleComponent>() : nullptr;
            if (!particleComp && selectedActor)
            {
                for (HEIN::ActorID childID : selectedActor->GetChildren())
                {
                    if (HEIN::Actor* child = actorManager.GetActor(childID))
                    {
                        particleComp = child->GetComponent<HEIN::ParticleComponent>();
                        if (particleComp) break;
                    }
                }
            }

            float particleClearColor[4] = { 0.08f, 0.08f, 0.10f, 1.0f };
            if (particleComp)
            {
                const float* bg = particleComp->GetPreviewBgColor();
                particleClearColor[0] = bg[0];
                particleClearColor[1] = bg[1];
                particleClearColor[2] = bg[2];
            }
            m_particleRenderTarget.Begin(context, particleClearColor);

            if (particleComp)
            {
                float aspectRatio = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : 1.777f;
                DirectX::SimpleMath::Matrix previewProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(
                    DirectX::XM_PI / 4.0f, aspectRatio, 0.1f, 1000.0f
                );

                float yaw = particleComp->GetPreviewCamYaw();
                float pitch = particleComp->GetPreviewCamPitch();
                float dist = particleComp->GetPreviewCamDist();
                const auto& target = particleComp->GetPreviewCamTarget();

                float camX = target.x + dist * std::cos(pitch) * std::sin(yaw);
                float camY = target.y + dist * std::sin(pitch);
                float camZ = target.z + dist * std::cos(pitch) * std::cos(yaw);
                DirectX::SimpleMath::Vector3 eye(camX, camY, camZ);
                DirectX::SimpleMath::Matrix previewView = DirectX::SimpleMath::Matrix::CreateLookAt(eye, target, DirectX::SimpleMath::Vector3::UnitY);

                if (gameContext.debugRenderer && particleComp->IsPreviewGridVisible())
                {
                    gameContext.debugRenderer->Begin(previewView, previewProj);
                    gameContext.debugRenderer->DrawGrid(
                        DirectX::SimpleMath::Vector3(20.0f, 0.0f, 0.0f),
                        DirectX::SimpleMath::Vector3(0.0f, 0.0f, 20.0f),
                        DirectX::SimpleMath::Vector3::Zero,
                        20, 20,
                        DirectX::XMVectorSet(0.25f, 0.28f, 0.35f, 0.5f)
                    );
                    gameContext.debugRenderer->End();
                }

                particleComp->RenderEditorPreviewPass(gameContext, previewView, previewProj);
            }

            m_particleRenderTarget.End(context);
        };

        // Execute Viewport Layout Passes (Dockable Multi-Viewport Graph)
        D3D11_VIEWPORT sceneVp = m_debugUI.GetSceneViewport(gameContext);
        D3D11_VIEWPORT gameVp  = m_debugUI.GetGameViewport(gameContext);
        D3D11_VIEWPORT particleVp = m_debugUI.GetParticleViewport(gameContext);

        bool shouldRenderScene = (layout != EditorViewportLayout::GameViewOnly) ||
                                 (m_debugUI.GetSceneContentSize().x > 10.0f && m_debugUI.GetSceneContentSize().y > 10.0f);
        bool shouldRenderGame  = (layout != EditorViewportLayout::SceneViewOnly) ||
                                 (m_debugUI.GetGameContentSize().x > 10.0f && m_debugUI.GetGameContentSize().y > 10.0f);

        if (shouldRenderScene)
        {
            RenderSceneViewPass(sceneVp);
        }
        if (shouldRenderGame)
        {
            RenderGameViewPass(gameVp);
        }
        bool shouldRenderParticle = (m_debugUI.GetParticleContentSize().x > 10.0f && m_debugUI.GetParticleContentSize().y > 10.0f);
        if (shouldRenderParticle)
        {
            RenderParticleViewPass(particleVp);
        }

        // Re-bind backbuffer and pass offscreen SRVs to DebugUIManager
        context->OMSetRenderTargets(1, &rtv, dsv);
        context->RSSetViewports(1, &fullscreen);
        m_debugUI.SetViewportSRVs(m_sceneRenderTarget.GetShaderResourceView(), m_gameRenderTarget.GetShaderResourceView(), m_particleRenderTarget.GetShaderResourceView());

        // Unbind shadow SRV and sampler to eliminate pipeline hazards across frame boundaries
        ID3D11ShaderResourceView* nullSRV = nullptr;
        context->PSSetShaderResources(4, 1, &nullSRV);
        ID3D11SamplerState* nullSampler = nullptr;
        context->PSSetSamplers(1, 1, &nullSampler);

        if (gameProj == DirectX::SimpleMath::Matrix::Identity)
        {
            gameVp = m_debugUI.GetGameViewport(gameContext);
            float aspectRatio = (gameVp.Height > 0.0f) ? (gameVp.Width / gameVp.Height) : 1.777f;
            float fov = (gameContext.mainCamera != nullptr) ? gameContext.mainCamera->GetFov() : (DirectX::XM_PI / 4.0f);
            gameProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(fov, aspectRatio, 0.1f, 5000.0f);
        }

        // Draw Editor UI
        ImGuizmo::BeginFrame();
        m_currentAction = m_debugUI.Draw(
            gameContext,
            actorManager,
            debugView,
            m_projMatrix,
            mainView,
            gameProj
        );
        m_isMagnified = (m_debugUI.GetViewportLayout() != EditorViewportLayout::GameViewOnly);
    }

	const DirectX::SimpleMath::Matrix DebugDisplayController::GetViewMatrix() const
	{
        HEIN::Actor* cameraActor = const_cast<HEIN::ActorManager&>(m_actorManager).GetActor(m_debugCameraID);
        if (cameraActor != nullptr)
        {
            HEIN::CameraController* cameraComp = cameraActor->GetComponent<HEIN::CameraController>();
            if (cameraComp != nullptr)
            {
                return cameraComp->GetView();
            }
        }
        return DirectX::SimpleMath::Matrix::Identity;
	}

	const DirectX::SimpleMath::Matrix DebugDisplayController::GetProjMatrix() const
	{
		return m_projMatrix;
	}

    void DebugDisplayController::SetDebugTargets(HEIN::ActorID playerID, HEIN::ActorID swordID, HEIN::ActorID axeID, HEIN::ActorID stageID, HEIN::ActorID enemyID)
    {
        m_debugPlayerID = playerID;
        m_debugSwordID = swordID;
        m_debugStageID = stageID;
        m_debugEnemyID = enemyID;
        m_debugAxeID = axeID;
    }


}

#endif
