#include "pch.h"
#if HEIN_WITH_EDITOR
#include "pch.h"
#include "DebugUIManager.h"
#include "Assets/AssetRegistry.h"
#include "Assets/PrefabAsset.h"
#include "Common/StringUtils.h"
#include "DebugingTools/AssetPickerWidget.h"
#include "DebugingTools/DebugCollisionRenderer.h"
#include "System/PhysicsSystem.h"
#include "ImGui/imgui_internal.h"
#include <Components/StaticModelComponent.h>
#include <Camera/ICameraMode.h>
#include "EditorUtils.h"
#include "Components/SocketComponent.h"
#include <Components/ColliderComponent/CapsuleColliderComponent.h>
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "ImGui/imgui.h"
#include "ImGui/imgui_stdlib.h"
#include <ImGui/ImGuizmo.h>
#include "Scene/WorldScene.h"
#include <fstream>
#include <Components/ColliderComponent/AABBColliderComponent.h>
#include <Components/ColliderComponent/SphereColliderComponent.h>
#include <Entities/ActorManager.h>
#include <Components/ColliderComponent/MeshColliderComponent.h>
#include <Factory/ComponentFactory.h>
#include <Components/UIComponent.h>
#include <Components/HudVisibility.h>
#include <Components/AnimatorComponent.h>
#include <Components/SkinnedModelComponent.h>
#include <Components/SocketAttachmentComponent.h>
#include <DebugingTools/IGizmoEditable.h>
#include <Windows.h>
#include <commdlg.h>
#include <filesystem>
#include <algorithm>
#include <queue>
#include <unordered_set>
#include <vector>
#include <Components/TransformComponent.h>
#include <Components/ParticleComponent.h>
#include <Components/PostProcessVolumeComponent.h>
#include <Components/LightComponent.h>
#include <System/PostProcessSystem.h>
#include <Camera/CameraController.h>
#include <Framework/MemoryProfiler.h>

namespace HEIN
{
	IGizmoEditable* g_ActiveGizmoTarget = nullptr;

	static float s_activeVpX = 0.0f;
	static float s_activeVpY = 0.0f;
	static float s_activeVpW = 0.0f;
	static float s_activeVpH = 0.0f;

	static IGizmoEditable* PickGizmoTargetForActor(Actor* actor, RightPanelMode mode)
	{
		if (!actor) return nullptr;
		if (auto* cam = actor->GetComponent<CameraController>()) return cam;

		IGizmoEditable* first2DGizmo = nullptr;
		actor->ForEachComponent<IComponent>([&](IComponent* comp)
		{
			if (!first2DGizmo)
			{
				if (auto* editable = dynamic_cast<IGizmoEditable*>(comp))
				{
					if (editable->Is2DGizmo())
					{
						first2DGizmo = editable;
					}
				}
			}
		});

		const bool isPureUiActor = (first2DGizmo != nullptr) &&
			!actor->GetComponent<SkinnedModelComponent>() &&
			!actor->GetComponent<StaticModelComponent>();

		if ((mode == RightPanelMode::UIStudio || isPureUiActor) && first2DGizmo != nullptr)
		{
			return first2DGizmo;
		}
		if (auto* trans = actor->GetComponent<TransformComponent>())
		{
			return trans;
		}
		return first2DGizmo;
	}

	static DirectX::SimpleMath::Vector3 ComputeSceneDropWorldPosition(
		const ImVec2& mouseScreenPos,
		const ImVec2& vpPos,
		const ImVec2& vpSize,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj,
		ActorManager& manager
	)
	{
		// Unproject viewport mouse coordinates into a world-space picking ray.
		const float ndcX = ((mouseScreenPos.x - vpPos.x) / std::max(1.0f, vpSize.x)) * 2.0f - 1.0f;
		const float ndcY = 1.0f - ((mouseScreenPos.y - vpPos.y) / std::max(1.0f, vpSize.y)) * 2.0f;
		const DirectX::SimpleMath::Matrix invViewProj = (view * proj).Invert();
		const DirectX::SimpleMath::Vector3 nearPt = DirectX::SimpleMath::Vector3::Transform(DirectX::SimpleMath::Vector3(ndcX, ndcY, 0.0f), invViewProj);
		const DirectX::SimpleMath::Vector3 farPt = DirectX::SimpleMath::Vector3::Transform(DirectX::SimpleMath::Vector3(ndcX, ndcY, 1.0f), invViewProj);
		DirectX::SimpleMath::Vector3 rayDir = farPt - nearPt;
		if (rayDir.LengthSquared() < 1e-6f) return DirectX::SimpleMath::Vector3::Zero;
		rayDir.Normalize();

		RaycastHit hit;
		if (PhysicsSystem::Raycast(manager, nearPt, rayDir, 500.0f, CollisionLayer::Layer_Environment | CollisionLayer::Layer_Ground | CollisionLayer::Layer_Default, hit))
		{
			return hit.point;
		}
		if (std::abs(rayDir.y) > 0.001f)
		{
			const float t = -nearPt.y / rayDir.y;
			if (t > 0.0f && t < 300.0f) return nearPt + rayDir * t;
		}
		return nearPt + rayDir * 15.0f;
	}

	static Actor* SpawnDroppedMeshActor(
		ActorManager& manager,
		GameContext& gameContext,
		const std::string& virtualPath,
		bool isSkinned,
		const DirectX::SimpleMath::Vector3& spawnPos
	)
	{
		const std::filesystem::path p = StringUtils::Utf8ToPath(virtualPath);
		const std::wstring baseName = p.stem().wstring();
		std::wstring uniqueName = baseName.empty() ? L"MeshActor" : baseName;
		int suffix = 1;
		while (manager.GetActorByName(uniqueName) != nullptr)
		{
			uniqueName = baseName + L"_" + std::to_wstring(suffix++);
		}

		Actor* actor = manager.CreateActor(uniqueName);
		if (!actor) return nullptr;

		auto* tr = actor->AddComponent<TransformComponent>();
		if (tr) tr->SetPosition(spawnPos);

		const std::wstring wModelPath = StringUtils::ToWString(virtualPath);
		const std::wstring wTexDir = p.parent_path().generic_wstring() + L"/";
		if (isSkinned)
		{
			auto* sk = actor->AddComponent<SkinnedModelComponent>();
			if (sk) sk->Initialize(gameContext, wModelPath.c_str(), wTexDir.c_str());
			actor->AddComponent<AnimatorComponent>();
		}
		else
		{
			auto* st = actor->AddComponent<StaticModelComponent>();
			if (st) st->Initialize(gameContext, wModelPath.c_str(), wTexDir.c_str());
		}

		actor->Start();
		manager.UpdateAllHierarchies();
		manager.InvalidateComponentCache();
		return actor;
	}

	DebugUIManager::~DebugUIManager()
	{
		m_contentBrowser.ReleaseGPUResources();
		g_ActiveGizmoTarget = nullptr;
		s_activeVpX = 0.0f;
		s_activeVpY = 0.0f;
		s_activeVpW = 0.0f;
		s_activeVpH = 0.0f;
	}

	void DebugUIManager::GetActiveViewportRect(float& outX, float& outY, float& outW, float& outH)
	{
		if (s_activeVpW > 10.0f && s_activeVpH > 10.0f)
		{
			outX = s_activeVpX;
			outY = s_activeVpY;
			outW = s_activeVpW;
			outH = s_activeVpH;
		}
		else
		{
			ImGuiIO& io = ImGui::GetIO();
			outX = 0.0f;
			outY = 0.0f;
			outW = (io.DisplaySize.x > 0.0f) ? io.DisplaySize.x : 1280.0f;
			outH = (io.DisplaySize.y > 0.0f) ? io.DisplaySize.y : 720.0f;
		}
	}

	void DebugUIManager::SetActiveViewportRect(float x, float y, float w, float h)
	{
		s_activeVpX = x;
		s_activeVpY = y;
		s_activeVpW = w;
		s_activeVpH = h;
	}

	static D3D11_VIEWPORT FitViewportToAspect(const D3D11_VIEWPORT& bounds, float targetAspect = 1280.0f / 720.0f)
	{
		if (bounds.Width <= 10.0f || bounds.Height <= 10.0f || targetAspect <= 0.0f)
		{
			return bounds;
		}

		float currentAspect = bounds.Width / bounds.Height;
		D3D11_VIEWPORT fitted = bounds;

		if (currentAspect > targetAspect)
		{
			// Bounds are wider than 16:9 -> pillarbox horizontally
			fitted.Width = std::floor(bounds.Height * targetAspect);
			fitted.TopLeftX = std::floor(bounds.TopLeftX + (bounds.Width - fitted.Width) * 0.5f);
		}
		else if (currentAspect < targetAspect)
		{
			// Bounds are taller than 16:9 -> letterbox vertically
			fitted.Height = std::floor(bounds.Width / targetAspect);
			fitted.TopLeftY = std::floor(bounds.TopLeftY + (bounds.Height - fitted.Height) * 0.5f);
		}

		return fitted;
	}

	D3D11_VIEWPORT DebugUIManager::GetCenterViewport(const GameContext& gameContext) const
	{
		D3D11_VIEWPORT fullVp = gameContext.deviceResources.GetScreenViewport();
		if (!m_isVisible)
		{
			return fullVp;
		}

		float screenW = fullVp.Width;
		float screenH = fullVp.Height;
		float hierarchyWidth = std::floor(screenW * 0.14f);
		float toolbarHeight = (m_toolbarHeight > 60.0f) ? m_toolbarHeight : 88.0f;
		float inspectorWidth = (m_inspectorWidth > 100.0f) ? m_inspectorWidth : std::floor(screenW * 0.24f);
		if (inspectorWidth > screenW - hierarchyWidth - 100.0f)
		{
			inspectorWidth = std::max(100.0f, screenW - hierarchyWidth - 100.0f);
		}

		D3D11_VIEWPORT vp = {};
		vp.TopLeftX = hierarchyWidth;
		vp.TopLeftY = toolbarHeight;
		vp.Width = std::max(100.0f, std::floor(screenW - hierarchyWidth - inspectorWidth));
		vp.Height = std::max(100.0f, std::floor(screenH - toolbarHeight));
		vp.MinDepth = 0.0f;
		vp.MaxDepth = 1.0f;
		return vp;
	}

	D3D11_VIEWPORT DebugUIManager::GetSceneViewport(const GameContext& gameContext) const
	{
		if (!m_isVisible)
		{
			return gameContext.deviceResources.GetScreenViewport();
		}
		if (m_sceneContentSize.x > 10.0f && m_sceneContentSize.y > 10.0f)
		{
			D3D11_VIEWPORT vp = {};
			vp.TopLeftX = 0.0f;
			vp.TopLeftY = 0.0f;
			vp.Width = std::floor(m_sceneContentSize.x);
			vp.Height = std::floor(m_sceneContentSize.y);
			vp.MinDepth = 0.0f;
			vp.MaxDepth = 1.0f;
			return vp;
		}
		return GetCenterViewport(gameContext);
	}

	D3D11_VIEWPORT DebugUIManager::GetGameViewport(const GameContext& gameContext) const
	{
		if (!m_isVisible)
		{
			return gameContext.deviceResources.GetScreenViewport();
		}
		if (m_gameContentSize.x > 10.0f && m_gameContentSize.y > 10.0f)
		{
			D3D11_VIEWPORT vp = {};
			vp.TopLeftX = 0.0f;
			vp.TopLeftY = 0.0f;
			vp.Width = std::floor(m_gameContentSize.x);
			vp.Height = std::floor(m_gameContentSize.y);
			vp.MinDepth = 0.0f;
			vp.MaxDepth = 1.0f;
			return vp;
		}
		return GetCenterViewport(gameContext);
	}

	D3D11_VIEWPORT DebugUIManager::GetParticleViewport(const GameContext& gameContext) const
	{
		if (m_particleContentSize.x > 10.0f && m_particleContentSize.y > 10.0f)
		{
			D3D11_VIEWPORT vp = {};
			vp.TopLeftX = 0.0f;
			vp.TopLeftY = 0.0f;
			vp.Width = std::floor(m_particleContentSize.x);
			vp.Height = std::floor(m_particleContentSize.y);
			vp.MinDepth = 0.0f;
			vp.MaxDepth = 1.0f;
			return vp;
		}
		return GetCenterViewport(gameContext);
	}

	D3D11_VIEWPORT DebugUIManager::GetAnimationViewport(const GameContext& gameContext) const
	{
		if (m_animationContentSize.x > 10.0f && m_animationContentSize.y > 10.0f)
		{
			D3D11_VIEWPORT vp = {};
			vp.TopLeftX = 0.0f;
			vp.TopLeftY = 0.0f;
			vp.Width = std::floor(m_animationContentSize.x);
			vp.Height = std::floor(m_animationContentSize.y);
			vp.MinDepth = 0.0f;
			vp.MaxDepth = 1.0f;
			return vp;
		}
		return GetCenterViewport(gameContext);
	}

	void DebugUIManager::FocusOnActor(HEIN::Actor* actor)
	{
		if (!actor || !m_debugCameraController) return;
		HEIN::TransformComponent* transform = actor->GetComponent<HEIN::TransformComponent>();
		if (!transform) return;

		DirectX::SimpleMath::Matrix worldMat = transform->GetWorldMatrix();
		DirectX::SimpleMath::Vector3 worldPos = worldMat.Translation();

		ICameraMode* currentMode = m_debugCameraController->GetCurrentCameraMode();
		if (currentMode && currentMode->GetType() == CameraType::Debug)
		{
			currentMode->SetTarget(worldPos);
		}
	}

	void DebugUIManager::Update(
		const GameContext& gameContext,
		HEIN::ActorManager& actorManager,
		const DirectX::SimpleMath::Matrix& view,
		const DirectX::SimpleMath::Matrix& proj,
		HEIN::CameraController* debugCameraController
	)
	{
		m_debugCameraController = debugCameraController;

		if (gameContext.keyboardTracker.pressed.F2)
		{
			EditorViewportLayout nextLayout;
			switch (m_viewportLayout)
			{
			case EditorViewportLayout::SceneViewOnly:
				nextLayout = EditorViewportLayout::GameViewOnly;
				break;
			case EditorViewportLayout::GameViewOnly:
				nextLayout = EditorViewportLayout::SplitSideBySide;
				break;
			case EditorViewportLayout::SplitSideBySide:
				nextLayout = EditorViewportLayout::UIViewOnly;
				break;
			case EditorViewportLayout::UIViewOnly:
			default:
				nextLayout = EditorViewportLayout::SceneViewOnly;
				break;
			}
			SetViewportLayout(nextLayout);
		}

		D3D11_VIEWPORT sceneVp = GetSceneViewport(gameContext);
		if (m_sceneContentSize.x > 10.0f && m_sceneContentSize.y > 10.0f)
		{
			SetActiveViewportRect(m_sceneContentPos.x, m_sceneContentPos.y, m_sceneContentSize.x, m_sceneContentSize.y);
		}

		if (!m_isVisible) return;

		// Clean up dangling selection if actor was destroyed elsewhere
		if (m_selectedActor != nullptr && !actorManager.HasActor(m_selectedActor->GetID()))
		{
			m_selectedActor = nullptr;
			g_ActiveGizmoTarget = nullptr;
		}
		else if (m_selectedActor != nullptr && g_ActiveGizmoTarget == nullptr)
		{
			g_ActiveGizmoTarget = PickGizmoTargetForActor(m_selectedActor, m_rightPanelMode);
		}

		// Sync preview HUD owner for Game View rendering of the currently selected character
		const_cast<GameContext&>(gameContext).previewHudActorID = (m_selectedActor != nullptr)
			? ResolveHudOwnerActorID(m_selectedActor, &actorManager)
			: 0u;

		bool isTyping = ImGui::GetIO().WantTextInput;

		// Delete shortcut key
		if (m_selectedActor != nullptr && !isTyping)
		{
			if (gameContext.keyboardTracker.pressed.Delete || ImGui::IsKeyPressed(ImGuiKey_Delete, false))
			{
				ActorID idToDelete = m_selectedActor->GetID();
				m_selectedActor = nullptr;
				g_ActiveGizmoTarget = nullptr;
				actorManager.DestroyID(idToDelete);
			}
		}

		// Frame / Focus selected actor (F)
		if (m_selectedActor != nullptr && !isTyping)
		{
			if (gameContext.keyboardTracker.pressed.F || ImGui::IsKeyPressed(ImGuiKey_F, false))
			{
				FocusOnActor(m_selectedActor);
			}
		}

		bool isShiftHeld = gameContext.keyboardState.LeftShift || gameContext.keyboardState.RightShift;

		if (isShiftHeld)
		{
			if (gameContext.keyboardTracker.pressed.W) m_currentGinzmoOperation = ImGuizmo::TRANSLATE;
			if (gameContext.keyboardTracker.pressed.E) m_currentGinzmoOperation = ImGuizmo::ROTATE;
			if (gameContext.keyboardTracker.pressed.R) m_currentGinzmoOperation = ImGuizmo::SCALE;
		}

		if (m_rightPanelMode == RightPanelMode::SceneTransition && !ImGui::GetIO().WantCaptureKeyboard)
		{
			if (gameContext.keyboardTracker.pressed.F5)
			{
				if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
				{
					SetViewportLayout(EditorViewportLayout::GameViewOnly);
				}
				if (gameContext.sceneManager)
				{
					gameContext.sceneManager->PreviewTransition(m_editorTransitionDesc);
				}
			}
			if (gameContext.keyboardTracker.pressed.Space)
			{
				if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
				{
					SetViewportLayout(EditorViewportLayout::GameViewOnly);
				}
				if (gameContext.sceneManager)
				{
					if (!gameContext.sceneManager->IsTransitioning())
					{
						gameContext.sceneManager->StartPausedPreview(m_editorTransitionDesc);
					}
					else
					{
						gameContext.sceneManager->ToggleTransitionPause();
					}
				}
			}
		}

		(void)view;
		(void)proj;
	}
	void DebugUIManager::SelectActor(HEIN::Actor* actor)
	{
		m_selectedActor = actor;
		if (actor == nullptr)
		{
			g_ActiveGizmoTarget = nullptr;
			return;
		}

		if (m_rightPanelMode == RightPanelMode::SceneTransition)
		{
			m_rightPanelMode = RightPanelMode::Inspector;
		}

		g_ActiveGizmoTarget = PickGizmoTargetForActor(actor, m_rightPanelMode);
	}

