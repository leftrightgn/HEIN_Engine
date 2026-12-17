#pragma once
#include "Framework/GameContext.h"
#include "Entities/Actor.h"
#include "Scene/SceneManager.h"
#include "DebugingTools/ContentBrowserPanel.h"
#if HEIN_WITH_EDITOR
#include <ImGui/imgui.h>
#include <ImGui/ImGuizmo.h>
#endif

namespace HEIN
{
	enum class RightPanelMode
	{
		Inspector,
		UIStudio,
		SceneTransition,
		PostProcessStudio
	};

	enum class EditorAction
	{
		None,
		PlayPressed,
		StopPressed,
		SavePressed,
		AutoSavePressed,
		LoadPressed,
		LoadSceneAssetRequested,
		NewScenePressed,
		CreateStagePressed
	};

	class ActorManager;
	class IGizmoEditable;

	extern IGizmoEditable* g_ActiveGizmoTarget;

	/**
	 * @class DebugUIManager
	 * @brief Central coordinator for the Level Editor interface and debugging overlays.
	 * 
	 * DebugUIManager bridges the engine's internal actor/component data with the Dear ImGui 
	 * immediate-mode UI framework. It manages the full level editor pipeline state, including:
	 * - Scene Hierarchy: Tree-view traversal of the Actor parent-child scene graph.
	 * - Property Inspector: Dynamic reflection of selected actor and component properties.
	 * - 3D Viewport Controls: Integration with ImGuizmo to provide interactive translation, 
	 *   rotation, and scaling handles directly within the 3D scene view.
	 * 
	 * By decoupling the editor UI from the core engine runtime, this manager allows developers 
	 * to author, inspect, and modify the game world in real-time before saving the state 
	 * out to the JSON serialization pipeline.
	 */
	#if HEIN_WITH_EDITOR
	class DebugUIManager
	{
	private:
		bool m_isVisible = true;
		bool m_isSceneViewActive = true;
		EditorViewportLayout m_viewportLayout = EditorViewportLayout::SceneViewOnly;
		EditorViewportLayout m_lastNonUILayout = EditorViewportLayout::SceneViewOnly;
		bool m_showColliders = true;
		bool m_showUI = true;
		bool m_showUICanvasGrid = true;
		bool m_focusGameViewNextFrame = false;

		double m_lastleftClickTime = -1;
		const double DOUBLE_CLICK_THRESHOLD = 0.3;

		HEIN::Actor* m_selectedActor = nullptr;
		ImGuizmo::OPERATION m_currentGinzmoOperation = ImGuizmo::TRANSLATE;
		ImGuizmo::MODE m_currentGinzmo = ImGuizmo::WORLD;

		float m_hierarchyWidth = 0.0f;
		float m_inspectorWidth = 0.0f;
		float m_toolbarHeight = 88.0f;
		bool m_isHierarchyFloating = false;
		bool m_isInspectorFloating = false;
		bool m_isToolBarFloating = false;
		bool m_resetLayoutRequested = false;
		ID3D11ShaderResourceView* m_sceneSRV = nullptr;
		ID3D11ShaderResourceView* m_gameSRV = nullptr;
		ID3D11ShaderResourceView* m_particleSRV = nullptr;
		ID3D11ShaderResourceView* m_animationSRV = nullptr;
		HEIN::CameraController* m_debugCameraController = nullptr;

		ImVec2 m_sceneContentSize = ImVec2(1280.0f, 720.0f);
		ImVec2 m_sceneContentPos = ImVec2(0.0f, 0.0f);
		ImVec2 m_gameContentSize = ImVec2(1280.0f, 720.0f);
		ImVec2 m_gameContentPos = ImVec2(0.0f, 0.0f);
		ImVec2 m_particleContentSize = ImVec2(1280.0f, 720.0f);
		ImVec2 m_particleContentPos = ImVec2(0.0f, 0.0f);
		ImVec2 m_animationContentSize = ImVec2(0.0f, 0.0f);
		ImVec2 m_animationContentPos = ImVec2(0.0f, 0.0f);
		bool m_isSceneViewHovered = false;
		bool m_isGameViewHovered = false;
		bool m_isSceneViewFocused = false;
		bool m_isGameViewFocused = false;

