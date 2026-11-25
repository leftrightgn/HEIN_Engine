//--------------------------------------------------------------------------------------
// File: GameContext.h
//
// Game context class passed to scenes
//
// Date: 2026.3.3
// Author: Hideyasu Imase
//--------------------------------------------------------------------------------------
#pragma once

#include "Common/DeviceResources.h"
#include "Common/EventManager.h"
#include "Common/StepTimer.h"
#include "DebugingTools/DebugCollisionRenderer.h"
#include "DebugingTools/DebugRenderer.h"

namespace HEIN { 
	struct CachedLightingEnvironment;
	class CameraController; 
	class InputManager;
	class Messenger;
	class SceneManager;
	class ShadowSystem;
	class ActorManager;
	class PostProcessSystem;
	class MemoryProfiler;
}

enum class EditorViewportLayout
{
	SceneViewOnly = 0, // Editing view: Debug/Editor Camera + Colliders + Frustums + ImGuizmo (NO Game HUD!)
	GameViewOnly  = 1, // Player view: Main Gameplay Camera + Game HUD + Scene Transitions (NO Colliders/Gizmos!)
	SplitSideBySide = 2 // Unity-style Split View: Left half = Scene View, Right half = Game View
};

/**
 * @brief Common resources passed to each scene.
 * Describe common resources passed to each scene here.
 */
struct GameContext
{
	/// @brief Step timer
	DX::StepTimer& timer;

	/// @brief Device resources
	DX::DeviceResources& deviceResources;

	/// @brief Keyboard state tracker
	DirectX::Keyboard::KeyboardStateTracker& keyboardTracker;

	/// @brief Mouse state tracker
	DirectX::Mouse::ButtonStateTracker& mouseButtonTracker;

	/// @brief Common states
	DirectX::CommonStates& commonStates;


	/// @brief Current mouse state
	DirectX::Mouse::State mouseState;

	/// @brief Current keyboard state
	DirectX::Keyboard::State keyboardState;
	
	/// @brief Debug renderer
	HEIN::DebugRenderer* debugRenderer = nullptr;

	/// @brief Input manager
	HEIN::InputManager* inputManager = nullptr;

	/// @brief Debug collision renderer
	HEIN::DebugCollisionRenderer* debugCollisionRenderer = nullptr;

	/// @brief Event manager
	HEIN::EventManager* eventManager = nullptr;

	/// @brief Publish-subscribe actor message bus
	HEIN::Messenger* messenger = nullptr;

	/// @brief Main camera controller
	HEIN::CameraController* mainCamera = nullptr;

	/// @brief Scene manager
	HEIN::SceneManager* sceneManager = nullptr;

	HEIN::ActorManager* actorManager = nullptr;
	HEIN::ShadowSystem* shadowSystem = nullptr;
	const HEIN::CachedLightingEnvironment* lightingOverride = nullptr;
	HEIN::PostProcessSystem* postProcessSystem = nullptr;
	HEIN::MemoryProfiler* memoryProfiler = nullptr;

	/// @brief Active game viewport (screen-space rect of the gameplay view)
	D3D11_VIEWPORT gameViewport = {};
	bool isEditorApplication = false;
	bool isEditorMode = false;
	bool showColliders = false;
	bool showUI = true;
	bool isSceneViewPass = false;
	EditorViewportLayout viewportLayout = EditorViewportLayout::SceneViewOnly;
	bool enableFrustumCulling = true;
	bool uncappedFPS = false;
	bool showFPS = true;
	/// @brief Whether Game View has captured input focus in editor play mode
	bool isGameViewFocused = false;
	/// @brief Currently controlled or active camera-viewer ActorID for HUD and targeting
	uint32_t activeViewerActorID = 0;
	/// @brief Editor-only selected ActorID whose ScreenSpace HUD is previewed in Game View
	uint32_t previewHudActorID = 0;
	bool showAllCharacterHudsInEditor = false;
	/// @brief Set by any editor panel/studio to trigger an immediate scene save on this frame
	bool requestQuickSaveScene = false;
};