	void DebugUIManager::DrawActorTreeNode(
		HEIN::Actor* actor,
		HEIN::ActorManager& manager,
		GameContext& gameContext,
		HEIN::ActorID& actorToDelete
	)
	{
		if (actor == nullptr) return;

		const std::vector<ActorID>& children = actor->GetChildren();
		bool hasChildren = !children.empty();

		ImGuiTreeNodeFlags nodeFlags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
		if (m_selectedActor == actor)
		{
			nodeFlags |= ImGuiTreeNodeFlags_Selected;
		}

		if (!hasChildren)
		{
			nodeFlags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		}

		std::string narrowTag = StringUtils::ToString(actor->GetTag());

		ImGui::PushID(static_cast<int>(actor->GetID()));

		bool isVisible = actor->IsVisible();
		ImGui::PushStyleColor(ImGuiCol_Button, isVisible ? ImVec4(0.2f, 0.45f, 0.2f, 0.6f) : ImVec4(0.35f, 0.35f, 0.35f, 0.6f));
		ImGui::PushStyleColor(ImGuiCol_Text, isVisible ? ImVec4(0.9f, 0.9f, 0.9f, 1.0f) : ImVec4(0.5f, 0.5f, 0.5f, 0.7f));
		if (ImGui::SmallButton(isVisible ? "V" : "-"))
		{
			actor->SetVisible(!isVisible);
		}
		ImGui::PopStyleColor(2);
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip(isVisible ? "Visible (Click to hide)" : "Hidden (Click to show)");
		}
		ImGui::SameLine();