		// Right Panel Mode (Inspector vs Scene Transition)
		RightPanelMode m_rightPanelMode = RightPanelMode::Inspector;
		SceneTransitionDesc m_editorTransitionDesc;
		bool m_hasLoadedEditorDesc = false;
		std::string m_transitionStatusMessage;
		float m_transitionStatusTimer = 0.0f;
		int m_selectedTargetSceneIndex = 0;
		int m_transitionStyleIndex = 0;
		int m_draggingTransitionElement = 0; // 0 = None, 1 = Tip Text, 2 = Loading Bar
		std::string m_toolbarStatusMessage;
		float m_toolbarStatusTimer = 0.0f;
		ContentBrowserPanel m_contentBrowser;
		bool m_showContentBrowser = true;
		std::string m_requestedSceneAssetPath;
		bool m_showProjectSettingsWindow = false;
		bool m_projectConfigLoaded = false;
		std::string m_projectNameBuf;
		std::string m_startupSceneBuf;
		std::string m_editorStartupSceneBuf;
		std::string m_scenesDirectoryBuf = "Resources/Data";
		std::vector<std::string> m_discoveredSceneNames;
		std::string m_projectSettingsStatus;
		float m_projectSettingsStatusTimer = 0.0f;

	public:
		DebugUIManager() = default;
		~DebugUIManager();

		RightPanelMode GetRightPanelMode() const { return m_rightPanelMode; }
		void SetRightPanelMode(RightPanelMode mode) { m_rightPanelMode = mode; }
		void RenderUIStudioPanel(GameContext& gameContext, HEIN::ActorManager& manager);
		void RenderSceneTransitionPanel(GameContext& gameContext);
		void RefreshProjectSettingsState(bool reloadConfig = true);
		void RenderProjectSettingsWindow(GameContext& gameContext);

		static void GetActiveViewportRect(float& outX, float& outY, float& outW, float& outH);
		static void SetActiveViewportRect(float x, float y, float w, float h);

		D3D11_VIEWPORT GetCenterViewport(const GameContext& gameContext) const;
		D3D11_VIEWPORT GetSceneViewport(const GameContext& gameContext) const;
		D3D11_VIEWPORT GetGameViewport(const GameContext& gameContext) const;
		D3D11_VIEWPORT GetParticleViewport(const GameContext& gameContext) const;
		D3D11_VIEWPORT GetAnimationViewport(const GameContext& gameContext) const;

		EditorViewportLayout GetViewportLayout() const { return m_viewportLayout; }
		void SetViewportLayout(EditorViewportLayout layout)
		{
			if (m_viewportLayout != EditorViewportLayout::UIViewOnly && layout == EditorViewportLayout::UIViewOnly)
			{
				m_lastNonUILayout = m_viewportLayout;
			}
			m_viewportLayout = layout;
			m_isSceneViewActive = (layout == EditorViewportLayout::SceneViewOnly || layout == EditorViewportLayout::SplitSideBySide);
			if (layout == EditorViewportLayout::UIViewOnly || layout == EditorViewportLayout::GameViewOnly)
			{
				m_focusGameViewNextFrame = true;
			}
		}

		bool IsUIVisible() const { return m_isVisible; }

		bool IsSceneViewActive() const { return m_isSceneViewActive; }
		void SetSceneViewActive(bool active)
		{
			m_isSceneViewActive = active;
			m_viewportLayout = active ? EditorViewportLayout::SceneViewOnly : EditorViewportLayout::GameViewOnly;
		}

		bool IsShowCollidersEnabled() const { return m_showColliders; }
		void SetShowCollidersEnabled(bool enabled) { m_showColliders = enabled; }

		void RequestResetLayout() { m_resetLayoutRequested = true; }

		ImVec2 GetSceneContentSize() const { return m_sceneContentSize; }
		ImVec2 GetSceneContentPos() const { return m_sceneContentPos; }
		ImVec2 GetGameContentSize() const { return m_gameContentSize; }
		ImVec2 GetGameContentPos() const { return m_gameContentPos; }
		bool IsSceneViewHovered() const { return m_isSceneViewHovered; }
		bool IsGameViewHovered() const { return m_isGameViewHovered; }
		bool IsSceneViewFocused() const { return m_isSceneViewFocused; }
		bool IsGameViewFocused() const { return m_isGameViewFocused; }

		bool IsShowUIEnabled() const { return m_showUI; }
		void SetShowUIEnabled(bool enabled) { m_showUI = enabled; }

