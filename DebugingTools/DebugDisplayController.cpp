#include "pch.h"
#if HEIN_WITH_EDITOR
#include "pch.h"
#include "Framework/GameContext.h"
#include "Common/InputManager.h"
#include "System/ShadowSystem.h"
#include "System/PostProcessSystem.h"
#include "System/SceneRenderer.h"
#include "DebugDisplayController.h"
#include <Camera/DebugCameraMode.h>
#include <Camera/CameraController.h>
#include "Effect/Skybox.h"
#include <Entities/Actor.h>
#include <Components/AnimatorComponent.h>
#include <Components/UIComponent.h>
#include <Components/ParticleComponent.h>
#include <Components/SocketAttachmentComponent.h>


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
            auto& mutableCtx = const_cast<GameContext&>(gameContext);
            mutableCtx.showColliders = false;
            mutableCtx.previewHudActorID = 0;
            mutableCtx.showAllCharacterHudsInEditor = false;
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
        m_isMagnified = (m_debugUI.GetViewportLayout() == EditorViewportLayout::SceneViewOnly || m_debugUI.GetViewportLayout() == EditorViewportLayout::SplitSideBySide);

        HEIN::Actor* cameraActor = m_actorManager.GetActor(m_debugCameraID);
        HEIN::CameraController* cameraComp = nullptr;
        if (cameraActor != nullptr)
        {
            cameraComp = cameraActor->GetComponent<HEIN::CameraController>();
        }

        const float deltaTime = static_cast<float>(gameContext.timer.GetElapsedSeconds());

        bool hasSceneView = (m_debugUI.GetSceneContentSize().x > 10.0f && m_debugUI.GetSceneContentSize().y > 10.0f) ||
                            (m_debugUI.GetViewportLayout() == EditorViewportLayout::SceneViewOnly || m_debugUI.GetViewportLayout() == EditorViewportLayout::SplitSideBySide);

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
        m_isMagnified = (m_debugUI.GetViewportLayout() == EditorViewportLayout::SceneViewOnly || m_debugUI.GetViewportLayout() == EditorViewportLayout::SplitSideBySide);
        D3D11_VIEWPORT gameVp = m_debugUI.GetGameViewport(gameContext);
        const_cast<GameContext&>(gameContext).gameViewport = gameVp;
        UIComponent::SetActiveUIViewport(gameVp);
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
        gameContext.showColliders = (layout == EditorViewportLayout::SceneViewOnly || layout == EditorViewportLayout::SplitSideBySide) && m_debugUI.IsShowCollidersEnabled();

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

            SceneRenderer::BindShadowResources(context, gameContext.shadowSystem);
            SceneRenderer::RenderForwardSceneGeometry(gameContext, actorManager, skybox, debugView, m_projMatrix);
            SceneRenderer::UnbindShadowResources(context);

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

            // Isolated 2D UI Canvas View: skip 3D world/shadow/post-process passes and render ONLY 2D UI widgets.
            if (layout == EditorViewportLayout::UIViewOnly)
            {
                const float uiClearColor[4] = { 0.085f, 0.095f, 0.12f, 1.0f };
                m_gameRenderTarget.Begin(context, uiClearColor);
                const D3D11_VIEWPORT texVp = m_gameRenderTarget.GetViewport();
                gameContext.gameViewport = texVp;
                UIComponent::SetActiveUIViewport(texVp);
                gameContext.isSceneViewPass = false;
                gameContext.showUI = true;
                gameContext.showColliders = false;
                for (const auto& pair : actorManager.GetAllActors())
                {
                    HEIN::Actor* actor = pair.second.get();
                    if (!actor || !actor->IsVisible() || !actor->IsActive()) continue;
                    actor->ForEachComponent<HEIN::IComponent>([&](HEIN::IComponent* comp)
                    {
                        if (comp && comp->Is2D())
                        {
                            comp->Draw2D(gameContext);
                        }
                    });
                }
                m_gameRenderTarget.End(context);
                return;
            }

            const float gameClearColor[4] = { 0.10f, 0.10f, 0.12f, 1.0f };

            const bool useHDR = (gameContext.postProcessSystem != nullptr);
            if (!useHDR)
            {
                m_gameRenderTarget.Begin(context, gameClearColor);
            }

            float aspectRatio = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : 1.777f;
            float fov = (gameContext.mainCamera != nullptr) ? gameContext.mainCamera->GetFov() : (DirectX::XM_PI / 4.0f);
            gameProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(fov, aspectRatio, 0.1f, 5000.0f);

            bool isTransitioning = (gameContext.sceneManager && gameContext.sceneManager->IsTransitioning() && gameContext.sceneManager->GetTransitionAlpha() > 0.05f);
            bool isTransitionPaused = (gameContext.sceneManager && gameContext.sceneManager->IsTransitionPaused());

            gameContext.gameViewport = vp;
            UIComponent::SetActiveUIViewport(vp);
            gameContext.isSceneViewPass = false;
            gameContext.showUI = m_debugUI.IsShowUIEnabled() && !isTransitioning; // Suppress HUD underneath active transition
            gameContext.showColliders = false; // NO Colliders in Game View!

            SceneMainPassDesc mainDesc;
            mainDesc.actorManager = &actorManager;
            mainDesc.shadowSystem = gameContext.shadowSystem;
            mainDesc.postProcessSystem = gameContext.postProcessSystem;
            mainDesc.hdrTarget = useHDR ? &gameContext.postProcessSystem->GetGameHDRTarget() : nullptr;
            mainDesc.skybox = skybox;
            mainDesc.outputRTV = m_gameRenderTarget.GetRenderTargetView();
            mainDesc.outputDSV = m_gameRenderTarget.GetDepthStencilView();
            mainDesc.viewport = m_gameRenderTarget.GetViewport();
            mainDesc.view = mainView;
            mainDesc.proj = gameProj;
            for (int i = 0; i < 4; ++i) mainDesc.clearColor[i] = gameClearColor[i];
            mainDesc.bindOutputTargetWhenNoPostProcess = false;
            mainDesc.clearOutputRTVBeforePostProcess = false;
            mainDesc.draw2D = true;
            mainDesc.drawDebugBefore2D = true;
            mainDesc.flushDebugCollision = true;
            mainDesc.clearDebugCollisionWhenEmpty = false;
            SceneRenderer::RenderMainPass(gameContext, context, mainDesc);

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
                        actor->ForEachComponent<HEIN::IComponent>([&](HEIN::IComponent* comp)
                        {
                            if (comp && comp->Is2D())
                            {
                                comp->Draw2D(gameContext);
                            }
                        });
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

        auto ResolveSelectedAnimator = [&](HEIN::Actor* selectedActor) -> HEIN::AnimatorComponent*
        {
            if (!selectedActor) return nullptr;
            if (auto* anim = selectedActor->GetComponent<HEIN::AnimatorComponent>()) return anim;
            for (HEIN::ActorID childID : selectedActor->GetChildren())
            {
                if (HEIN::Actor* child = actorManager.GetActor(childID))
                {
                    if (auto* anim = child->GetComponent<HEIN::AnimatorComponent>()) return anim;
                }
            }
            if (selectedActor->GetParentID() != HEIN::INVALID_ACTOR_ID)
            {
                if (HEIN::Actor* parent = actorManager.GetActor(selectedActor->GetParentID()))
                {
                    if (auto* anim = parent->GetComponent<HEIN::AnimatorComponent>()) return anim;
                }
            }
            if (auto* attach = selectedActor->GetComponent<HEIN::SocketAttachmentComponent>())
            {
                if (attach->GetSocketOwnerActorID() != HEIN::INVALID_ACTOR_ID)
                {
                    if (HEIN::Actor* ownerActor = actorManager.GetActor(attach->GetSocketOwnerActorID()))
                    {
                        if (auto* anim = ownerActor->GetComponent<HEIN::AnimatorComponent>()) return anim;
                    }
                }
            }
            return nullptr;
        };

        // Helper: Render Animation View pass (Isolated Animation & Stance studio for selected actor's AnimatorComponent)
        auto RenderAnimationViewPass = [&](const D3D11_VIEWPORT& vp)
        {
            ID3D11Device* device = gameContext.deviceResources.GetD3DDevice();
            const int targetW = std::max(1, static_cast<int>(vp.Width));
            const int targetH = std::max(1, static_cast<int>(vp.Height));
            m_animationRenderTarget.Resize(device, targetW, targetH);

            HEIN::AnimatorComponent* animComp = ResolveSelectedAnimator(m_debugUI.GetSelectedActor());
            float animClearColor[4] = { 0.09f, 0.10f, 0.13f, 1.0f };
            if (animComp)
            {
                const float* bg = animComp->GetStudioBgColor();
                animClearColor[0] = bg[0];
                animClearColor[1] = bg[1];
                animClearColor[2] = bg[2];
            }
            m_animationRenderTarget.Begin(context, animClearColor);

            if (animComp)
            {
                animComp->EnsureStudioDefaults();
                const float aspectRatio = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : 1.777f;
                const DirectX::SimpleMath::Matrix previewProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(
                    DirectX::XM_PI / 4.0f, aspectRatio, 0.1f, 1000.0f
                );

                const float yaw = animComp->GetStudioCamYaw();
                const float pitch = animComp->GetStudioCamPitch();
                const float dist = animComp->GetStudioCamDist();
                const auto& target = animComp->GetStudioCamTarget();

                const DirectX::SimpleMath::Vector3 eye(
                    target.x + dist * std::cos(pitch) * std::sin(yaw),
                    target.y + dist * std::sin(pitch),
                    target.z + dist * std::cos(pitch) * std::cos(yaw)
                );
                const DirectX::SimpleMath::Matrix previewView = DirectX::SimpleMath::Matrix::CreateLookAt(
                    eye, target, DirectX::SimpleMath::Vector3::UnitY
                );

                context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
                context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
                context->RSSetState(gameContext.commonStates.CullCounterClockwise());

                if (gameContext.debugRenderer && animComp->IsStudioGridVisible())
                {
                    gameContext.debugRenderer->Begin(previewView, previewProj);
                    gameContext.debugRenderer->DrawGrid(
                        DirectX::SimpleMath::Vector3(10.0f, 0.0f, 0.0f),
                        DirectX::SimpleMath::Vector3(0.0f, 0.0f, 10.0f),
                        DirectX::SimpleMath::Vector3::Zero,
                        20, 20,
                        DirectX::XMVectorSet(0.28f, 0.31f, 0.38f, 0.65f)
                    );
                    gameContext.debugRenderer->DrawLine(
                        DirectX::SimpleMath::Vector3(-10.0f, 0.002f, 0.0f),
                        DirectX::SimpleMath::Vector3(10.0f, 0.002f, 0.0f),
                        DirectX::XMVectorSet(0.75f, 0.25f, 0.25f, 0.85f)
                    );
                    gameContext.debugRenderer->DrawLine(
                        DirectX::SimpleMath::Vector3(0.0f, 0.002f, -10.0f),
                        DirectX::SimpleMath::Vector3(0.0f, 0.002f, 10.0f),
                        DirectX::XMVectorSet(0.25f, 0.45f, 0.85f, 0.85f)
                    );
                    gameContext.debugRenderer->End();
                }

                // Isolate studio pass from depth-prepass read-only mode, live scene shadows, and dim scene lighting.
                const float brightness = std::clamp(animComp->GetStudioLightBrightness(), 0.25f, 2.50f);
                DirectX::SimpleMath::Vector3 camToTarget;
                if (animComp->IsStudioLightFollowCamera())
                {
                    camToTarget = target - eye;
                    if (camToTarget.LengthSquared() < 1e-6f)
                    {
                        camToTarget = DirectX::SimpleMath::Vector3(0.0f, -0.2f, -1.0f);
                    }
                    camToTarget.Normalize();
                }
                else
                {
                    const float lightYaw = animComp->GetStudioLightYaw();
                    const float lightPitch = 0.45f;
                    const DirectX::SimpleMath::Vector3 fromTarget(
                        std::cos(lightPitch) * std::sin(lightYaw),
                        std::sin(lightPitch),
                        std::cos(lightPitch) * std::cos(lightYaw)
                    );
                    camToTarget = -fromTarget;
                    camToTarget.Normalize();
                }

                DirectX::SimpleMath::Vector3 camRight = camToTarget.Cross(DirectX::SimpleMath::Vector3::UnitY);
                if (camRight.LengthSquared() < 1e-6f)
                {
                    camRight = DirectX::SimpleMath::Vector3::UnitX;
                }
                else
                {
                    camRight.Normalize();
                }
                DirectX::SimpleMath::Vector3 camUp = camRight.Cross(camToTarget);
                if (camUp.LengthSquared() < 1e-6f)
                {
                    camUp = DirectX::SimpleMath::Vector3::UnitY;
                }
                else
                {
                    camUp.Normalize();
                }

                HEIN::CachedLightingEnvironment studioLight = {};
                studioLight.useDirectOverride = true;
                studioLight.overrideLightDir = camToTarget * 0.72f - camRight * 0.45f - camUp * 0.52f;
                if (studioLight.overrideLightDir.LengthSquared() < 1e-6f)
                {
                    studioLight.overrideLightDir = DirectX::SimpleMath::Vector3(0.0f, -1.0f, 0.0f);
                }
                else
                {
                    studioLight.overrideLightDir.Normalize();
                }
                studioLight.overrideLightPos = target - studioLight.overrideLightDir * std::max(8.0f, dist * 2.0f);
                studioLight.overrideLightColor = DirectX::SimpleMath::Vector4(1.0f, 0.99f, 0.96f, 1.0f);
                studioLight.overrideLightIntensity = 1.15f * brightness;
                studioLight.overrideGroundAmbient = DirectX::SimpleMath::Vector4(0.40f * brightness, 0.41f * brightness, 0.45f * brightness, 1.0f);
                studioLight.overrideSkyAmbient = DirectX::SimpleMath::Vector4(0.62f * brightness, 0.65f * brightness, 0.72f * brightness, 1.0f);
                studioLight.SH_Ar = DirectX::SimpleMath::Vector4(0.0f, 0.11f * brightness, 0.0f, 0.40f * brightness);
                studioLight.SH_Ag = DirectX::SimpleMath::Vector4(0.0f, 0.12f * brightness, 0.0f, 0.42f * brightness);
                studioLight.SH_Ab = DirectX::SimpleMath::Vector4(0.0f, 0.14f * brightness, 0.0f, 0.46f * brightness);
                studioLight.indirectParams = DirectX::SimpleMath::Vector4(1.0f, 1.0f, 0.25f, 0.0f);
                studioLight.fog = nullptr;

                // Three-point studio fill, rim silhouette, and floor bounce point lights scaled to camera framing.
                const float rigRange = std::max(40.0f, dist * 12.0f);
                studioLight.pointLightCount = 3;
                studioLight.pointLights[0].Position = target - camToTarget * (dist * 1.5f) - camRight * (dist * 1.35f) + camUp * (dist * 0.45f);
                studioLight.pointLights[0].Range = rigRange;
                studioLight.pointLights[0].ColorAndIntensity = DirectX::SimpleMath::Vector4(0.86f, 0.91f, 1.0f, 0.65f * brightness);
                studioLight.pointLights[1].Position = target + camToTarget * (dist * 1.5f) + camRight * (dist * 0.45f) + camUp * (dist * 1.15f);
                studioLight.pointLights[1].Range = rigRange;
                studioLight.pointLights[1].ColorAndIntensity = DirectX::SimpleMath::Vector4(0.96f, 0.98f, 1.0f, 1.10f * brightness);
                studioLight.pointLights[2].Position = target - camToTarget * (dist * 1.1f) - DirectX::SimpleMath::Vector3(0.0f, std::max(1.5f, dist * 0.55f), 0.0f);
                studioLight.pointLights[2].Range = rigRange;
                studioLight.pointLights[2].ColorAndIntensity = DirectX::SimpleMath::Vector4(0.94f, 0.92f, 0.89f, 0.42f * brightness);

                ShadowSystem* savedShadow = gameContext.shadowSystem;
                ActorManager* savedActorMgr = gameContext.actorManager;
                const HEIN::CachedLightingEnvironment* savedLightingOverride = gameContext.lightingOverride;
                const bool savedSceneViewPass = gameContext.isSceneViewPass;
                ID3D11ShaderResourceView* nullSRV = nullptr;
                context->PSSetShaderResources(4, 1, &nullSRV);
                gameContext.shadowSystem = nullptr;
                gameContext.actorManager = &actorManager;
                gameContext.lightingOverride = &studioLight;
                gameContext.isSceneViewPass = true;

                animComp->RenderStudioPreviewPass(gameContext, actorManager, previewView, previewProj);

                gameContext.isSceneViewPass = savedSceneViewPass;
                gameContext.lightingOverride = savedLightingOverride;
                gameContext.shadowSystem = savedShadow;
                gameContext.actorManager = savedActorMgr;
            }

            m_animationRenderTarget.End(context);
        };

        // Execute Viewport Layout Passes (Dockable Multi-Viewport Graph)
        D3D11_VIEWPORT sceneVp = m_debugUI.GetSceneViewport(gameContext);
        D3D11_VIEWPORT gameVp  = m_debugUI.GetGameViewport(gameContext);
        D3D11_VIEWPORT particleVp = m_debugUI.GetParticleViewport(gameContext);
        D3D11_VIEWPORT animVp = m_debugUI.GetAnimationViewport(gameContext);

        bool shouldRenderScene = (layout != EditorViewportLayout::GameViewOnly && layout != EditorViewportLayout::UIViewOnly) ||
                                 (layout != EditorViewportLayout::UIViewOnly && m_debugUI.GetSceneContentSize().x > 10.0f && m_debugUI.GetSceneContentSize().y > 10.0f);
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
        const bool shouldRenderAnimation = (m_debugUI.GetAnimationContentSize().x > 10.0f && m_debugUI.GetAnimationContentSize().y > 10.0f);
        if (shouldRenderAnimation)
        {
            RenderAnimationViewPass(animVp);
        }

        // Re-bind backbuffer and pass offscreen SRVs to DebugUIManager
        context->OMSetRenderTargets(1, &rtv, dsv);
        context->RSSetViewports(1, &fullscreen);
        m_debugUI.SetViewportSRVs(
            m_sceneRenderTarget.GetShaderResourceView(),
            m_gameRenderTarget.GetShaderResourceView(),
            m_particleRenderTarget.GetShaderResourceView(),
            m_animationRenderTarget.GetShaderResourceView()
        );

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
        m_isMagnified = (m_debugUI.GetViewportLayout() == EditorViewportLayout::SceneViewOnly || m_debugUI.GetViewportLayout() == EditorViewportLayout::SplitSideBySide);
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

}

#endif