		if (!actor->IsVisible())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.55f, 0.55f, 0.7f));
		}

		bool nodeOpen = ImGui::TreeNodeEx((void*)(intptr_t)actor->GetID(), nodeFlags, "%s", narrowTag.c_str());

		if (!actor->IsVisible())
		{
			ImGui::PopStyleColor();
		}

		// Left-click to select
		// Left-click to select, Double-click to focus camera
		if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen())
		{
			SelectActor(actor);
		}
		if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
		{
			SelectActor(actor);
			FocusOnActor(actor);
		}

		// Drag and Drop Source (drag this actor)
		if (ImGui::BeginDragDropSource())
		{
			ActorID draggedID = actor->GetID();
			ImGui::SetDragDropPayload("HIERARCHY_ACTOR_NODE", &draggedID, sizeof(ActorID));
			ImGui::Text("Move %s", narrowTag.c_str());
			ImGui::EndDragDropSource();
		}

		// Drag and Drop Target (drop another actor onto this actor to parent it)
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("HIERARCHY_ACTOR_NODE"))
			{
				ActorID draggedID = *(const ActorID*)payload->Data;
				if (draggedID != actor->GetID())
				{
					manager.SetParent(draggedID, actor->GetID(), true);
				}
			}
			ImGui::EndDragDropTarget();
		}

		// Right-click context menu on the actor item
		if (ImGui::BeginPopupContextItem())
		{
			SelectActor(actor);

			if (ImGui::MenuItem("Create Child Empty"))
			{
				HEIN::Actor* childActor = manager.CreateActor(L"GameObject");
				childActor->AddComponent<HEIN::TransformComponent>();
				manager.SetParent(childActor->GetID(), actor->GetID(), false);
				childActor->Start();
				SelectActor(childActor);
			}

			if (actor->GetParentID() != INVALID_ACTOR_ID)
			{
				if (ImGui::MenuItem("Unparent (Set as Root)"))
				{
					manager.SetParent(actor->GetID(), INVALID_ACTOR_ID, true);
				}
			}

			ImGui::Separator();

			if (ImGui::MenuItem(actor->IsVisible() ? "Hide Actor" : "Show Actor"))
			{
				actor->SetVisible(!actor->IsVisible());
			}

			if (ImGui::MenuItem("Duplicate Actor", "Ctrl+D"))
			{
				HEIN::Actor* copy = manager.DuplicateActor(actor, gameContext);
				if (copy != nullptr)
				{
					SelectActor(copy);
				}
			}

			if (Actor* prefabRoot = manager.FindPrefabRoot(actor))
			{
				if (ImGui::MenuItem("Apply to Source Prefab"))
				{
					std::string err;
					if (manager.ApplyActorToSourcePrefab(prefabRoot, gameContext, &err))
					{
						m_contentBrowser.NotifyStatus("Applied overrides to " + prefabRoot->GetSourcePrefabPath());
					}
					else
					{
						m_contentBrowser.NotifyStatus("Prefab apply failed: " + err);
					}
				}
			}

			if (ImGui::MenuItem("Save As Prefab..."))
			{
				const std::string actorName = StringUtils::ToString(actor->GetTag());
				const std::string prefabPath = "Resources/Prefabs/" + (actorName.empty() ? "Actor" : actorName) + ".prefab.json";
				std::string err;
				if (manager.SaveActorAsPrefab(actor, gameContext, prefabPath, nullptr, &err))
				{
					m_contentBrowser.SetCurrentFolder("Resources/Prefabs");
					m_contentBrowser.NotifyStatus("Saved prefab: " + prefabPath);
				}
				else
				{
					m_contentBrowser.NotifyStatus("Prefab save failed: " + err);
				}
			}

			if (ImGui::MenuItem("Delete Actor"))
			{
				actorToDelete = actor->GetID();
			}

			ImGui::EndPopup();
		}

		// Recursively render children if open
		if (hasChildren && nodeOpen)
		{
			for (ActorID childID : children)
			{
				Actor* child = manager.GetActor(childID);
				if (child != nullptr)
				{
					DrawActorTreeNode(child, manager, gameContext, actorToDelete);
				}
			}
			ImGui::TreePop();
		}

		ImGui::PopID();
	}

	EditorAction DebugUIManager::Draw(
		GameContext& gameContext,
		HEIN::ActorManager& manager,
		const DirectX::SimpleMath::Matrix& sceneView,
		const DirectX::SimpleMath::Matrix& sceneProj,
		const DirectX::SimpleMath::Matrix& gameView,
		const DirectX::SimpleMath::Matrix& gameProj
	)
	{
		(void)gameView;
		(void)gameProj;
		HEIN::EditorAction currentAction = HEIN::EditorAction::None;

		if (!m_isVisible) return currentAction;

		if (m_toolbarStatusTimer > 0.0f)
		{
			const float toastDt = static_cast<float>(std::clamp(gameContext.timer.GetElapsedSeconds(), 0.0, 0.1));
			m_toolbarStatusTimer = std::max(0.0f, m_toolbarStatusTimer - ((toastDt > 0.0f) ? toastDt : 0.016f));
			if (m_toolbarStatusTimer <= 0.0f)
			{
				m_toolbarStatusMessage.clear();
			}
		}

		ImGuiIO& io = ImGui::GetIO();
		ImGuiViewport* mainVp = ImGui::GetMainViewport();
		ImVec2 mainPos = mainVp ? mainVp->WorkPos : ImVec2(0.0f, 0.0f);
		ImVec2 mainSize = mainVp ? mainVp->WorkSize : io.DisplaySize;
		float screenW = mainSize.x;
		float screenH = mainSize.y;
		float hierarchyWidth = m_isHierarchyFloating ? 0.0f : ((m_hierarchyWidth > 50.0f) ? m_hierarchyWidth : std::floor(screenW * 0.14f));
		float defaultToolbarH = 88.0f;
		float toolbarWidth = std::max(100.0f, screenW - hierarchyWidth);

		// -------------------------------------------------------------------------
		// MASTER DOCKSPACE (Connectable & Dockable Viewport Graph)
		// -------------------------------------------------------------------------
		ImGuiID dockspaceId = ImGui::GetID("EditorMainDockSpace");
		ImGuiDockNodeFlags dockspaceFlags = ImGuiDockNodeFlags_PassthruCentralNode;
		ImGuiDockNode* existingDockNode = ImGui::DockBuilderGetNode(dockspaceId);

		// Build default dock layout BEFORE DockSpaceOverViewport allocates an unsplit central node when no imgui.ini exists.
		if (m_resetLayoutRequested || existingDockNode == nullptr || existingDockNode->IsEmpty())
		{
			ImGui::DockBuilderRemoveNode(dockspaceId);
			ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
			ImGui::DockBuilderSetNodeSize(dockspaceId, mainVp->WorkSize);

			ImGuiID dockMain = dockspaceId;
			ImGuiID dockTop = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Up, 0.08f, nullptr, &dockMain);
			ImGuiID dockLeft = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left, 0.16f, nullptr, &dockMain);
			ImGuiID dockRight = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.25f, nullptr, &dockMain);
			ImGuiID dockBottom = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Down, 0.26f, nullptr, &dockMain);

			ImGuiID dockCenterLeft = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left, 0.5f, nullptr, &dockMain);

			ImGui::DockBuilderDockWindow("ToolBar", dockTop);
			ImGui::DockBuilderDockWindow("Hierarchy", dockLeft);
			ImGui::DockBuilderDockWindow("Inspector", dockRight);
			ImGui::DockBuilderDockWindow("Content Browser", dockBottom);
			ImGui::DockBuilderDockWindow("Scene View", dockCenterLeft);
			ImGui::DockBuilderDockWindow("Game View", dockMain);
			ImGui::DockBuilderDockWindow("Particle View", dockMain);
			ImGui::DockBuilderDockWindow("Animation View", dockMain);

			ImGui::DockBuilderFinish(dockspaceId);
		}
		ImGui::DockSpaceOverViewport(dockspaceId, mainVp, dockspaceFlags);

		ImGuiCond layoutCond = m_resetLayoutRequested ? ImGuiCond_Always : ImGuiCond_FirstUseEver;

		ImGui::SetNextWindowPos(ImVec2(mainPos.x + hierarchyWidth, mainPos.y), layoutCond);
		ImGui::SetNextWindowSize(ImVec2(toolbarWidth, defaultToolbarH), layoutCond);

		auto SameLineWrap = [](float nextItemEstimatedWidth)
		{
			ImGui::SameLine();
			if (ImGui::GetContentRegionAvail().x < nextItemEstimatedWidth)
			{
				ImGui::NewLine();
			}
		};

		ImGui::Begin("ToolBar", nullptr, ImGuiWindowFlags_NoCollapse);
		ImVec2 toolbarActualSize = ImGui::GetWindowSize();
		m_toolbarHeight = toolbarActualSize.y;
		m_isToolBarFloating = (mainVp != nullptr && ImGui::GetWindowViewport() != mainVp);
		if (ImGui::Button("[ > PLAY ]"))
		{
			currentAction = HEIN::EditorAction::PlayPressed;
		}
		SameLineWrap(85.0f);
		if (ImGui::Button("[ || PAUSE ]")) currentAction = HEIN::EditorAction::StopPressed;
		SameLineWrap(85.0f);

		// Reset Dock Layout Button
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.25f, 0.3f, 1.0f));
		if (ImGui::Button("[ Reset Layout ]"))
		{
			m_resetLayoutRequested = true;
		}
		ImGui::PopStyleColor();

		SameLineWrap(95.0f);
		if (ImGui::Button("Scene View"))
		{
			ImGui::SetWindowFocus("Scene View");
		}
		SameLineWrap(90.0f);
		if (ImGui::Button("Game View"))
		{
			ImGui::SetWindowFocus("Game View");
		}
		SameLineWrap(105.0f);
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.40f, 0.55f, 1.0f));
		if (ImGui::Button("Particle View"))
		{
			ImGui::SetWindowFocus("Particle View");
		}
		ImGui::PopStyleColor();
		SameLineWrap(115.0f);
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.50f, 0.45f, 1.0f));
		if (ImGui::Button("Animation View"))
		{
			ImGui::SetWindowFocus("Animation View");
		}
		ImGui::PopStyleColor();



		SameLineWrap(120.0f);
		if (m_rightPanelMode == RightPanelMode::SceneTransition)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.45f, 0.15f, 1.0f));
			if (ImGui::Button("INSPECTOR")) m_rightPanelMode = RightPanelMode::Inspector;
			ImGui::PopStyleColor();
		}
		else
		{
			if (ImGui::Button("SCENE CHANGER")) m_rightPanelMode = RightPanelMode::SceneTransition;
		}

		SameLineWrap(120.0f);
		if (m_rightPanelMode == RightPanelMode::PostProcessStudio)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.25f, 0.85f, 1.0f));
			if (ImGui::Button("COLOR STUDIO")) m_rightPanelMode = RightPanelMode::Inspector;
			ImGui::PopStyleColor();
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.18f, 0.52f, 1.0f));
			if (ImGui::Button("COLOR STUDIO")) m_rightPanelMode = RightPanelMode::PostProcessStudio;
			ImGui::PopStyleColor();
		}

		SameLineWrap(110.0f);
		if (m_rightPanelMode == RightPanelMode::UIStudio)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.65f, 0.55f, 1.0f));
			if (ImGui::Button("UI STUDIO")) m_rightPanelMode = RightPanelMode::Inspector;
			ImGui::PopStyleColor();
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.42f, 0.36f, 1.0f));
			if (ImGui::Button("UI STUDIO"))
			{
				m_rightPanelMode = RightPanelMode::UIStudio;
				if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
				{
					SetViewportLayout(EditorViewportLayout::UIViewOnly);
				}
				if (m_selectedActor != nullptr)
				{
					g_ActiveGizmoTarget = PickGizmoTargetForActor(m_selectedActor, m_rightPanelMode);
				}
			}
			ImGui::PopStyleColor();
		}

		SameLineWrap(140.0f);
		if (m_showProjectSettingsWindow)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.28f, 0.56f, 0.85f, 1.0f));
			if (ImGui::Button("PROJECT SETTINGS"))
			{
				m_showProjectSettingsWindow = false;
			}
			ImGui::PopStyleColor();
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.34f, 0.52f, 1.0f));
			if (ImGui::Button("PROJECT SETTINGS"))
			{
				m_showProjectSettingsWindow = true;
				RefreshProjectSettingsState(true);
			}
			ImGui::PopStyleColor();
		}

		// One-click isolated 2D UI Canvas View toggle (hides 3D world and shows only 2D UI + alignment grid).
		SameLineWrap(95.0f);
		if (m_viewportLayout == EditorViewportLayout::UIViewOnly)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.72f, 0.88f, 1.0f));
			if (ImGui::Button("UI VIEW [ON]"))
			{
				SetViewportLayout(m_lastNonUILayout);
			}
			ImGui::PopStyleColor();
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.34f, 0.48f, 1.0f));
			if (ImGui::Button("UI VIEW"))
			{
				SetViewportLayout(EditorViewportLayout::UIViewOnly);
			}
			ImGui::PopStyleColor();
		}

		// Pause / Pin Scene Transition directly from the ToolBar
		if (gameContext.sceneManager != nullptr)
		{
			bool isTransRunning = gameContext.sceneManager->IsTransitioning();
			bool isTransPaused  = gameContext.sceneManager->IsTransitionPaused();

			SameLineWrap(145.0f);
			if (isTransRunning && isTransPaused)
			{
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.90f, 0.55f, 0.10f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.00f, 0.65f, 0.20f, 1.0f));
				if (ImGui::Button("RESUME TRANSITION"))
				{
					gameContext.sceneManager->SetTransitionPaused(false);
				}
				ImGui::PopStyleColor(2);

				SameLineWrap(95.0f);
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.20f, 0.20f, 1.0f));
				if (ImGui::Button("HIDE TRANS"))
				{
					gameContext.sceneManager->StopTransitionPreview();
				}
				ImGui::PopStyleColor();
			}
			else
			{
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.50f, 0.65f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.35f, 0.62f, 0.80f, 1.0f));
				if (ImGui::Button("PAUSE TRANSITION"))
				{
					if (!m_hasLoadedEditorDesc)
					{
						m_editorTransitionDesc = gameContext.sceneManager->GetDefaultTransition();
						m_hasLoadedEditorDesc = true;
					}
					if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
					{
						SetViewportLayout(EditorViewportLayout::GameViewOnly);
					}
					if (!isTransRunning)
					{
						gameContext.sceneManager->StartPausedPreview(m_editorTransitionDesc);
					}
					else
					{
						gameContext.sceneManager->SetTransitionPaused(true);
					}
				}
				ImGui::PopStyleColor(2);
			}
		}

		SameLineWrap(95.0f);
		if (ImGui::Button("SAVE SCENE"))
		{
			currentAction = HEIN::EditorAction::SavePressed;
			m_toolbarStatusMessage = "Save Scene...";
			m_toolbarStatusTimer = 2.5f;
		}
		SameLineWrap(90.0f);
		if (ImGui::Button("AUTO SAVE"))
		{
			currentAction = HEIN::EditorAction::AutoSavePressed;
			m_toolbarStatusMessage = "Scene Saved!";
			m_toolbarStatusTimer = 3.0f;
		}
		SameLineWrap(95.0f);
		if (ImGui::Button("LOAD SCENE")) currentAction = HEIN::EditorAction::LoadPressed;
		SameLineWrap(95.0f);
		if (ImGui::Button("NEW SCENE")) currentAction = HEIN::EditorAction::NewScenePressed;
		if (m_toolbarStatusTimer > 0.0f && !m_toolbarStatusMessage.empty())
		{
			SameLineWrap(120.0f);
			ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.45f, 1.0f), "%s", m_toolbarStatusMessage.c_str());
		}

		ImGui::Separator();
		if (ImGui::Button("Create Empty Actor"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"GameObject");
			newActor->AddComponent<HEIN::TransformComponent>();
			newActor->Start();
			SelectActor(newActor);
		}
		SameLineWrap(95.0f);
		if (ImGui::Button("+ UI Canvas"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"UICanvas");
			newActor->AddComponent<HEIN::TransformComponent>();
			auto* ui = newActor->AddComponent<HEIN::UIComponent>();
			ui->AddGauge("Health", { 60.0f, 60.0f }, { 240.0f, 24.0f }, "Health");
			newActor->Start();
			SelectActor(newActor);
			g_ActiveGizmoTarget = ui;
		}
		SameLineWrap(90.0f);
		if (ImGui::Button("+ UI Button"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"UIButton");
			newActor->AddComponent<HEIN::TransformComponent>();
			auto* ui = newActor->AddComponent<HEIN::UIComponent>();
			ui->AddButton("Button", { 100.0f, 100.0f }, { 200.0f, 50.0f }, "Button");
			newActor->Start();
			SelectActor(newActor);
			g_ActiveGizmoTarget = ui;
		}
		SameLineWrap(90.0f);
		if (ImGui::Button("+ UI Image"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"UIImage");
			newActor->AddComponent<HEIN::TransformComponent>();
			auto* ui = newActor->AddComponent<HEIN::UIComponent>();
			ui->AddImage("Image", { 100.0f, 100.0f }, { 200.0f, 200.0f });
			newActor->Start();
			SelectActor(newActor);
			g_ActiveGizmoTarget = ui;
		}
		SameLineWrap(90.0f);
		if (ImGui::Button("+ UI Text"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"UIText");
			newActor->AddComponent<HEIN::TransformComponent>();
			auto* ui = newActor->AddComponent<HEIN::UIComponent>();
			ui->AddText("Text", { 100.0f, 100.0f }, "New Text Label", 1.5f);
			newActor->Start();
			SelectActor(newActor);
			g_ActiveGizmoTarget = ui;
		}
		SameLineWrap(80.0f);
		if (ImGui::Button("+ Camera"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"MainCamera");
			newActor->AddComponent<HEIN::TransformComponent>();
			auto* cam = newActor->AddComponent<HEIN::CameraController>();
			cam->SetPosition(DirectX::SimpleMath::Vector3(0.0f, 15.0f, -40.0f));
			newActor->Start();
			SelectActor(newActor);
			g_ActiveGizmoTarget = cam;
		}
		SameLineWrap(75.0f);
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.2f, 0.9f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.7f, 0.3f, 1.0f));
		if (ImGui::Button("+ Stage"))
		{
			currentAction = HEIN::EditorAction::CreateStagePressed;
		}
		ImGui::PopStyleColor(2);

		SameLineWrap(115.0f);
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.35f, 0.22f, 0.62f, 0.9f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.48f, 0.32f, 0.78f, 1.0f));
		if (ImGui::Button("+ PostProcess"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"PostProcessVolume");
			newActor->AddComponent<HEIN::TransformComponent>();
			auto* vol = newActor->AddComponent<HEIN::PostProcessVolumeComponent>();
			vol->SetIsGlobal(true);
			newActor->Start();
			SelectActor(newActor);
			m_rightPanelMode = RightPanelMode::Inspector;
		}
		ImGui::PopStyleColor(2);

		SameLineWrap(100.0f);
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.45f, 0.15f, 0.9f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.58f, 0.22f, 1.0f));
		if (ImGui::Button("+ Light Orb"))
		{
			HEIN::Actor* newActor = manager.CreateActor(L"LightOrb");
			newActor->AddComponent<HEIN::TransformComponent>();
			auto* light = newActor->AddComponent<HEIN::LightComponent>();
			light->SetLightType(HEIN::LightType::Point);
			light->SetShowBloomSphere(true);
			light->SetSphereRadius(0.5f);
			light->SetSphereEmissive(3.5f);
			light->SetRange(30.0f);
			light->SetIntensity(2.0f);
			light->SetColor(DirectX::SimpleMath::Vector4(1.0f, 0.85f, 0.65f, 1.0f)); // Warm lantern glow
			newActor->Start();
			SelectActor(newActor);
			m_rightPanelMode = RightPanelMode::Inspector;
		}
		ImGui::PopStyleColor(2);

		SameLineWrap(115.0f);
		ImGui::Checkbox("Show Colliders", &m_showColliders);
		if (gameContext.debugCollisionRenderer != nullptr)
		{
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::SmallButton("Colors##ColliderPalette"))
			{
				ImGui::OpenPopup("ColliderDebugPalettePopup");
			}
			if (ImGui::BeginPopup("ColliderDebugPalettePopup"))
			{
				ColliderDebugPalette& pal = gameContext.debugCollisionRenderer->GetDebugPalette();
				ImGui::TextDisabled("Collider Debug Colors");
				ImGui::Separator();
				ImGui::ColorEdit3("Active", &pal.activeColor.x);
				ImGui::ColorEdit3("Disabled (Off)", &pal.disabledColor.x);
				ImGui::ColorEdit3("Invincible (I-Frames)", &pal.invincibleColor.x);
				ImGui::ColorEdit3("Trigger", &pal.triggerColor.x);
				ImGui::ColorEdit3("Colliding", &pal.collidingColor.x);
				ImGui::ColorEdit3("Selected", &pal.selectedColor.x);
				if (ImGui::SmallButton("Reset Defaults"))
				{
					gameContext.debugCollisionRenderer->ResetDebugPalette();
				}
				ImGui::EndPopup();
			}
		}
		SameLineWrap(85.0f);
		ImGui::Checkbox("Show UI", &m_showUI);
		SameLineWrap(125.0f);
		ImGui::Checkbox("Frustum Culling", &gameContext.enableFrustumCulling);
		SameLineWrap(115.0f);
		if (ImGui::Checkbox("Uncapped FPS", &gameContext.uncappedFPS))
		{
			gameContext.deviceResources.SetUncappedFPS(gameContext.uncappedFPS);
		}
		SameLineWrap(90.0f);
		ImGui::Checkbox("Show FPS", &gameContext.showFPS);
		SameLineWrap(125.0f);
		ImGui::Checkbox("Perf Panel (F2)", &gameContext.showPerfWindow);
		SameLineWrap(130.0f);
		ImGui::Checkbox("Content Browser", &m_showContentBrowser);

		if (gameContext.showFPS)
		{
			const float fps = (io.Framerate > 0.0f) ? io.Framerate : static_cast<float>(gameContext.timer.GetFramesPerSecond());
			const float frameMs = (fps > 0.001f) ? (1000.0f / fps) : static_cast<float>(gameContext.timer.GetElapsedSeconds() * 1000.0);
			ImVec4 fpsColor = (fps >= 58.0f)
				? ImVec4(0.31f, 0.92f, 0.43f, 1.0f)
				: ((fps >= 30.0f) ? ImVec4(1.0f, 0.80f, 0.27f, 1.0f) : ImVec4(1.0f, 0.33f, 0.33f, 1.0f));

			SameLineWrap(210.0f);
			ImGui::TextColored(fpsColor, "FPS: %.1f (%.2f ms)", fps, frameMs);
		}

		if (gameContext.memoryProfiler != nullptr)
		{
			bool memProfiling = gameContext.memoryProfiler->IsEnabled();
			SameLineWrap(125.0f);
			if (ImGui::Checkbox("Memory Profiler", &memProfiling))
			{
				gameContext.memoryProfiler->SetEnabled(memProfiling);
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("Toggle CSV logging to memory_profile.csv and debug output");
			}

			if (memProfiling)
			{
				SameLineWrap(200.0f);
				ImGui::TextColored(
					ImVec4(0.35f, 0.75f, 1.0f, 1.0f),
					"RAM: %.1f MB (Peak: %.1f MB)",
					gameContext.memoryProfiler->GetWorkingSetMB(),
					gameContext.memoryProfiler->GetPeakWorkingSetMB()
				);
			}
		}

		if (m_selectedActor != nullptr)
		{
			SameLineWrap(115.0f);
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.85f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.65f, 0.95f, 1.0f));
			if (ImGui::Button("Duplicate Actor"))
			{
				HEIN::Actor* copy = manager.DuplicateActor(m_selectedActor, gameContext);
				if (copy != nullptr)
				{
					SelectActor(copy);
				}
			}
			ImGui::PopStyleColor(2);

			SameLineWrap(115.0f);
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.15f, 0.15f, 1.0f));
			if (ImGui::Button("Delete Selected"))
			{
				ActorID idToDelete = m_selectedActor->GetID();
				SelectActor(nullptr);
				manager.DestroyID(idToDelete);
			}
			ImGui::PopStyleColor();
		}
		ImGui::End();

		D3D11_VIEWPORT sceneVp = GetSceneViewport(gameContext);
		D3D11_VIEWPORT gameVp  = GetGameViewport(gameContext);

		// -------------------------------------------------------------------------
		// DRAW THE SCENE VIEW WINDOW (Connectable & Dockable)
		// -------------------------------------------------------------------------
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		if (ImGui::Begin("Scene View", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			ImVec2 contentPos = ImGui::GetCursorScreenPos();
			ImVec2 contentSize = ImGui::GetContentRegionAvail();

			if (contentSize.x > 10.0f && contentSize.y > 10.0f)
			{
				m_sceneContentSize = contentSize;
				m_sceneContentPos = contentPos;
				m_isSceneViewHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
				m_isSceneViewFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

				D3D11_VIEWPORT editorSceneVp = {};
				editorSceneVp.TopLeftX = contentPos.x;
				editorSceneVp.TopLeftY = contentPos.y;
				editorSceneVp.Width = contentSize.x;
				editorSceneVp.Height = contentSize.y;
				editorSceneVp.MinDepth = 0.0f;
				editorSceneVp.MaxDepth = 1.0f;
				const_cast<GameContext&>(gameContext).sceneViewport = editorSceneVp;
				const_cast<GameContext&>(gameContext).isSceneViewHovered = m_isSceneViewHovered;

				SetActiveViewportRect(contentPos.x, contentPos.y, contentSize.x, contentSize.y);

				if (m_sceneSRV != nullptr)
				{
					ImGui::Image(
						reinterpret_cast<ImTextureID>(m_sceneSRV),
						contentSize
					);
					if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || 
					    ImGui::IsItemClicked(ImGuiMouseButton_Right) || 
					    ImGui::IsItemClicked(ImGuiMouseButton_Middle))
					{
						ImGui::SetWindowFocus();
					}

					// Accept assets dragged from Content Browser directly into the 3D Scene View.
					if (ImGui::BeginDragDropTarget())
					{
						if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(HEIN_ASSET_DRAG_PAYLOAD))
						{
							if (payload->DataSize == sizeof(AssetDragPayload))
							{
								const auto* drag = static_cast<const AssetDragPayload*>(payload->Data);
								const DirectX::SimpleMath::Vector3 dropPos = ComputeSceneDropWorldPosition(
									ImGui::GetMousePos(), contentPos, contentSize, sceneView, sceneProj, manager);

								if (drag->type == AssetType::Prefab)
								{
									AssetRef ref{ drag->id, drag->virtualPath };
									if (Actor* spawned = manager.InstantiatePrefab(ref, gameContext, &dropPos))
									{
										SelectActor(spawned);
										m_contentBrowser.NotifyStatus(std::string("Spawned prefab: ") + drag->virtualPath);
									}
								}
								else if (drag->type == AssetType::StaticMesh)
								{
									if (Actor* spawned = SpawnDroppedMeshActor(manager, gameContext, drag->virtualPath, false, dropPos))
									{
										SelectActor(spawned);
										m_contentBrowser.NotifyStatus(std::string("Spawned static mesh: ") + drag->virtualPath);
									}
								}
								else if (drag->type == AssetType::SkinnedMesh)
								{
									if (Actor* spawned = SpawnDroppedMeshActor(manager, gameContext, drag->virtualPath, true, dropPos))
									{
										SelectActor(spawned);
										m_contentBrowser.NotifyStatus(std::string("Spawned skinned mesh: ") + drag->virtualPath);
									}
								}
								else if (drag->type == AssetType::Scene)
								{
									m_requestedSceneAssetPath = drag->virtualPath;
									currentAction = EditorAction::LoadSceneAssetRequested;
								}
							}
						}
						ImGui::EndDragDropTarget();
					}
				}

				// Scene View Top Strip Overlay
				ImDrawList* dl = ImGui::GetWindowDrawList();
				float bannerH = 24.0f;
				dl->AddRectFilled(contentPos, ImVec2(contentPos.x + contentSize.x, contentPos.y + bannerH), IM_COL32(18, 20, 24, 200));
				dl->AddText(ImVec2(contentPos.x + 8.0f, contentPos.y + 4.0f), IM_COL32(90, 180, 255, 255), "[ Scene View ]");

				if (m_selectedActor != nullptr)
				{
					ImVec2 btnPos = ImVec2(contentPos.x + 115.0f, contentPos.y + 2.0f);
					ImGui::SetCursorScreenPos(btnPos);
					if (ImGui::SmallButton("Focus (F)"))
					{
						FocusOnActor(m_selectedActor);
					}
				}

				const char* navHint = "RMB: Look | MMB: Pan | Scroll: Zoom | WASD: Fly";
				ImVec2 hintSize = ImGui::CalcTextSize(navHint);
				dl->AddText(ImVec2(contentPos.x + contentSize.x - hintSize.x - 10.0f, contentPos.y + 4.0f), IM_COL32(175, 175, 175, 210), navHint);

				if (gameContext.showFPS)
				{
					const float fps = (io.Framerate > 0.0f) ? io.Framerate : static_cast<float>(gameContext.timer.GetFramesPerSecond());
					const float frameMs = (fps > 0.001f) ? (1000.0f / fps) : static_cast<float>(gameContext.timer.GetElapsedSeconds() * 1000.0);
					const auto& ft = gameContext.frameTimings;
					char fpsBuf[256];
					char profBuf[320];
#if defined(_DEBUG)
					const char* cfgTag = " [DEBUG]";
#else
					const char* cfgTag = " [RELEASE]";
#endif
					snprintf(fpsBuf, sizeof(fpsBuf), "FPS: %.1f (%.2f ms)%s%s [%s | %s]",
						fps, frameMs,
						gameContext.uncappedFPS ? " [UNCAPPED]" : "",
						cfgTag,
						gameContext.deviceResources.GetAdapterName(),
						gameContext.deviceResources.IsTearingAllowed() ? "Tear:ON" : "Tear:OFF");
					snprintf(profBuf, sizeof(profBuf), "CPU Upd:%.2f Rnd:%.2f UI:%.2f Pres:%.2f | GPU Tot:%.2f (Sh:%.2f Z:%.2f 3D:%.2f PP:%.2f 2D:%.2f)",
						ft.updateMs, ft.sceneRenderMs, ft.imguiMs, ft.presentMs,
						ft.gpuTotalMs, ft.gpuShadowMs, ft.gpuDepthMs, ft.gpu3DMs, ft.gpuPostMs, ft.gpu2DMs);
					ImVec2 textSize = ImGui::CalcTextSize(fpsBuf);
					ImVec2 profSize = ImGui::CalcTextSize(profBuf);
					const float boxW = (textSize.x > profSize.x) ? textSize.x : profSize.x;
					const float boxH = textSize.y + profSize.y + 4.0f;
					ImVec2 badgePos(contentPos.x + 10.0f, contentPos.y + bannerH + 6.0f);
					dl->AddRectFilled(
						ImVec2(badgePos.x - 5.0f, badgePos.y - 3.0f),
						ImVec2(badgePos.x + boxW + 5.0f, badgePos.y + boxH + 3.0f),
						IM_COL32(15, 17, 22, 200),
						4.0f
					);
					ImU32 col = (fps >= 58.0f) ? IM_COL32(80, 235, 110, 255) : ((fps >= 30.0f) ? IM_COL32(255, 205, 70, 255) : IM_COL32(255, 85, 85, 255));
					dl->AddText(badgePos, col, fpsBuf);
					dl->AddText(ImVec2(badgePos.x, badgePos.y + textSize.y + 2.0f), IM_COL32(200, 215, 235, 240), profBuf);
				}

				// Draw 3D ImGuizmo inside Scene View window drawlist
				if (m_selectedActor != nullptr && g_ActiveGizmoTarget != nullptr && !g_ActiveGizmoTarget->Is2DGizmo())
				{
					ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
					ImGuizmo::SetRect(contentPos.x, contentPos.y, contentSize.x, contentSize.y);
					ImGuizmo::SetOrthographic(false);
					ImGuizmo::SetGizmoSizeClipSpace(0.2f);
					g_ActiveGizmoTarget->DrawGizmo(sceneView, sceneProj, m_currentGinzmoOperation, m_currentGinzmo);
				}
			}
		}
		ImGui::End();
		ImGui::PopStyleVar();

		// -------------------------------------------------------------------------
		// DRAW THE GAME VIEW WINDOW (Connectable & Dockable)
		// -------------------------------------------------------------------------
		if (m_focusGameViewNextFrame)
		{
			ImGui::SetNextWindowFocus();
			m_focusGameViewNextFrame = false;
		}
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		if (ImGui::Begin("Game View", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			ImVec2 contentPos = ImGui::GetCursorScreenPos();
			ImVec2 contentSize = ImGui::GetContentRegionAvail();

			if (contentSize.x > 10.0f && contentSize.y > 10.0f)
			{
				m_gameContentSize = contentSize;
				m_gameContentPos = contentPos;
				m_isGameViewHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
				m_isGameViewFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

				if (m_gameSRV != nullptr)
				{
					ImGui::Image(
						reinterpret_cast<ImTextureID>(m_gameSRV),
						contentSize
					);
				}

				// Isolated 2D UI Canvas grid, safe-area guides, and mode badge when UIViewOnly is active.
				if (m_viewportLayout == EditorViewportLayout::UIViewOnly)
				{
					ImDrawList* uiDl = ImGui::GetWindowDrawList();
					if (m_showUICanvasGrid)
					{
						const float stepX = contentSize.x / 20.0f; // 64px in 1280 reference canvas
						const float stepY = contentSize.y / 12.0f; // 60px in 720 reference canvas
						const ImU32 gridCol = IM_COL32(255, 255, 255, 20);
						const ImU32 centerCol = IM_COL32(90, 210, 255, 55);
						const ImU32 safeCol = IM_COL32(255, 210, 80, 75);
						for (int gx = 1; gx < 20; ++gx)
						{
							const float lx = contentPos.x + gx * stepX;
							uiDl->AddLine(ImVec2(lx, contentPos.y), ImVec2(lx, contentPos.y + contentSize.y), (gx == 10) ? centerCol : gridCol, (gx == 10) ? 1.5f : 1.0f);
						}
						for (int gy = 1; gy < 12; ++gy)
						{
							const float ly = contentPos.y + gy * stepY;
							uiDl->AddLine(ImVec2(contentPos.x, ly), ImVec2(contentPos.x + contentSize.x, ly), (gy == 6) ? centerCol : gridCol, (gy == 6) ? 1.5f : 1.0f);
						}
						// 90% title-safe guide box
						const float padX = contentSize.x * 0.05f;
						const float padY = contentSize.y * 0.05f;
						uiDl->AddRect(
							ImVec2(contentPos.x + padX, contentPos.y + padY),
							ImVec2(contentPos.x + contentSize.x - padX, contentPos.y + contentSize.y - padY),
							safeCol, 0.0f, 0, 1.0f
						);
					}
					const char* uiBadge = "UI CANVAS ONLY (1280x720) — Click any UI widget to edit";
					const ImVec2 bSz = ImGui::CalcTextSize(uiBadge);
					const ImVec2 bPos(contentPos.x + 10.0f, contentPos.y + contentSize.y - bSz.y - 10.0f);
					uiDl->AddRectFilled(ImVec2(bPos.x - 6.0f, bPos.y - 3.0f), ImVec2(bPos.x + bSz.x + 6.0f, bPos.y + bSz.y + 3.0f), IM_COL32(12, 24, 34, 215), 4.0f);
					uiDl->AddText(bPos, IM_COL32(95, 235, 255, 255), uiBadge);
				}

				if (gameContext.showFPS)
				{
					const float fps = (io.Framerate > 0.0f) ? io.Framerate : static_cast<float>(gameContext.timer.GetFramesPerSecond());
					const float frameMs = (fps > 0.001f) ? (1000.0f / fps) : static_cast<float>(gameContext.timer.GetElapsedSeconds() * 1000.0);
					const auto& ft = gameContext.frameTimings;
					char fpsBuf[256];
					char profBuf[320];
#if defined(_DEBUG)
					const char* cfgTag = " [DEBUG]";
#else
					const char* cfgTag = " [RELEASE]";
#endif
					snprintf(fpsBuf, sizeof(fpsBuf), "FPS: %.1f (%.2f ms)%s%s [%s | %s]",
						fps, frameMs,
						gameContext.uncappedFPS ? " [UNCAPPED]" : "",
						cfgTag,
						gameContext.deviceResources.GetAdapterName(),
						gameContext.deviceResources.IsTearingAllowed() ? "Tear:ON" : "Tear:OFF");
					snprintf(profBuf, sizeof(profBuf), "CPU Upd:%.2f Rnd:%.2f UI:%.2f Pres:%.2f | GPU Tot:%.2f (Sh:%.2f Z:%.2f 3D:%.2f PP:%.2f 2D:%.2f)",
						ft.updateMs, ft.sceneRenderMs, ft.imguiMs, ft.presentMs,
						ft.gpuTotalMs, ft.gpuShadowMs, ft.gpuDepthMs, ft.gpu3DMs, ft.gpuPostMs, ft.gpu2DMs);
					ImDrawList* gameDl = ImGui::GetWindowDrawList();
					ImVec2 textSize = ImGui::CalcTextSize(fpsBuf);
					ImVec2 profSize = ImGui::CalcTextSize(profBuf);
					const float boxW = (textSize.x > profSize.x) ? textSize.x : profSize.x;
					const float boxH = textSize.y + profSize.y + 4.0f;
					ImVec2 badgePos(contentPos.x + 10.0f, contentPos.y + 8.0f);
					gameDl->AddRectFilled(
						ImVec2(badgePos.x - 5.0f, badgePos.y - 3.0f),
						ImVec2(badgePos.x + boxW + 5.0f, badgePos.y + boxH + 3.0f),
						IM_COL32(15, 17, 22, 200),
						4.0f
					);
					ImU32 col = (fps >= 58.0f) ? IM_COL32(80, 235, 110, 255) : ((fps >= 30.0f) ? IM_COL32(255, 205, 70, 255) : IM_COL32(255, 85, 85, 255));
					gameDl->AddText(badgePos, col, fpsBuf);
					gameDl->AddText(ImVec2(badgePos.x, badgePos.y + textSize.y + 2.0f), IM_COL32(200, 215, 235, 240), profBuf);
				}

				bool playBtnHovered = false;
				if (gameContext.isEditorApplication && !gameContext.isGameViewFocused)
				{
					const char* hintText = "[ Fullscreen Play (F3) ]";
					ImVec2 textSize = ImGui::CalcTextSize(hintText);
					float textX = contentPos.x + (contentSize.x - textSize.x) * 0.5f;
					float textY = contentPos.y + 8.0f;
					ImGui::SetCursorScreenPos(ImVec2(textX - 10.0f, textY - 3.0f));
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.45f, 0.8f, 0.85f));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.25f, 0.6f, 0.95f, 1.0f));
					if (ImGui::Button(hintText, ImVec2(textSize.x + 20.0f, textSize.y + 6.0f)))
					{
						m_isVisible = false;
						currentAction = HEIN::EditorAction::PlayPressed;
					}
					playBtnHovered = ImGui::IsItemHovered();
					ImGui::PopStyleColor(2);
				}

				// Route 2D UI gizmos into the active Game View viewport
				if (m_selectedActor != nullptr && g_ActiveGizmoTarget != nullptr && g_ActiveGizmoTarget->Is2DGizmo())
				{
					SetActiveViewportRect(contentPos.x, contentPos.y, contentSize.x, contentSize.y);
					ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
					g_ActiveGizmoTarget->DrawGizmo(gameView, gameProj, m_currentGinzmoOperation, m_currentGinzmo);
				}

				// Click-to-select 2D HUD widgets inside Game View when authoring in UI Studio or UI-Only Canvas View
				if ((m_rightPanelMode == RightPanelMode::UIStudio || m_viewportLayout == EditorViewportLayout::UIViewOnly) &&
					!gameContext.isGameViewFocused &&
					m_isGameViewHovered &&
					!playBtnHovered &&
					!ImGuizmo::IsOver() &&
					!ImGuizmo::IsUsing() &&
					ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				{
					const float refX = (io.MousePos.x - contentPos.x) * (1280.0f / std::max(1.0f, contentSize.x));
					const float refY = (io.MousePos.y - contentPos.y) * (720.0f / std::max(1.0f, contentSize.y));

					std::vector<Actor*> candidates;
					std::unordered_set<ActorID> visited;
					if (m_selectedActor != nullptr)
					{
						const ActorID rootID = ResolveHudOwnerActorID(m_selectedActor, &manager);
						if (Actor* rootActor = manager.GetActor(rootID))
						{
							candidates.push_back(rootActor);
							visited.insert(rootID);
							for (size_t idx = 0; idx < candidates.size(); ++idx)
							{
								for (ActorID childID : candidates[idx]->GetChildren())
								{
									if (visited.insert(childID).second)
									{
										if (Actor* child = manager.GetActor(childID))
										{
											candidates.push_back(child);
										}
									}
								}
							}
						}
					}
					// In UI-Only view, allow picking any active/visible UI actor across the entire scene.
					if (m_viewportLayout == EditorViewportLayout::UIViewOnly)
					{
						for (const auto& pair : manager.GetAllActors())
						{
							Actor* act = pair.second.get();
							if (act && act->IsActive() && act->IsVisible() && visited.insert(act->GetID()).second)
							{
								candidates.push_back(act);
							}
						}
					}

					bool picked = false;
					for (Actor* cand : candidates)
					{
						if (picked) break;
						cand->ForEachComponent<IComponent>([&](IComponent* comp)
						{
							if (picked || !comp) return;
							if (auto* editable = dynamic_cast<IGizmoEditable*>(comp))
							{
								if (!editable->Is2DGizmo()) return;
								if (editable->HitTest2D(refX, refY))
								{
									SelectActor(cand);
									g_ActiveGizmoTarget = editable;
									picked = true;
								}
							}
						});
					}
				}
			}
		}
		ImGui::End();
		ImGui::PopStyleVar();

		// -------------------------------------------------------------------------
		// DRAW THE PARTICLE VIEW WINDOW (Connectable & Dockable)
		// -------------------------------------------------------------------------
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		if (ImGui::Begin("Particle View", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			ImVec2 availSize = ImGui::GetContentRegionAvail();
			if (availSize.x > 10.0f && availSize.y > 10.0f)
			{
				HEIN::Actor* selectedActor = m_selectedActor;
				HEIN::ParticleComponent* particleComp = selectedActor ? selectedActor->GetComponent<HEIN::ParticleComponent>() : nullptr;
				if (!particleComp && selectedActor)
				{
					for (HEIN::ActorID childID : selectedActor->GetChildren())
					{
						if (HEIN::Actor* child = manager.GetActor(childID))
						{
							particleComp = child->GetComponent<HEIN::ParticleComponent>();
							if (particleComp) break;
						}
					}
				}

				const bool showSplitInspector = (particleComp != nullptr && availSize.x >= 520.0f);
				const float viewportW = showSplitInspector ? std::floor(availSize.x * 0.62f) : availSize.x;

				ImGui::BeginChild(
					"ParticleStudioViewportPane",
					ImVec2(viewportW, availSize.y),
					false,
					ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse
				);
				{
					ImVec2 contentPos  = ImGui::GetCursorScreenPos();
					ImVec2 contentSize = ImGui::GetContentRegionAvail();
					if (contentSize.x > 10.0f && contentSize.y > 10.0f)
					{
						m_particleContentSize = contentSize;
						m_particleContentPos  = contentPos;

						if (m_particleSRV != nullptr)
						{
							ImGui::Image(
								reinterpret_cast<ImTextureID>(m_particleSRV),
								contentSize
							);
						}

						if (particleComp)
						{
							particleComp->DrawParticleViewportOverlayUI(gameContext, contentPos, contentSize);
						}
						else
						{
							ImDrawList* dl = ImGui::GetWindowDrawList();
							float bannerH = 26.0f;
							dl->AddRectFilled(contentPos, ImVec2(contentPos.x + contentSize.x, contentPos.y + bannerH), IM_COL32(16, 20, 26, 220));
							dl->AddText(ImVec2(contentPos.x + 10.0f, contentPos.y + 5.0f), IM_COL32(100, 215, 255, 255), "[ Particle Studio Viewport ]");

							const char* msg = "Select an Actor with a ParticleComponent to edit & preview VFX.";
							ImVec2 msgSize = ImGui::CalcTextSize(msg);
							ImVec2 msgPos(contentPos.x + (contentSize.x - msgSize.x) * 0.5f, contentPos.y + (contentSize.y - msgSize.y) * 0.5f);
							dl->AddText(msgPos, IM_COL32(180, 180, 180, 200), msg);
						}
					}
				}
				ImGui::EndChild();

				if (showSplitInspector)
				{
					ImGui::SameLine(0.0f, 2.0f);
					ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
					if (ImGui::BeginChild("ParticleStudioInspectorPane", ImVec2(0.0f, availSize.y), true))
					{
						particleComp->DrawParticleStudioEditorUI(gameContext);
					}
					ImGui::EndChild();
					ImGui::PopStyleVar();
				}
			}
		}
		ImGui::End();
		ImGui::PopStyleVar();

		// -------------------------------------------------------------------------
		// DRAW THE ANIMATION VIEW WINDOW (Connectable & Dockable Studio)
		// -------------------------------------------------------------------------
		m_animationContentSize = ImVec2(0.0f, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		if (ImGui::Begin("Animation View", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			const ImVec2 availSize = ImGui::GetContentRegionAvail();
			if (availSize.x > 10.0f && availSize.y > 10.0f)
			{
				HEIN::Actor* selectedActor = m_selectedActor;
				HEIN::AnimatorComponent* animComp = selectedActor ? selectedActor->GetComponent<HEIN::AnimatorComponent>() : nullptr;
				if (!animComp && selectedActor)
				{
					for (HEIN::ActorID childID : selectedActor->GetChildren())
					{
						if (HEIN::Actor* child = manager.GetActor(childID))
						{
							animComp = child->GetComponent<HEIN::AnimatorComponent>();
							if (animComp) break;
						}
					}
				}
				if (!animComp && selectedActor && selectedActor->GetParentID() != HEIN::INVALID_ACTOR_ID)
				{
					if (HEIN::Actor* parent = manager.GetActor(selectedActor->GetParentID()))
					{
						animComp = parent->GetComponent<HEIN::AnimatorComponent>();
					}
				}
				if (!animComp && selectedActor)
				{
					if (auto* attach = selectedActor->GetComponent<HEIN::SocketAttachmentComponent>())
					{
						if (attach->GetSocketOwnerActorID() != HEIN::INVALID_ACTOR_ID)
						{
							if (HEIN::Actor* ownerActor = manager.GetActor(attach->GetSocketOwnerActorID()))
							{
								animComp = ownerActor->GetComponent<HEIN::AnimatorComponent>();
							}
						}
					}
				}

				const bool showSplitInspector = (animComp != nullptr && availSize.x >= 520.0f);
				const float viewportW = showSplitInspector ? std::floor(availSize.x * 0.62f) : availSize.x;

				ImGui::BeginChild(
					"AnimationStudioViewportPane",
					ImVec2(viewportW, availSize.y),
					false,
					ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse
				);
				{
					const ImVec2 contentPos = ImGui::GetCursorScreenPos();
					const ImVec2 contentSize = ImGui::GetContentRegionAvail();
					if (contentSize.x > 10.0f && contentSize.y > 10.0f)
					{
						m_animationContentSize = contentSize;
						m_animationContentPos = contentPos;

						if (m_animationSRV != nullptr)
						{
							ImGui::Image(
								reinterpret_cast<ImTextureID>(m_animationSRV),
								contentSize
							);
						}

						if (animComp)
						{
							animComp->DrawAnimationViewportOverlayUI(gameContext, contentPos, contentSize);
						}
						else
						{
							ImDrawList* dl = ImGui::GetWindowDrawList();
							const float bannerH = 26.0f;
							dl->AddRectFilled(contentPos, ImVec2(contentPos.x + contentSize.x, contentPos.y + bannerH), IM_COL32(16, 20, 26, 220));
							dl->AddText(ImVec2(contentPos.x + 10.0f, contentPos.y + 5.0f), IM_COL32(115, 220, 255, 255), "[ Animation Studio Viewport ]");

							const char* msg = "Select an Actor with an AnimatorComponent to edit clips & stances.";
							const ImVec2 msgSize = ImGui::CalcTextSize(msg);
							const ImVec2 msgPos(contentPos.x + (contentSize.x - msgSize.x) * 0.5f, contentPos.y + (contentSize.y - msgSize.y) * 0.5f);
							dl->AddText(msgPos, IM_COL32(180, 180, 180, 200), msg);
						}
					}
				}
				ImGui::EndChild();

				if (showSplitInspector)
				{
					ImGui::SameLine(0.0f, 2.0f);
					ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
					if (ImGui::BeginChild("AnimationStudioInspectorPane", ImVec2(0.0f, availSize.y), true))
					{
						animComp->DrawAnimationStudioEditorUI(gameContext);
					}
					ImGui::EndChild();
					ImGui::PopStyleVar();
				}
			}
		}
		ImGui::End();
		ImGui::PopStyleVar();

		// -------------------------------------------------------------------------
		// DRAW THE INSPECTOR WINDOW (Dockable & Separated)
		// -------------------------------------------------------------------------
		float inspectorTopY = m_isToolBarFloating ? 0.0f : m_toolbarHeight;
		float inspectorHeight = std::max(100.0f, screenH - inspectorTopY);
		float maxInspectorWidth = std::max(200.0f, screenW - hierarchyWidth - 150.0f);
		float defaultInspectorW = (m_inspectorWidth > 100.0f && !m_isInspectorFloating) ? m_inspectorWidth : std::floor(screenW * 0.24f);

		ImGui::SetNextWindowSizeConstraints(ImVec2(180.0f, 100.0f), ImVec2(maxInspectorWidth, screenH));
		ImGui::SetNextWindowSize(ImVec2(defaultInspectorW, inspectorHeight), layoutCond);
		ImGui::SetNextWindowPos(ImVec2(mainPos.x + screenW, mainPos.y + inspectorTopY), layoutCond, ImVec2(1.0f, 0.0f));

		ImGui::Begin("Inspector", nullptr, ImGuiWindowFlags_NoCollapse);
		
		ImVec2 inspectorSize = ImGui::GetWindowSize();
		m_isInspectorFloating = (mainVp != nullptr && ImGui::GetWindowViewport() != mainVp);
		m_inspectorWidth = inspectorSize.x;

		// Mode Tabs: [ Inspector ]  [ UI Studio ]  [ Color ]  [ Trans ]
		float tabW = std::max(48.0f, (ImGui::GetContentRegionAvail().x - 12.0f) / 4.0f);
		if (m_rightPanelMode == RightPanelMode::Inspector)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.85f, 1.0f));
			ImGui::Button("Inspector", ImVec2(tabW, 26));
			ImGui::PopStyleColor();
		}
		else
		{
			if (ImGui::Button("Inspector", ImVec2(tabW, 26)))
			{
				m_rightPanelMode = RightPanelMode::Inspector;
			}
		}

		ImGui::SameLine();

		if (m_rightPanelMode == RightPanelMode::UIStudio)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.65f, 0.55f, 1.0f));
			ImGui::Button("UI Studio", ImVec2(tabW, 26));
			ImGui::PopStyleColor();
		}
		else
		{
			if (ImGui::Button("UI Studio", ImVec2(tabW, 26)))
			{
				m_rightPanelMode = RightPanelMode::UIStudio;
				if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
				{
					SetViewportLayout(EditorViewportLayout::SplitSideBySide);
				}
				if (m_selectedActor != nullptr)
				{
					g_ActiveGizmoTarget = PickGizmoTargetForActor(m_selectedActor, m_rightPanelMode);
				}
			}
		}

		ImGui::SameLine();

		if (m_rightPanelMode == RightPanelMode::PostProcessStudio)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.25f, 0.85f, 1.0f));
			ImGui::Button("Color", ImVec2(tabW, 26));
			ImGui::PopStyleColor();
		}
		else
		{
			if (ImGui::Button("Color", ImVec2(tabW, 26)))
			{
				m_rightPanelMode = RightPanelMode::PostProcessStudio;
			}
		}

		ImGui::SameLine();

		if (m_rightPanelMode == RightPanelMode::SceneTransition)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.45f, 0.15f, 1.0f));
			ImGui::Button("Transition", ImVec2(-1, 26));
			ImGui::PopStyleColor();
		}
		else
		{
			if (ImGui::Button("Transition", ImVec2(-1, 26)))
			{
				m_rightPanelMode = RightPanelMode::SceneTransition;
			}
		}

		ImGui::Separator();

		if (m_rightPanelMode == RightPanelMode::SceneTransition)
		{
			RenderSceneTransitionPanel(gameContext);
		}
		else if (m_rightPanelMode == RightPanelMode::UIStudio)
		{
			RenderUIStudioPanel(gameContext, manager);
		}
		else if (m_rightPanelMode == RightPanelMode::PostProcessStudio)
		{
			if (gameContext.postProcessSystem != nullptr)
			{
				gameContext.postProcessSystem->DrawStudioPanelGUI(gameContext, manager);
			}
			else
			{
				ImGui::TextDisabled("PostProcessSystem is not bound on GameContext.");
			}
		}
		else
		{
			// Ctrl+D shortcut to duplicate selected actor
			if (!ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
			{
				if (m_selectedActor != nullptr)
				{
					HEIN::Actor* copy = manager.DuplicateActor(m_selectedActor, gameContext);
					if (copy != nullptr)
					{
						SelectActor(copy);
					}
				}
			}

			if (m_selectedActor == nullptr || !manager.HasActor(m_selectedActor->GetID()))
			{
				m_selectedActor = nullptr;
				g_ActiveGizmoTarget = nullptr;
				ImGui::TextDisabled("No Actor Selected");
			}
			else
			{
				// Inspector Header: Duplicate & Delete buttons
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.85f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.65f, 0.95f, 1.0f));
				if (ImGui::Button("Duplicate Actor", ImVec2(ImGui::GetContentRegionAvail().x * 0.5f - 4.0f, 26)))
				{
					HEIN::Actor* copy = manager.DuplicateActor(m_selectedActor, gameContext);
					if (copy != nullptr)
					{
						SelectActor(copy);
					}
				}
				ImGui::PopStyleColor(2);

				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.15f, 0.15f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.25f, 0.25f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.55f, 0.05f, 0.05f, 1.0f));
				if (ImGui::Button("Delete", ImVec2(-1, 26)))
				{
					ActorID idToDelete = m_selectedActor->GetID();
					SelectActor(nullptr);
					manager.DestroyID(idToDelete);
				}
				ImGui::PopStyleColor(3);

				if (m_selectedActor != nullptr)
				{
					ImGui::Separator();

					bool isVis = m_selectedActor->IsVisible();
					if (ImGui::Checkbox("Visible", &isVis))
					{
						m_selectedActor->SetVisible(isVis);
					}
					ImGui::SameLine();
					bool isAct = m_selectedActor->IsActive();
					if (ImGui::Checkbox("Active", &isAct))
					{
						m_selectedActor->SetActive(isAct);
					}

					if (m_selectedActor)
					{
						if (Actor* prefabRoot = manager.FindPrefabRoot(m_selectedActor))
						{
							const std::string& prefabPath = prefabRoot->GetSourcePrefabPath();
							ImGui::TextColored(ImVec4(0.32f, 0.86f, 0.54f, 1.0f), "Prefab: %s", prefabPath.c_str());
							ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.34f, 1.0f));
							ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.66f, 0.42f, 1.0f));
							if (ImGui::Button("Apply to Prefab"))
							{
								// Writes live overrides straight to the source .prefab.json (works in Edit Mode and while paused in Play Mode).
								std::string err;
								if (manager.ApplyActorToSourcePrefab(prefabRoot, gameContext, &err))
								{
									m_contentBrowser.NotifyStatus("Applied overrides to " + prefabPath);
								}
								else
								{
									m_contentBrowser.NotifyStatus("Prefab apply failed: " + err);
								}
							}
							ImGui::PopStyleColor(2);
							if (prefabRoot != m_selectedActor)
							{
								ImGui::SameLine();
								if (ImGui::Button("Select Prefab Root"))
								{
									SelectActor(prefabRoot);
								}
							}
							ImGui::Separator();
						}
					}

					std::wstring wtag = m_selectedActor ? m_selectedActor->GetTag() : L"";
					std::string narrowTag(wtag.begin(), wtag.end());

					char nameBuffer[256];
					strncpy_s(nameBuffer, narrowTag.c_str(), sizeof(nameBuffer));
					if (m_selectedActor && ImGui::InputText("Actor Name", nameBuffer, sizeof(nameBuffer)))
					{
						std::string newTag(nameBuffer);
						std::wstring newWTag(newTag.begin(), newTag.end());
						m_selectedActor->SetTag(newWTag);
					}

					if (m_selectedActor)
					{
						const char* actorTypeNames[] = {
							"Default",
							"Player",
							"Enemy",
							"Items",
							"Enviroment",
							"Ghost"
						};
						int currentTypeIdx = static_cast<int>(m_selectedActor->GetActorType());
						if (currentTypeIdx < 0 || currentTypeIdx >= IM_ARRAYSIZE(actorTypeNames))
						{
							currentTypeIdx = 0;
						}

						if (ImGui::Combo("Actor Type", &currentTypeIdx, actorTypeNames, IM_ARRAYSIZE(actorTypeNames)))
						{
							m_selectedActor->SetActorType(static_cast<HEIN::ActorType>(currentTypeIdx));
						}
					}

					ImGui::Separator();

					// Draw gizmo mode toggles
					if (ImGui::RadioButton("Local", m_currentGinzmo == ImGuizmo::LOCAL)) m_currentGinzmo = ImGuizmo::LOCAL;
					ImGui::SameLine();
					if (ImGui::RadioButton("World", m_currentGinzmo == ImGuizmo::WORLD)) m_currentGinzmo = ImGuizmo::WORLD;

					ImGui::Separator();

					if (m_selectedActor)
					{
						ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.45f, 0.7f, 1.0f));
						if (ImGui::Button("[ Focus Camera (F) ]", ImVec2(-1.0f, 26.0f)))
						{
							FocusOnActor(m_selectedActor);
						}
						ImGui::PopStyleColor();
						ImGui::Separator();
						m_selectedActor->DrawInspector(gameContext);
					}

					ImGui::Separator();

					// Add Component UI
					std::vector<std::string> componentNames = HEIN::ComponentFactory::GetRegisteredComponentNames();
					if (componentNames.empty())
					{
						HEIN::ComponentFactory::Initialize();
						componentNames = HEIN::ComponentFactory::GetRegisteredComponentNames();
					}

					if (m_selectedActor && ImGui::BeginCombo("Add Component", "Select Component..."))
					{
						for (const std::string& compName : componentNames)
						{
							if (ImGui::Selectable(compName.c_str()))
							{
								HEIN::IComponent* newComp = HEIN::ComponentFactory::CreateComponent(compName, m_selectedActor, &manager);
								if (newComp)
								{
									newComp->Start();
								}
							}
						}
						ImGui::EndCombo();
					}
				}
			}
		} // end if (m_rightPanelMode == RightPanelMode::SceneTransition) ... else

		// ImGuizmo handles are rendered directly inside Scene View window above

		ImGui::End();

		// -------------------------------------------------------------------------
		// INTERACTIVE DRAG HANDLES FOR PAUSED TRANSITION UI TEXT & LOADING BAR
		// -------------------------------------------------------------------------
		if (gameContext.sceneManager &&
		    gameContext.sceneManager->IsTransitioning() &&
		    gameContext.sceneManager->IsTransitionPaused() &&
		    m_viewportLayout != EditorViewportLayout::SceneViewOnly)
		{
			if (!m_hasLoadedEditorDesc)
			{
				m_editorTransitionDesc = gameContext.sceneManager->GetDefaultTransition();
				m_hasLoadedEditorDesc = true;
			}

			ImDrawList* fg = ImGui::GetForegroundDrawList();
			if (fg && gameVp.Width > 50.0f && gameVp.Height > 50.0f)
			{
				float uiScale = std::min(gameVp.Width / 1280.0f, gameVp.Height / 720.0f);

				// Compute Tip UI Text Box in screen space inside gameVp
				float tipScreenX = gameVp.TopLeftX + m_editorTransitionDesc.tipNormalizedPos.x * gameVp.Width;
				float tipScreenY = gameVp.TopLeftY + m_editorTransitionDesc.tipNormalizedPos.y * gameVp.Height;
				float minOffX = std::min(m_editorTransitionDesc.tipTitleOffset.x, m_editorTransitionDesc.tipDescOffset.x) * uiScale;
				float minOffY = std::min(m_editorTransitionDesc.tipTitleOffset.y, m_editorTransitionDesc.tipDescOffset.y) * uiScale;
				float maxOffX = std::max(m_editorTransitionDesc.tipTitleOffset.x, m_editorTransitionDesc.tipDescOffset.x) * uiScale;
				float maxOffY = std::max(m_editorTransitionDesc.tipTitleOffset.y, m_editorTransitionDesc.tipDescOffset.y) * uiScale;
				ImVec2 tipMin(tipScreenX + minOffX - 6.0f, tipScreenY + minOffY - 6.0f);
				ImVec2 tipMax(tipScreenX + maxOffX + 420.0f * uiScale, tipScreenY + maxOffY + 54.0f * uiScale);

				// Compute Loading Bar Box in screen space inside gameVp
				float barScreenX = gameVp.TopLeftX + m_editorTransitionDesc.barNormalizedPos.x * gameVp.Width;
				float barScreenY = gameVp.TopLeftY + m_editorTransitionDesc.barNormalizedPos.y * gameVp.Height;
				float barLen = m_editorTransitionDesc.barLength * uiScale;
				ImVec2 barMin(barScreenX - 10.0f, barScreenY - 18.0f * uiScale);
				ImVec2 barMax(barScreenX + barLen + 10.0f, barScreenY + 18.0f * uiScale);
				if (m_editorTransitionDesc.barOrientation == LoadingBarOrientation::Horizontal_RightToLeft)
				{
					barMin.x = barScreenX - barLen - 10.0f;
					barMax.x = barScreenX + 10.0f;
				}
				else if (m_editorTransitionDesc.barOrientation == LoadingBarOrientation::Center_Horizontal)
				{
					barMin.x = barScreenX - barLen * 0.5f - 10.0f;
					barMax.x = barScreenX + barLen * 0.5f + 10.0f;
				}

				ImVec2 mousePos = io.MousePos;
				bool overTip = m_editorTransitionDesc.showTips &&
				               (mousePos.x >= tipMin.x && mousePos.x <= tipMax.x && mousePos.y >= tipMin.y && mousePos.y <= tipMax.y);
				bool overBar = m_editorTransitionDesc.showLoadingBar &&
				               (mousePos.x >= barMin.x && mousePos.x <= barMax.x && mousePos.y >= barMin.y && mousePos.y <= barMax.y);

				if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
				{
					m_draggingTransitionElement = 0;
				}
				else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive() && !ImGuizmo::IsUsing())
				{
					if (overTip)
					{
						m_draggingTransitionElement = 1;
					}
					else if (overBar)
					{
						m_draggingTransitionElement = 2;
					}
				}

				if (m_draggingTransitionElement == 1 && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
				{
					m_editorTransitionDesc.tipNormalizedPos.x = std::clamp(m_editorTransitionDesc.tipNormalizedPos.x + io.MouseDelta.x / gameVp.Width, 0.0f, 0.95f);
					m_editorTransitionDesc.tipNormalizedPos.y = std::clamp(m_editorTransitionDesc.tipNormalizedPos.y + io.MouseDelta.y / gameVp.Height, 0.0f, 0.95f);
					gameContext.sceneManager->UpdateActiveTransitionDesc(m_editorTransitionDesc);
				}
				else if (m_draggingTransitionElement == 2 && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
				{
					m_editorTransitionDesc.barNormalizedPos.x = std::clamp(m_editorTransitionDesc.barNormalizedPos.x + io.MouseDelta.x / gameVp.Width, 0.0f, 0.98f);
					m_editorTransitionDesc.barNormalizedPos.y = std::clamp(m_editorTransitionDesc.barNormalizedPos.y + io.MouseDelta.y / gameVp.Height, 0.0f, 0.98f);
					gameContext.sceneManager->UpdateActiveTransitionDesc(m_editorTransitionDesc);
				}

				if (m_editorTransitionDesc.showTips)
				{
					ImU32 col = (m_draggingTransitionElement == 1 || overTip) ? IM_COL32(80, 220, 255, 230) : IM_COL32(80, 200, 255, 130);
					fg->AddRect(tipMin, tipMax, col, 4.0f, 0, 1.5f);
					fg->AddText(ImVec2(tipMin.x + 4.0f, tipMin.y - 16.0f), col, "[Drag UI Tip Text]");
				}

				if (m_editorTransitionDesc.showLoadingBar)
				{
					ImU32 col = (m_draggingTransitionElement == 2 || overBar) ? IM_COL32(255, 210, 80, 230) : IM_COL32(255, 195, 70, 130);
					fg->AddRect(barMin, barMax, col, 4.0f, 0, 1.5f);
					fg->AddText(ImVec2(barMin.x + 4.0f, barMin.y - 16.0f), col, "[Drag Loading Bar]");
				}
			}
		}
		else
		{
			m_draggingTransitionElement = 0;
		}

		// DRAW THE HIERARCHY WINDOW
		// The Scene Hierarchy provides a visual tree-view of the Actor parent-child graph.
		// It supports drag-and-drop parenting, context menu spawning, and selection tracking.
		// Reorganising the hierarchy here directly alters the execution order of CascadeTransforms.
		ImGui::SetNextWindowPos(mainPos, layoutCond);
		ImGui::SetNextWindowSize(ImVec2(hierarchyWidth, screenH), layoutCond);
		ImGui::Begin("Hierarchy", nullptr, ImGuiWindowFlags_NoCollapse);

		ImVec2 hierActualSize = ImGui::GetWindowSize();
		m_hierarchyWidth = hierActualSize.x;
		m_isHierarchyFloating = (mainVp != nullptr && ImGui::GetWindowViewport() != mainVp);

		// Context menu on empty window area
		if (ImGui::BeginPopupContextWindow(nullptr, ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
		{
			if (ImGui::MenuItem("Create Empty Actor"))
			{
				HEIN::Actor* newActor = manager.CreateActor(L"GameObject");
				newActor->AddComponent<HEIN::TransformComponent>();
				newActor->Start();
				SelectActor(newActor);
			}
			ImGui::EndPopup();
		}

		ActorID actorToDelete = INVALID_ACTOR_ID;

		// Collect and draw only root actors (parent == INVALID_ACTOR_ID)
		std::vector<HEIN::Actor*> rootActors;
		for (const auto& pair : manager.GetAllActors())
		{
			if (pair.second->GetParentID() == HEIN::INVALID_ACTOR_ID)
			{
				rootActors.push_back(pair.second.get());
			}
		}

		for (HEIN::Actor* rootActor : rootActors)
		{
			DrawActorTreeNode(rootActor, manager, gameContext, actorToDelete);
		}

		// Drag and drop target onto empty space in hierarchy window to unparent to root level
		ImVec2 avail = ImGui::GetContentRegionAvail();
		if (avail.y > 10.0f)
		{
			ImGui::Dummy(avail);
			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("HIERARCHY_ACTOR_NODE"))
				{
					ActorID draggedID = *(const ActorID*)payload->Data;
					manager.SetParent(draggedID, HEIN::INVALID_ACTOR_ID, true);
				}
				ImGui::EndDragDropTarget();
			}
		}

		if (actorToDelete != INVALID_ACTOR_ID)
		{
			if (m_selectedActor && m_selectedActor->GetID() == actorToDelete)
			{
				SelectActor(nullptr);
			}
			manager.DestroyID(actorToDelete);
		}

		ImGui::End();

		if (m_viewportLayout == EditorViewportLayout::SplitSideBySide)
		{
			ImDrawList* fg = ImGui::GetForegroundDrawList();
			if (fg)
			{
				// Subtle vertical divider line between Scene View and Game View
				fg->AddLine(
					ImVec2(gameVp.TopLeftX, sceneVp.TopLeftY),
					ImVec2(gameVp.TopLeftX, sceneVp.TopLeftY + sceneVp.Height),
					IM_COL32(35, 35, 35, 255), 2.0f
				);

				// Left: [ Scene View ] badge
				fg->AddRectFilled(
					ImVec2(sceneVp.TopLeftX + 8.0f, sceneVp.TopLeftY + 8.0f),
					ImVec2(sceneVp.TopLeftX + 106.0f, sceneVp.TopLeftY + 28.0f),
					IM_COL32(20, 20, 20, 200), 4.0f
				);
				fg->AddText(
					ImVec2(sceneVp.TopLeftX + 16.0f, sceneVp.TopLeftY + 11.0f),
					IM_COL32(90, 180, 255, 255), "Scene View"
				);

				// Right: [ Game View ] badge
				fg->AddRectFilled(
					ImVec2(gameVp.TopLeftX + 8.0f, gameVp.TopLeftY + 8.0f),
					ImVec2(gameVp.TopLeftX + 106.0f, gameVp.TopLeftY + 28.0f),
					IM_COL32(20, 20, 20, 200), 4.0f
				);
				fg->AddText(
					ImVec2(gameVp.TopLeftX + 16.0f, gameVp.TopLeftY + 11.0f),
					IM_COL32(100, 220, 130, 255), "Game View"
				);
			}
		}

		// Trigger quick scene save from Ctrl+S shortcut or any studio panel request.
		if (!io.WantTextInput && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false))
		{
			if (currentAction == HEIN::EditorAction::None)
			{
				currentAction = HEIN::EditorAction::AutoSavePressed;
			}
			m_toolbarStatusMessage = "Scene Saved (Ctrl+S)!";
			m_toolbarStatusTimer = 3.0f;
		}
		if (gameContext.requestQuickSaveScene)
		{
			gameContext.requestQuickSaveScene = false;
			if (currentAction == HEIN::EditorAction::None)
			{
				currentAction = HEIN::EditorAction::AutoSavePressed;
			}
			m_toolbarStatusMessage = "Scene Saved!";
			m_toolbarStatusTimer = 3.0f;
		}

		if (m_showContentBrowser)
		{
			const ContentBrowserAction cbAction = m_contentBrowser.Draw(gameContext, manager, m_selectedActor, &m_showContentBrowser);
			if (cbAction.kind != ContentBrowserAction::Kind::None)
			{
				DirectX::SimpleMath::Vector3 defaultSpawn = DirectX::SimpleMath::Vector3::Zero;
				if (m_debugCameraController != nullptr)
				{
					const DirectX::SimpleMath::Vector3 camFwd = DirectX::SimpleMath::Vector3::Transform(
						DirectX::SimpleMath::Vector3::Forward, m_debugCameraController->GetRotation());
					defaultSpawn = m_debugCameraController->GetPosition() + camFwd * 12.0f;
					defaultSpawn.y = 0.0f;
				}

				if (cbAction.kind == ContentBrowserAction::Kind::InstantiatePrefab)
				{
					AssetRef ref{ cbAction.assetID, cbAction.virtualPath };
					if (Actor* spawned = manager.InstantiatePrefab(ref, gameContext, &defaultSpawn))
					{
						SelectActor(spawned);
						m_contentBrowser.NotifyStatus("Instantiated prefab: " + cbAction.virtualPath);
					}
				}
				else if (cbAction.kind == ContentBrowserAction::Kind::InstantiateStaticMesh)
				{
					if (Actor* spawned = SpawnDroppedMeshActor(manager, gameContext, cbAction.virtualPath, false, defaultSpawn))
					{
						SelectActor(spawned);
						m_contentBrowser.NotifyStatus("Spawned mesh: " + cbAction.virtualPath);
					}
				}
				else if (cbAction.kind == ContentBrowserAction::Kind::InstantiateSkinnedMesh)
				{
					if (Actor* spawned = SpawnDroppedMeshActor(manager, gameContext, cbAction.virtualPath, true, defaultSpawn))
					{
						SelectActor(spawned);
						m_contentBrowser.NotifyStatus("Spawned skinned mesh: " + cbAction.virtualPath);
					}
				}
				else if (cbAction.kind == ContentBrowserAction::Kind::OpenScene)
				{
					m_requestedSceneAssetPath = cbAction.virtualPath;
					currentAction = EditorAction::LoadSceneAssetRequested;
				}
			}
		}

		if (m_showProjectSettingsWindow)
		{
			RenderProjectSettingsWindow(gameContext);
		}

		m_resetLayoutRequested = false;
		return currentAction;
	}

	void DebugUIManager::RefreshProjectSettingsState(bool reloadConfig)
	{
		namespace fs = std::filesystem;
		if (reloadConfig)
		{
			const ProjectConfig cfg = WorldScene::LoadProjectConfig();
			m_projectNameBuf = cfg.projectName;
			m_startupSceneBuf = cfg.startupScene;
			m_editorStartupSceneBuf = cfg.editorStartupScene;
			m_scenesDirectoryBuf = cfg.scenesDirectory.empty() ? "Resources/Data" : cfg.scenesDirectory;
			m_projectConfigLoaded = true;
		}

		m_discoveredSceneNames.clear();
		std::vector<fs::path> searchDirs;
		const std::string scanDir = m_scenesDirectoryBuf.empty() ? "Resources/Data" : m_scenesDirectoryBuf;
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			const fs::path resolved = registry->ResolveDiskPath(scanDir);
			if (!resolved.empty())
			{
				searchDirs.push_back(resolved);
			}
		}
		searchDirs.push_back(StringUtils::Utf8ToPath(scanDir));

		std::unordered_set<std::string> seenNames;
		std::error_code ec;
		for (const fs::path& dir : searchDirs)
		{
			if (dir.empty() || !fs::exists(dir, ec) || !fs::is_directory(dir, ec))
			{
				continue;
			}
			for (const fs::directory_entry& entry : fs::directory_iterator(dir, ec))
			{
				if (!entry.is_regular_file(ec))
				{
					continue;
				}
				const fs::path& filePath = entry.path();
				if (filePath.extension() != L".json")
				{
					continue;
				}
				const std::string fileName = StringUtils::PathToUtf8(filePath.filename());
				if (fileName == "ProjectConfig.json" ||
					fileName == "AssetRegistry.json" ||
					fileName == "SceneTransition.json" ||
					fileName.ends_with("AutoSave.json"))
				{
					continue;
				}

				std::ifstream file(filePath);
				if (!file.is_open())
				{
					continue;
				}
				try
				{
					nlohmann::json parsed;
					file >> parsed;
					if (parsed.is_object() && parsed.contains("Actors"))
					{
						const std::string sceneName = StringUtils::PathToUtf8(filePath.stem());
						if (seenNames.insert(sceneName).second)
						{
							m_discoveredSceneNames.push_back(sceneName);
						}
					}
				}
				catch (...)
				{
				}
			}
		}
		std::sort(m_discoveredSceneNames.begin(), m_discoveredSceneNames.end());
	}

	void DebugUIManager::RenderProjectSettingsWindow(GameContext& gameContext)
	{
		const float dt = static_cast<float>(gameContext.timer.GetElapsedSeconds());
		if (m_projectSettingsStatusTimer > 0.0f)
		{
			m_projectSettingsStatusTimer = std::max(0.0f, m_projectSettingsStatusTimer - dt);
			if (m_projectSettingsStatusTimer <= 0.0f)
			{
				m_projectSettingsStatus.clear();
			}
		}

		if (!m_projectConfigLoaded)
		{
			RefreshProjectSettingsState(true);
		}

		ImGui::SetNextWindowSize(ImVec2(480.0f, 320.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Project Settings", &m_showProjectSettingsWindow))
		{
			ImGui::End();
			return;
		}

		ImGui::TextDisabled("Configure boot scenes saved to Resources/Data/ProjectConfig.json");
		ImGui::Separator();

		ImGui::InputText("Project Name", &m_projectNameBuf);
		ImGui::InputText("Scenes Directory", &m_scenesDirectoryBuf);
		ImGui::SameLine();
		if (ImGui::SmallButton("Refresh Scenes"))
		{
			RefreshProjectSettingsState(false);
		}

		ImGui::Spacing();
		if (m_discoveredSceneNames.empty())
		{
			ImGui::InputText("Startup Scene (Game)", &m_startupSceneBuf);
			ImGui::InputText("Editor Startup Scene", &m_editorStartupSceneBuf);
		}
		else
		{
			const char* startupPreview = m_startupSceneBuf.empty() ? "<Select Scene>" : m_startupSceneBuf.c_str();
			if (ImGui::BeginCombo("Startup Scene (Game)", startupPreview))
			{
				for (const std::string& sceneName : m_discoveredSceneNames)
				{
					const bool selected = (m_startupSceneBuf == sceneName);
					if (ImGui::Selectable(sceneName.c_str(), selected))
					{
						m_startupSceneBuf = sceneName;
					}
					if (selected)
					{
						ImGui::SetItemDefaultFocus();
					}
				}
				ImGui::EndCombo();
			}

			const char* editorPreview = m_editorStartupSceneBuf.empty()
				? "(Same as Startup Scene)"
				: m_editorStartupSceneBuf.c_str();
			if (ImGui::BeginCombo("Editor Startup Scene", editorPreview))
			{
				const bool sameSelected = m_editorStartupSceneBuf.empty();
				if (ImGui::Selectable("(Same as Startup Scene)", sameSelected))
				{
					m_editorStartupSceneBuf.clear();
				}
				if (sameSelected)
				{
					ImGui::SetItemDefaultFocus();
				}
				for (const std::string& sceneName : m_discoveredSceneNames)
				{
					const bool selected = (m_editorStartupSceneBuf == sceneName);
					if (ImGui::Selectable(sceneName.c_str(), selected))
					{
						m_editorStartupSceneBuf = sceneName;
					}
					if (selected)
					{
						ImGui::SetItemDefaultFocus();
					}
				}
				ImGui::EndCombo();
			}
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.30f, 1.0f));
		if (ImGui::Button("Save ProjectConfig.json"))
		{
			ProjectConfig cfg;
			cfg.projectName = m_projectNameBuf;
			cfg.startupScene = m_startupSceneBuf;
			cfg.editorStartupScene = m_editorStartupSceneBuf;
			cfg.scenesDirectory = m_scenesDirectoryBuf.empty() ? "Resources/Data" : m_scenesDirectoryBuf;
			if (WorldScene::SaveProjectConfig(cfg))
			{
				m_projectSettingsStatus = "Saved ProjectConfig.json";
				m_projectSettingsStatusTimer = 3.0f;
			}
			else
			{
				m_projectSettingsStatus = "Failed to write ProjectConfig.json";
				m_projectSettingsStatusTimer = 4.0f;
			}
		}
		ImGui::PopStyleColor();

		if (gameContext.sceneManager)
		{
			if (!m_startupSceneBuf.empty())
			{
				ImGui::SameLine();
				if (ImGui::Button("Open Startup Scene"))
				{
					gameContext.sceneManager->LoadScene(m_startupSceneBuf);
				}
			}
			const std::string& effectiveEditor = m_editorStartupSceneBuf.empty() ? m_startupSceneBuf : m_editorStartupSceneBuf;
			if (!effectiveEditor.empty())
			{
				ImGui::SameLine();
				if (ImGui::Button("Open Editor Scene"))
				{
					gameContext.sceneManager->LoadScene(effectiveEditor);
				}
			}
		}

		if (m_projectSettingsStatusTimer > 0.0f && !m_projectSettingsStatus.empty())
		{
			ImGui::Spacing();
			ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.45f, 1.0f), "%s", m_projectSettingsStatus.c_str());
		}

		ImGui::End();
	}

	void DebugUIManager::RenderSceneTransitionPanel(GameContext& gameContext)
	{
		if (!gameContext.sceneManager)
		{
			ImGui::TextDisabled("SceneManager not available in GameContext.");
			return;
		}

		if (!m_hasLoadedEditorDesc)
		{
			m_editorTransitionDesc = gameContext.sceneManager->GetDefaultTransition();
			m_hasLoadedEditorDesc = true;
		}

		float dt = static_cast<float>(gameContext.timer.GetElapsedSeconds());
		if (m_transitionStatusTimer > 0.0f)
		{
			m_transitionStatusTimer -= dt;
			if (m_transitionStatusTimer <= 0.0f)
			{
				m_transitionStatusMessage.clear();
			}
		}

		ImGui::TextColored(ImVec4(0.95f, 0.65f, 0.2f, 1.0f), "Scene Transition Asset Settings");
		ImGui::TextDisabled("Configure full-screen fade, tint, hold, and UI text placement.");
		ImGui::Separator();

		// -------------------------------------------------------------------------
		// PAUSE & UI TEXT PLACEMENT CONTROLS (Top-level quick access)
		// -------------------------------------------------------------------------
		bool isTransRunning = gameContext.sceneManager->IsTransitioning();
		bool isTransPaused  = gameContext.sceneManager->IsTransitionPaused();

		if (isTransRunning && isTransPaused)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.90f, 0.55f, 0.10f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.00f, 0.65f, 0.20f, 1.0f));
			if (ImGui::Button("PAUSED - Click to Resume (Space)", ImVec2(-1, 32)))
			{
				gameContext.sceneManager->SetTransitionPaused(false);
			}
			ImGui::PopStyleColor(2);
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.55f, 0.78f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.28f, 0.65f, 0.90f, 1.0f));
			if (ImGui::Button("Pause / Pin Transition to Place UI Text (Space)", ImVec2(-1, 32)))
			{
				if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
				{
					SetViewportLayout(EditorViewportLayout::GameViewOnly);
				}
				if (!isTransRunning)
				{
					gameContext.sceneManager->StartPausedPreview(m_editorTransitionDesc);
				}
				else
				{
					gameContext.sceneManager->SetTransitionPaused(true);
				}
			}
			ImGui::PopStyleColor(2);
		}

		if (ImGui::Button("Play Full Preview (F5)", ImVec2(ImGui::GetContentRegionAvail().x * 0.62f - 2.0f, 26)))
		{
			if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
			{
				SetViewportLayout(EditorViewportLayout::GameViewOnly);
			}
			gameContext.sceneManager->PreviewTransition(m_editorTransitionDesc);
		}
		ImGui::SameLine();
		if (ImGui::Button("Hide / Stop", ImVec2(-1, 26)))
		{
			gameContext.sceneManager->StopTransitionPreview();
		}

		// Live Scrubbers & Quick UI Text Placement Sliders while Transition is Active/Paused
		if (gameContext.sceneManager->IsTransitioning())
		{
			ImGui::PushID("LiveTransitionPlacement");
			ImGui::Spacing();
			ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f), "Live UI Text & Bar Placement (Drag in Game View or Slide):");

			float alpha = gameContext.sceneManager->GetTransitionAlpha();
			if (ImGui::SliderFloat("Overlay Alpha", &alpha, 0.0f, 1.0f, "%.2f"))
			{
				gameContext.sceneManager->SetTransitionPaused(true);
				gameContext.sceneManager->SetTransitionAlpha(alpha);
			}

			float progress = gameContext.sceneManager->GetLoadingProgress();
			if (ImGui::SliderFloat("Bar Progress", &progress, 0.0f, 1.0f, "%.2f"))
			{
				gameContext.sceneManager->SetTransitionPaused(true);
				gameContext.sceneManager->SetLoadingProgress(progress);
			}

			ImGui::SliderFloat2("UI Tip Anchor Pos (X,Y)", &m_editorTransitionDesc.tipNormalizedPos.x, 0.0f, 1.0f, "%.3f");
			ImGui::DragFloat2("Tip Name Offset (X,Y)##LiveTipTitleOffset", &m_editorTransitionDesc.tipTitleOffset.x, 1.0f, -600.0f, 600.0f, "%.0f px");
			ImGui::DragFloat2("Tip Explain Offset (X,Y)##LiveTipDescOffset", &m_editorTransitionDesc.tipDescOffset.x, 1.0f, -600.0f, 600.0f, "%.0f px");
			ImGui::SliderFloat2("Loading Bar Pos (X,Y)", &m_editorTransitionDesc.barNormalizedPos.x, 0.0f, 1.0f, "%.3f");

			if (!m_editorTransitionDesc.tips.empty())
			{
				size_t tipIdx = gameContext.sceneManager->GetActiveTipIndex() % m_editorTransitionDesc.tips.size();
				if (ImGui::Button("< Prev Tip"))
				{
					size_t nextIdx = (tipIdx == 0) ? (m_editorTransitionDesc.tips.size() - 1) : (tipIdx - 1);
					gameContext.sceneManager->SetActiveTipIndex(nextIdx);
				}
				ImGui::SameLine();
				if (ImGui::Button("Next Tip >"))
				{
					size_t nextIdx = (tipIdx + 1) % m_editorTransitionDesc.tips.size();
					gameContext.sceneManager->SetActiveTipIndex(nextIdx);
				}
				ImGui::SameLine();
				ImGui::TextDisabled("Tip #%d: %s", static_cast<int>(tipIdx + 1), m_editorTransitionDesc.tips[tipIdx].title.c_str());
			}
			ImGui::PopID();
		}

		ImGui::Separator();

		// Transition Style Selector
		if (m_editorTransitionDesc.texturePath.empty())
		{
			m_transitionStyleIndex = 0; // Solid Color Fade
		}
		else if (m_editorTransitionDesc.columns <= 1 && m_editorTransitionDesc.rows <= 1 && m_editorTransitionDesc.totalFrames <= 1)
		{
			m_transitionStyleIndex = 1; // Static Image (.dds)
		}
		else
		{
			m_transitionStyleIndex = 2; // Animated Video Flipbook (.dds Sprite Sheet)
		}

		ImGui::Text("Transition Style:");
		if (ImGui::RadioButton("Solid Color Fade", &m_transitionStyleIndex, 0))
		{
			m_editorTransitionDesc.texturePath = L"";
		}
		ImGui::SameLine();
		if (ImGui::RadioButton("Static Image", &m_transitionStyleIndex, 1))
		{
			m_editorTransitionDesc.columns = 1;
			m_editorTransitionDesc.rows = 1;
			m_editorTransitionDesc.totalFrames = 1;
		}
		ImGui::SameLine();
		if (ImGui::RadioButton("Flipbook Sheet", &m_transitionStyleIndex, 2))
		{
			if (m_editorTransitionDesc.columns <= 1) m_editorTransitionDesc.columns = 4;
			if (m_editorTransitionDesc.rows <= 1) m_editorTransitionDesc.rows = 4;
			if (m_editorTransitionDesc.totalFrames <= 1) m_editorTransitionDesc.totalFrames = 16;
		}

		ImGui::Separator();

		// Texture Asset Picker (shown for styles 1 and 2)
		if (m_transitionStyleIndex > 0)
		{
			AssetPickerWidget::DrawAssetSlotW("Transition Texture", m_editorTransitionDesc.texturePath, AssetType::Texture, gameContext);
			if (ImGui::Button("Clear to Solid Fade"))
			{
				m_editorTransitionDesc.texturePath = L"";
				m_transitionStyleIndex = 0;
			}

			ImGui::Separator();
		}

		// Timing Controls
		ImGui::Text("Transition Timings:");
		ImGui::DragFloat("Fade Out Duration", &m_editorTransitionDesc.fadeOutDuration, 0.05f, 0.05f, 5.0f, "%.2fs");
		if (ImGui::DragFloat("Min Loading Hold Duration", &m_editorTransitionDesc.minLoadingHoldDuration, 0.05f, 0.1f, 10.0f, "%.2fs"))
		{
			m_editorTransitionDesc.holdDuration = m_editorTransitionDesc.minLoadingHoldDuration;
		}
		ImGui::DragFloat("Fade In Duration", &m_editorTransitionDesc.fadeInDuration, 0.05f, 0.05f, 5.0f, "%.2fs");

		ImGui::Separator();

		// Color Picker
		ImGui::Text("Color & Tint:");
		ImGui::ColorEdit4("Tint / Fade Color", &m_editorTransitionDesc.tintColor.x);

		ImGui::Separator();

		// Flipbook / Video Settings (shown when Flipbook mode is active)
		if (m_transitionStyleIndex == 2 || ImGui::CollapsingHeader("Flipbook / Video Settings"))
		{
			ImGui::DragInt("Columns", &m_editorTransitionDesc.columns, 1, 1, 32);
			ImGui::DragInt("Rows", &m_editorTransitionDesc.rows, 1, 1, 32);
			ImGui::DragInt("Total Frames", &m_editorTransitionDesc.totalFrames, 1, 1, 1024);
			ImGui::DragFloat("Playback FPS", &m_editorTransitionDesc.fps, 0.5f, 1.0f, 120.0f, "%.1f FPS");
			ImGui::Checkbox("Loop Animation", &m_editorTransitionDesc.loopAnimation);
			ImGui::Separator();
		}

		// Versatile Elden Ring Loading Bar Controls
		if (ImGui::CollapsingHeader("Loading Bar Settings", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Show Loading Bar", &m_editorTransitionDesc.showLoadingBar);

			if (m_editorTransitionDesc.showLoadingBar)
			{
				// Orientation combo
				const char* orientationNames[] = {
					"Horizontal (Left -> Right)",
					"Horizontal (Right -> Left)",
					"Vertical (Bottom -> Top)",
					"Vertical (Top -> Bottom)",
					"Center Horizontal",
					"Center Vertical"
				};
				int currentOri = static_cast<int>(m_editorTransitionDesc.barOrientation);
				if (ImGui::Combo("Orientation", &currentOri, orientationNames, IM_ARRAYSIZE(orientationNames)))
				{
					m_editorTransitionDesc.barOrientation = static_cast<LoadingBarOrientation>(currentOri);
				}

				// Style combo
				const char* styleNames[] = {
					"Thin Line & Sliding Needle",
					"Solid Fill",
					"Segmented",
					"Custom Textured"
				};
				int currentStyle = static_cast<int>(m_editorTransitionDesc.barStyle);
				if (ImGui::Combo("Bar Style", &currentStyle, styleNames, IM_ARRAYSIZE(styleNames)))
				{
					m_editorTransitionDesc.barStyle = static_cast<LoadingBarStyle>(currentStyle);
				}

				ImGui::SliderFloat2("Screen Anchor (0..1)", &m_editorTransitionDesc.barNormalizedPos.x, 0.0f, 1.0f, "%.3f");
				ImGui::DragFloat("Bar Length", &m_editorTransitionDesc.barLength, 1.0f, 50.0f, 1600.0f, "%.0f px");
				ImGui::DragFloat("Bar Thickness", &m_editorTransitionDesc.barThickness, 0.5f, 1.0f, 60.0f, "%.1f px");

				ImGui::Checkbox("Show End-Caps", &m_editorTransitionDesc.showEndCaps);
				if (m_editorTransitionDesc.showEndCaps)
				{
					ImGui::SameLine();
					ImGui::SetNextItemWidth(100);
					ImGui::DragFloat("Length##CapLen", &m_editorTransitionDesc.endCapLength, 0.5f, 2.0f, 60.0f, "%.0f px");
					ImGui::SameLine();
					ImGui::SetNextItemWidth(80);
					ImGui::DragFloat("Thick##CapThick", &m_editorTransitionDesc.endCapThickness, 0.5f, 1.0f, 20.0f, "%.1f px");
				}

				ImGui::Checkbox("Show Needle", &m_editorTransitionDesc.showNeedle);
				if (m_editorTransitionDesc.showNeedle)
				{
					ImGui::SameLine();
					ImGui::SetNextItemWidth(100);
					ImGui::DragFloat("Length##NeedleLen", &m_editorTransitionDesc.needleLength, 0.5f, 2.0f, 80.0f, "%.0f px");
					ImGui::SameLine();
					ImGui::SetNextItemWidth(80);
					ImGui::DragFloat("Thick##NeedleThick", &m_editorTransitionDesc.needleThickness, 0.5f, 1.0f, 20.0f, "%.1f px");
					ImGui::DragFloat("Needle Pulse Speed", &m_editorTransitionDesc.needlePulseSpeed, 0.1f, 0.0f, 20.0f, "%.1f");
				}

				if (m_editorTransitionDesc.barStyle == LoadingBarStyle::Segmented)
				{
					ImGui::DragInt("Segment Count", &m_editorTransitionDesc.segmentCount, 1, 2, 60);
				}

				ImGui::Checkbox("Show Percentage Readout", &m_editorTransitionDesc.showPercentageText);
				if (m_editorTransitionDesc.showPercentageText)
				{
					ImGui::SameLine();
					ImGui::DragFloat("Percentage Font Size", &m_editorTransitionDesc.percentageFontSize, 0.05f, 0.2f, 3.0f, "%.2fx");
				}

				ImGui::ColorEdit4("Track Color", &m_editorTransitionDesc.barTrackColor.x);
				ImGui::ColorEdit4("Fill Color", &m_editorTransitionDesc.barFillColor.x);
				ImGui::ColorEdit4("Needle Color", &m_editorTransitionDesc.barNeedleColor.x);

				if (m_editorTransitionDesc.barStyle == LoadingBarStyle::CustomTextured ||
					ImGui::TreeNode("Custom Bar Textures (.dds)"))
				{
					auto DrawTexPicker = [&](const char* label, std::wstring& targetPath)
					{
						std::string s = StringUtils::ToString(targetPath);
						char buf[512] = {};
						strcpy_s(buf, sizeof(buf), s.c_str());
						ImGui::Text("%s:", label);
						if (ImGui::InputText((std::string("##Input") + label).c_str(), buf, sizeof(buf)))
						{
							targetPath = StringUtils::ToWString(buf);
						}
						ImGui::SameLine();
						if (ImGui::Button((std::string("Browse##") + label).c_str()))
						{
							OPENFILENAMEW ofn = {};
							wchar_t szFile[MAX_PATH] = {};
							ofn.lStructSize = sizeof(ofn);
							ofn.hwndOwner = nullptr;
							ofn.lpstrFile = szFile;
							ofn.nMaxFile = sizeof(szFile) / sizeof(wchar_t);
							ofn.lpstrFilter = L"DDS Textures (*.dds)\0*.dds\0All Files (*.*)\0*.*\0";
							ofn.nFilterIndex = 1;
							ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

							if (GetOpenFileNameW(&ofn))
							{
								std::filesystem::path p(szFile);
								std::wstring ws = p.lexically_normal().wstring();
								size_t pos = ws.find(L"Resources");
								if (pos != std::wstring::npos) ws = ws.substr(pos);
								for (wchar_t& c : ws) if (c == L'\\') c = L'/';
								targetPath = ws;
							}
						}
						ImGui::SameLine();
						if (ImGui::Button((std::string("Clear##") + label).c_str()))
						{
							targetPath = L"";
						}
					};

					DrawTexPicker("Bar Track Texture", m_editorTransitionDesc.barTrackTexturePath);
					DrawTexPicker("Bar Fill Texture", m_editorTransitionDesc.barFillTexturePath);
					DrawTexPicker("Bar Needle Texture", m_editorTransitionDesc.barNeedleTexturePath);

					if (m_editorTransitionDesc.barStyle != LoadingBarStyle::CustomTextured)
					{
						ImGui::TreePop();
					}
				}
			}
			ImGui::Separator();
		}

		// Lore / Gameplay Tips Controls
		if (ImGui::CollapsingHeader("Lore & Gameplay Tips Cycler", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Show Gameplay Tips", &m_editorTransitionDesc.showTips);
			if (m_editorTransitionDesc.showTips)
			{
				ImGui::SliderFloat2("Tips Anchor (0..1)", &m_editorTransitionDesc.tipNormalizedPos.x, 0.0f, 1.0f, "%.3f");
				ImGui::DragFloat2("Tip Name Offset (X,Y)##ConfigTipTitleOffset", &m_editorTransitionDesc.tipTitleOffset.x, 1.0f, -600.0f, 600.0f, "%.0f px");
				ImGui::DragFloat2("Tip Explain Offset (X,Y)##ConfigTipDescOffset", &m_editorTransitionDesc.tipDescOffset.x, 1.0f, -600.0f, 600.0f, "%.0f px");
				ImGui::ColorEdit4("Tip Name Color", &m_editorTransitionDesc.tipTitleColor.x);
				ImGui::ColorEdit4("Tip Explain Color", &m_editorTransitionDesc.tipDescColor.x);

				ImGui::Checkbox("Show Divider Line", &m_editorTransitionDesc.showTipLine);
				if (m_editorTransitionDesc.showTipLine)
				{
					ImGui::DragFloat2("Line Offset (X,Y)", &m_editorTransitionDesc.tipLineOffset.x, 1.0f, -600.0f, 600.0f, "%.0f px");
					ImGui::DragFloat("Line Length", &m_editorTransitionDesc.tipLineLength, 1.0f, 10.0f, 1200.0f, "%.0f px");
					ImGui::DragFloat("Line Thickness", &m_editorTransitionDesc.tipLineThickness, 0.5f, 0.5f, 20.0f, "%.1f px");
					ImGui::ColorEdit4("Line Color", &m_editorTransitionDesc.tipLineColor.x);
				}

				ImGui::DragFloat("Global Font Scale", &m_editorTransitionDesc.fontSize, 0.05f, 0.2f, 3.0f, "%.2fx");
				ImGui::DragFloat("Tip Title Font Size", &m_editorTransitionDesc.titleFontSize, 0.05f, 0.2f, 3.0f, "%.2fx");
				ImGui::DragFloat("Tip Desc Font Size", &m_editorTransitionDesc.descFontSize, 0.05f, 0.2f, 3.0f, "%.2fx");

				// SpriteFont Selection Dropdown Combo
				if (!m_editorTransitionDesc.spriteFontPath.empty() && !EditorUtils::DoesFontFileExistOnDisk(m_editorTransitionDesc.spriteFontPath))
				{
					m_editorTransitionDesc.spriteFontPath = L"";
					if (gameContext.sceneManager)
					{
						gameContext.sceneManager->SetSpriteFontPath(L"", gameContext.deviceResources.GetD3DDevice());
					}
				}

				auto discoveredFonts = UIComponent::GetDiscoveredFontPaths();
				std::vector<std::string> comboItems;
				comboItems.push_back("Default (Built-in / Fallback)");
				int currentFontIdx = 0;

				std::string currentPathStr = StringUtils::ToString(m_editorTransitionDesc.spriteFontPath);

				for (size_t i = 0; i < discoveredFonts.size(); ++i)
				{
					std::string fontName = StringUtils::ToString(discoveredFonts[i]);

					std::string displayName = fontName;
					auto slashPos = displayName.find_last_of("/\\");
					if (slashPos != std::string::npos)
					{
						displayName = displayName.substr(slashPos + 1);
					}

					comboItems.push_back(displayName + " (" + fontName + ")");
					if (!m_editorTransitionDesc.spriteFontPath.empty() && discoveredFonts[i] == m_editorTransitionDesc.spriteFontPath)
					{
						currentFontIdx = static_cast<int>(i + 1);
					}
				}

				std::vector<const char*> comboItemPtrs;
				for (const auto& item : comboItems)
				{
					comboItemPtrs.push_back(item.c_str());
				}

				if (ImGui::Combo("Transition Font", &currentFontIdx, comboItemPtrs.data(), static_cast<int>(comboItemPtrs.size())))
				{
					if (currentFontIdx == 0)
					{
						m_editorTransitionDesc.spriteFontPath = L"";
						if (gameContext.sceneManager)
						{
							gameContext.sceneManager->SetSpriteFontPath(L"", gameContext.deviceResources.GetD3DDevice());
						}
					}
					else
					{
						m_editorTransitionDesc.spriteFontPath = discoveredFonts[currentFontIdx - 1];
						if (gameContext.sceneManager)
						{
							gameContext.sceneManager->SetSpriteFontPath(m_editorTransitionDesc.spriteFontPath, gameContext.deviceResources.GetD3DDevice());
						}
					}
				}

				if (ImGui::Button("+ Add / Browse New SpriteFont File##TransitionFont"))
				{
					OPENFILENAMEW ofn = {};
					wchar_t szFile[MAX_PATH] = {};
					ofn.lStructSize = sizeof(ofn);
					ofn.hwndOwner = nullptr;
					ofn.lpstrFile = szFile;
					ofn.nMaxFile = sizeof(szFile) / sizeof(wchar_t);
					ofn.lpstrFilter = L"SpriteFont Files (*.spritefont)\0*.spritefont\0All Files (*.*)\0*.*\0";
					ofn.nFilterIndex = 1;
					ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

					if (GetOpenFileNameW(&ofn))
					{
						std::wstring ws = EditorUtils::ImportFontFileToResources(szFile);
						m_editorTransitionDesc.spriteFontPath = ws;
						UIComponent::RegisterDiscoveredFont(ws);
						if (gameContext.sceneManager)
						{
							gameContext.sceneManager->SetSpriteFontPath(ws, gameContext.deviceResources.GetD3DDevice());
						}
					}
				}

				if (!m_editorTransitionDesc.spriteFontPath.empty())
				{
					ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), "Active Font: %s", currentPathStr.c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton("Clear Font##TransitionFont"))
					{
						m_editorTransitionDesc.spriteFontPath = L"";
						if (gameContext.sceneManager)
						{
							gameContext.sceneManager->SetSpriteFontPath(L"", gameContext.deviceResources.GetD3DDevice());
						}
					}
				}
				else
				{
					ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "Active Font: Default (Built-in / Fallback)");
				}

				ImGui::Text("Active Tips List (%d total):", static_cast<int>(m_editorTransitionDesc.tips.size()));
				int tipToRemove = -1;
				for (size_t i = 0; i < m_editorTransitionDesc.tips.size(); ++i)
				{
					ImGui::PushID(static_cast<int>(i));
					char titleBuf[128] = {};
					char descBuf[512] = {};
					strcpy_s(titleBuf, sizeof(titleBuf), m_editorTransitionDesc.tips[i].title.c_str());
					strcpy_s(descBuf, sizeof(descBuf), m_editorTransitionDesc.tips[i].description.c_str());

					ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 60.0f);
					if (ImGui::InputText("Title", titleBuf, sizeof(titleBuf)))
					{
						m_editorTransitionDesc.tips[i].title = titleBuf;
					}
					ImGui::SameLine();
					if (ImGui::Button("Delete"))
					{
						tipToRemove = static_cast<int>(i);
					}

					if (ImGui::InputTextMultiline("Description", descBuf, sizeof(descBuf), ImVec2(-1, 44)))
					{
						m_editorTransitionDesc.tips[i].description = descBuf;
					}
					ImGui::Separator();
					ImGui::PopID();
				}

				if (tipToRemove >= 0 && tipToRemove < static_cast<int>(m_editorTransitionDesc.tips.size()))
				{
					m_editorTransitionDesc.tips.erase(m_editorTransitionDesc.tips.begin() + tipToRemove);
				}

				if (ImGui::Button("+ Add New Tip"))
				{
					m_editorTransitionDesc.tips.push_back({ "New Tip Title", "Enter helpful gameplay tip or world lore here." });
				}
			}
			ImGui::Separator();
		}

		// Action Buttons
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.65f, 0.35f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.25f, 0.75f, 0.45f, 1.0f));
		if (ImGui::Button("Preview Transition (F5 / Space)", ImVec2(-1, 32)))
		{
			if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
			{
				SetViewportLayout(EditorViewportLayout::GameViewOnly);
			}
			gameContext.sceneManager->PreviewTransition(m_editorTransitionDesc);
		}
		ImGui::PopStyleColor(2);

		ImGui::Spacing();

		// Test Switch Scene
		auto sceneNames = gameContext.sceneManager->GetRegisteredSceneNames();
		if (sceneNames.empty())
		{
			sceneNames = { "TitleScene", "GameScene" };
		}

		if (m_selectedTargetSceneIndex < 0 || m_selectedTargetSceneIndex >= static_cast<int>(sceneNames.size()))
		{
			m_selectedTargetSceneIndex = 0;
		}

		if (ImGui::BeginCombo("Target Scene", sceneNames[m_selectedTargetSceneIndex].c_str()))
		{
			for (int i = 0; i < static_cast<int>(sceneNames.size()); ++i)
			{
				bool isSelected = (m_selectedTargetSceneIndex == i);
				if (ImGui::Selectable(sceneNames[i].c_str(), isSelected))
				{
					m_selectedTargetSceneIndex = i;
				}
				if (isSelected)
				{
					ImGui::SetItemDefaultFocus();
				}
			}
			ImGui::EndCombo();
		}

		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.4f, 0.15f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.5f, 0.2f, 1.0f));
		if (ImGui::Button("Test Switch Scene", ImVec2(-1, 28)))
		{
			if (m_viewportLayout == EditorViewportLayout::SceneViewOnly)
			{
				SetViewportLayout(EditorViewportLayout::GameViewOnly);
			}
			if (m_selectedTargetSceneIndex >= 0 && m_selectedTargetSceneIndex < static_cast<int>(sceneNames.size()))
			{
				gameContext.sceneManager->LoadScene(sceneNames[m_selectedTargetSceneIndex], m_editorTransitionDesc);
			}
		}
		ImGui::PopStyleColor(2);

		ImGui::Spacing();

		// Save & Reset Buttons
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.55f, 0.85f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.25f, 0.65f, 0.95f, 1.0f));
		if (ImGui::Button("Save Transition Asset", ImVec2(ImGui::GetContentRegionAvail().x * 0.5f - 2.0f, 28)))
		{
			gameContext.sceneManager->SetDefaultTransition(m_editorTransitionDesc);
			bool success = gameContext.sceneManager->SaveTransitionConfig();
			if (success)
			{
				m_transitionStatusMessage = "Saved to Resources/Data/SceneTransition.json!";
			}
			else
			{
				m_transitionStatusMessage = "Failed to save SceneTransition.json!";
			}
			m_transitionStatusTimer = 3.5f;
		}
		ImGui::PopStyleColor(2);

		ImGui::SameLine();

		if (ImGui::Button("Reset to Default", ImVec2(-1, 28)))
		{
			m_editorTransitionDesc = gameContext.sceneManager->GetDefaultTransition();
			m_transitionStatusMessage = "Reset to default transition settings.";
			m_transitionStatusTimer = 2.0f;
		}

		if (!m_transitionStatusMessage.empty())
		{
			ImGui::Spacing();
			ImGui::TextColored(ImVec4(0.3f, 0.9f, 0.4f, 1.0f), "%s", m_transitionStatusMessage.c_str());
		}

		// Live-sync editor settings to active/paused transition overlay in real time
		if (gameContext.sceneManager->IsTransitioning())
		{
			gameContext.sceneManager->UpdateActiveTransitionDesc(m_editorTransitionDesc);
		}
	}

	void DebugUIManager::RenderUIStudioPanel(GameContext& gameContext, HEIN::ActorManager& manager)
	{
		auto ActorLabel = [](const HEIN::Actor* actor) -> std::string
		{
			if (!actor) return "<None>";
			std::string tag = StringUtils::ToString(actor->GetTag());
			if (tag.empty()) tag = "Actor";
			return tag + " (ID:" + std::to_string(actor->GetID()) + ")";
		};

		const HEIN::ActorID rootID = (m_selectedActor != nullptr)
			? ResolveHudOwnerActorID(m_selectedActor, &manager)
			: HEIN::INVALID_ACTOR_ID;
		HEIN::Actor* rootActor = (rootID != HEIN::INVALID_ACTOR_ID) ? manager.GetActor(rootID) : nullptr;
		if (rootActor != nullptr)
		{
			gameContext.previewHudActorID = rootActor->GetID();
		}

		// Character / Root selector across all top-level actors
		std::vector<HEIN::Actor*> rootActors;
		for (const auto& pair : manager.GetAllActors())
		{
			if (HEIN::Actor* actor = pair.second.get())
			{
				if (actor->GetParentID() == HEIN::INVALID_ACTOR_ID)
				{
					rootActors.push_back(actor);
				}
			}
		}
		std::sort(rootActors.begin(), rootActors.end(), [](const HEIN::Actor* a, const HEIN::Actor* b)
		{
			return a->GetID() < b->GetID();
		});

		const std::string currentRootLabel = rootActor ? ActorLabel(rootActor) : "Select Character / Actor...";
		if (ImGui::BeginCombo("Character HUD Target", currentRootLabel.c_str()))
		{
			for (HEIN::Actor* candidate : rootActors)
			{
				const bool isSel = (candidate == rootActor);
				if (ImGui::Selectable(ActorLabel(candidate).c_str(), isSel))
				{
					SelectActor(candidate);
					g_ActiveGizmoTarget = PickGizmoTargetForActor(candidate, m_rightPanelMode);
					gameContext.previewHudActorID = candidate->GetID();
				}
				if (isSel) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		// Viewport & preview toggles
		ImGui::TextUnformatted("Viewport:");
		ImGui::SameLine();
		if (ImGui::SmallButton("Scene")) SetViewportLayout(EditorViewportLayout::SceneViewOnly);
		ImGui::SameLine();
		if (ImGui::SmallButton("Game")) SetViewportLayout(EditorViewportLayout::GameViewOnly);
		ImGui::SameLine();
		if (ImGui::SmallButton("Split")) SetViewportLayout(EditorViewportLayout::SplitSideBySide);
		ImGui::SameLine();
		if (ImGui::SmallButton("UI Only")) SetViewportLayout(EditorViewportLayout::UIViewOnly);

		ImGui::Checkbox("Show All Characters' HUDs", &gameContext.showAllCharacterHudsInEditor);
		if (m_viewportLayout == EditorViewportLayout::UIViewOnly)
		{
			ImGui::SameLine();
			ImGui::Checkbox("Canvas Grid", &m_showUICanvasGrid);
		}

		ImGui::TextUnformatted("2D Gizmo Mode:");
		ImGui::SameLine();
		if (ImGui::RadioButton("Move##UI2D", m_currentGinzmoOperation == ImGuizmo::TRANSLATE))
		{
			m_currentGinzmoOperation = ImGuizmo::TRANSLATE;
		}
		ImGui::SameLine();
		if (ImGui::RadioButton("Resize##UI2D", m_currentGinzmoOperation == ImGuizmo::SCALE))
		{
			m_currentGinzmoOperation = ImGuizmo::SCALE;
		}
		ImGui::SameLine();
		if (ImGui::RadioButton("Both##UI2D", m_currentGinzmoOperation == ImGuizmo::UNIVERSAL))
		{
			m_currentGinzmoOperation = ImGuizmo::UNIVERSAL;
		}

		ImGui::Separator();

		if (rootActor == nullptr)
		{
			ImGui::TextDisabled("Choose a character or actor above to author its 2D UI.");
			return;
		}

		// Quick Create UI widgets owned by this character
		ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.78f, 1.0f), "Add UI to %s:", ActorLabel(rootActor).c_str());

		if (!rootActor->GetComponent<HEIN::UIComponent>())
		{
			if (ImGui::Button("+ Attach HUD Canvas"))
			{
				auto* ui = rootActor->AddComponent<HEIN::UIComponent>();
				ui->SetHudVisibilityMode(HEIN::HudVisibilityMode::ActiveViewerOnly);
				ui->AddGauge("HP", { 50.0f, 21.0f }, { 241.0f, 36.0f }, "Health", { 0.72f, 0.14f, 0.14f, 1.0f });
				ui->AddGauge("Stamina", { 50.0f, 65.0f }, { 181.0f, 22.0f }, "Stamina", { 0.20f, 0.85f, 0.30f, 1.0f });
				SelectActor(rootActor);
				g_ActiveGizmoTarget = ui;
			}
			ImGui::SameLine();
		}

		auto CreateChildUiWidget = [&](const std::wstring& childTag, HEIN::UIWidgetType widgetType,
			const DirectX::SimpleMath::Vector2& pos, const DirectX::SimpleMath::Vector2& size, const std::string& label)
		{
			HEIN::Actor* child = manager.CreateActor(childTag);
			manager.SetParent(child->GetID(), rootActor->GetID(), false);
			child->AddComponent<HEIN::TransformComponent>();
			auto* uiComp = child->AddComponent<HEIN::UIComponent>();
			uiComp->SetHudVisibilityMode(HEIN::HudVisibilityMode::ActiveViewerOnly);
			if (widgetType == HEIN::UIWidgetType::Button)
			{
				uiComp->AddButton("Button", pos, size, label);
			}
			else if (widgetType == HEIN::UIWidgetType::Image)
			{
				uiComp->AddImage("Image", pos, size);
			}
			else
			{
				auto& elem = uiComp->AddText("Text", pos, label);
				elem.layout.size = size;
			}
			child->Start();
			SelectActor(child);
			g_ActiveGizmoTarget = uiComp;
		};

		if (ImGui::Button("+ Child Button"))
		{
			CreateChildUiWidget(L"UI_Button", HEIN::UIWidgetType::Button, { 540.0f, 580.0f }, { 200.0f, 48.0f }, "Action");
		}
		ImGui::SameLine();
		if (ImGui::Button("+ Child Image"))
		{
			CreateChildUiWidget(L"UI_Image", HEIN::UIWidgetType::Image, { 560.0f, 520.0f }, { 160.0f, 160.0f }, "");
		}
		ImGui::SameLine();
		if (ImGui::Button("+ Child Text"))
		{
			CreateChildUiWidget(L"UI_Text", HEIN::UIWidgetType::Text, { 520.0f, 480.0f }, { 240.0f, 40.0f }, "HUD Label");
		}

		std::vector<std::string> componentNames = HEIN::ComponentFactory::GetRegisteredComponentNames();
		if (componentNames.empty())
		{
			HEIN::ComponentFactory::Initialize();
			componentNames = HEIN::ComponentFactory::GetRegisteredComponentNames();
		}
		std::stable_partition(componentNames.begin(), componentNames.end(), [](const std::string& name)
		{
			return name.find("HUD") != std::string::npos ||
				name.find("UI") != std::string::npos ||
				name.find("Gauge") != std::string::npos;
		});

		if (ImGui::BeginCombo("Attach 2D / HUD Component", "Select Component..."))
		{
			for (const std::string& compName : componentNames)
			{
				if (ImGui::Selectable(compName.c_str()))
				{
					HEIN::IComponent* newComp = HEIN::ComponentFactory::CreateComponent(compName, rootActor, &manager);
					if (newComp != nullptr)
					{
						newComp->Start();
						newComp->InitializeAfterDeserialize(gameContext);
						if (auto* editable = dynamic_cast<HEIN::IGizmoEditable*>(newComp))
						{
							if (editable->Is2DGizmo())
							{
								SelectActor(rootActor);
								g_ActiveGizmoTarget = editable;
							}
						}
					}
				}
			}
			ImGui::EndCombo();
		}

		ImGui::Separator();

		// Collect subtree rooted at rootActor (cycle-safe BFS over children)
		std::vector<HEIN::Actor*> subtree;
		std::unordered_set<HEIN::ActorID> visited;
		subtree.push_back(rootActor);
		visited.insert(rootActor->GetID());
		for (size_t i = 0; i < subtree.size(); ++i)
		{
			HEIN::Actor* cur = subtree[i];
			for (HEIN::ActorID childID : cur->GetChildren())
			{
				if (visited.insert(childID).second)
				{
					if (HEIN::Actor* child = manager.GetActor(childID))
					{
						subtree.push_back(child);
					}
				}
			}
		}

		int widgetCount = 0;
		for (HEIN::Actor* actor : subtree)
		{
			if (!actor) continue;
			ImGui::PushID(static_cast<int>(actor->GetID()));
			int compIdx = 0;

			actor->ForEachComponent<HEIN::IComponent>([&](HEIN::IComponent* comp)
			{
				if (!comp) return;
				auto* editable = dynamic_cast<HEIN::IGizmoEditable*>(comp);
				const bool is2DWidget = comp->Is2D() || (editable != nullptr && editable->Is2DGizmo());
				if (!is2DWidget) return;

				++widgetCount;
				ImGui::PushID(compIdx++);
				const std::string headerTitle = ActorLabel(actor) + " :: " + comp->GetComponentName();

				if (ImGui::CollapsingHeader(headerTitle.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
				{
					if (editable != nullptr && editable->Is2DGizmo())
					{
						const bool isActive = (g_ActiveGizmoTarget == editable);
						if (ImGui::SmallButton(isActive ? "[Gizmo Active]" : "Edit 2D Gizmo"))
						{
							SelectActor(actor);
							g_ActiveGizmoTarget = editable;
						}
					}
					comp->OnInspectorGUI(gameContext);
				}

				ImGui::PopID();
			});

			ImGui::PopID();
		}

		if (widgetCount == 0)
		{
			ImGui::TextDisabled("This actor currently has no 2D HUD components. Use the buttons above to add one.");
		}
	}

}

#endif