		void SetSelectedActor(HEIN::Actor* actor) { SelectActor(actor); }
		HEIN::Actor* GetSelectedActor() const { return m_selectedActor; }
		const std::string& GetRequestedSceneAssetPath() const noexcept { return m_requestedSceneAssetPath; }
		ContentBrowserPanel& GetContentBrowser() noexcept { return m_contentBrowser; }

		void FocusOnActor(HEIN::Actor* actor);
		void SelectActor(HEIN::Actor* actor);
		void DrawActorTreeNode(
			HEIN::Actor* actor,
			HEIN::ActorManager& manager,
			GameContext& gameContext,
			HEIN::ActorID& actorToDelete
		);

		void Update(
			const GameContext& gameContext,
			HEIN::ActorManager& actorManager,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			HEIN::CameraController* debugCameraController = nullptr
		);

		void SetViewportSRVs(
			ID3D11ShaderResourceView* sceneSRV,
			ID3D11ShaderResourceView* gameSRV,
			ID3D11ShaderResourceView* particleSRV = nullptr,
			ID3D11ShaderResourceView* animationSRV = nullptr
		) noexcept
		{
			m_sceneSRV = sceneSRV;
			m_gameSRV = gameSRV;
			m_particleSRV = particleSRV;
			m_animationSRV = animationSRV;
		}
		ID3D11ShaderResourceView* GetSceneSRV() const noexcept { return m_sceneSRV; }
		ID3D11ShaderResourceView* GetGameSRV() const noexcept { return m_gameSRV; }
		ID3D11ShaderResourceView* GetParticleSRV() const noexcept { return m_particleSRV; }
		ID3D11ShaderResourceView* GetAnimationSRV() const noexcept { return m_animationSRV; }
		ImVec2 GetParticleContentSize() const { return m_particleContentSize; }
		ImVec2 GetParticleContentPos() const { return m_particleContentPos; }
		ImVec2 GetAnimationContentSize() const { return m_animationContentSize; }
		ImVec2 GetAnimationContentPos() const { return m_animationContentPos; }

		EditorAction Draw(
			GameContext& gameContext,
			HEIN::ActorManager& manager,
			const DirectX::SimpleMath::Matrix& sceneView,
			const DirectX::SimpleMath::Matrix& sceneProj,
			const DirectX::SimpleMath::Matrix& gameView,
			const DirectX::SimpleMath::Matrix& gameProj
		);
	};
#else
	inline IGizmoEditable* g_ActiveGizmoTarget = nullptr;

	class DebugUIManager
	{
	public:
		DebugUIManager() = default;
		~DebugUIManager() = default;
		static void GetActiveViewportRect(float& outX, float& outY, float& outW, float& outH) noexcept
		{
			outX = 0.0f; outY = 0.0f; outW = 0.0f; outH = 0.0f;
		}
		static void SetActiveViewportRect(float, float, float, float) noexcept {}

		D3D11_VIEWPORT GetGameViewport(GameContext& gc) const { return gc.deviceResources.GetScreenViewport(); }
		D3D11_VIEWPORT GetSceneViewport(GameContext& gc) const { return gc.deviceResources.GetScreenViewport(); }
		D3D11_VIEWPORT GetParticleViewport(GameContext& gc) const { return gc.deviceResources.GetScreenViewport(); }
		D3D11_VIEWPORT GetAnimationViewport(GameContext& gc) const { return gc.deviceResources.GetScreenViewport(); }
		bool IsShowUIEnabled() const { return true; }
		void SetShowUIEnabled(bool) {}
		bool IsShowCollidersEnabled() const { return false; }
		EditorViewportLayout GetViewportLayout() const { return EditorViewportLayout::GameViewOnly; }
		void SetViewportLayout(EditorViewportLayout) {}
		void SetSelectedActor(HEIN::Actor*) {}
		HEIN::Actor* GetSelectedActor() const { return nullptr; }
		const std::string& GetRequestedSceneAssetPath() const noexcept
		{
			static const std::string s_empty;
			return s_empty;
		}
		bool IsGameViewHovered() const { return true; }
		bool IsSceneViewHovered() const { return false; }
		RightPanelMode GetRightPanelMode() const { return RightPanelMode::Inspector; }
		void SetRightPanelMode(RightPanelMode) {}
	};
#endif
}