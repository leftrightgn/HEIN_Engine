//--------------------------------------------------------------------------------------
// File: GameContext.h
//
// Game context class passed to scenes
//
// Date: 2026.3.3
// Author: Hideyasu Imase
//--------------------------------------------------------------------------------------
#pragma once

#include "../Common/DeviceResources.h"
#include "../Common/EventManager.h"
#include "../Common/StepTimer.h"
#include "../Common/EngineTypes.h"
#include "../DebugingTools/DebugCollisionRenderer.h"
#include "../DebugingTools/DebugRenderer.h"
#include "SpriteBatch.h"

namespace HEIN
{
	struct CachedLightingEnvironment;
	class CameraController; 
	class InputManager;
	class Messenger;
	class SceneManager;
	class ShadowSystem;
	class ActorManager;
	class AssetRegistry;
	class PostProcessSystem;
	class WindFieldSystem;
	class MemoryProfiler;
}

enum class EditorViewportLayout
{
	SceneViewOnly = 0,   // Editing view: Debug/Editor Camera + Colliders + Frustums + ImGuizmo (NO Game HUD!)
	GameViewOnly  = 1,   // Player view: Main Gameplay Camera + Game HUD + Scene Transitions (NO Colliders/Gizmos!)
	SplitSideBySide = 2, // Split View: Left half = Scene View, Right half = Game View
	UIViewOnly = 3       // Isolated 2D UI Canvas View: skips 3D scene pass and renders only 2D UI + alignment grid + 2D gizmos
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

	/// @brief Shared 2D SpriteBatch owned by Game so UI components never allocate duplicates.
	DirectX::SpriteBatch* spriteBatch = nullptr;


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
	HEIN::AssetRegistry* assetRegistry = nullptr;
	HEIN::ShadowSystem* shadowSystem = nullptr;
	const HEIN::CachedLightingEnvironment* lightingOverride = nullptr;
	HEIN::PostProcessSystem* postProcessSystem = nullptr;
	HEIN::WindFieldSystem* windFieldSystem = nullptr;
	HEIN::MemoryProfiler* memoryProfiler = nullptr;

	/// @brief Active game viewport (screen-space rect of the gameplay view)
	D3D11_VIEWPORT gameViewport = {};
	/// @brief Active editor Scene View content rect in screen coordinates (for viewport brush/picking tools)
	D3D11_VIEWPORT sceneViewport = {};
	bool isSceneViewHovered = false;
	bool isEditorApplication = false;
	bool isEditorMode = false;
	bool showColliders = false;
	bool showUI = true;
	bool isSceneViewPass = false;
	EditorViewportLayout viewportLayout = EditorViewportLayout::SceneViewOnly;
	bool enableFrustumCulling = true;
	bool uncappedFPS = false;
	bool showFPS = true;
	bool showPerfWindow = false;
	/// @brief Whether Game View has captured input focus in editor play mode
	bool isGameViewFocused = false;
	/// @brief Currently controlled or active camera-viewer ActorID for HUD and targeting
	HEIN::ActorID activeViewerActorID = HEIN::INVALID_ACTOR_ID;
	/// @brief Editor-only selected ActorID whose ScreenSpace HUD is previewed in Game View
	HEIN::ActorID previewHudActorID = HEIN::INVALID_ACTOR_ID;
	bool showAllCharacterHudsInEditor = false;
	/// @brief Set by any editor panel/studio to trigger an immediate scene save on this frame
	bool requestQuickSaveScene = false;
	/// @brief Set by a UI action or gameplay component to stop Play-In-Editor mode cleanly
	bool requestStopPlay = false;

	/// @brief Unscaled clamped frame delta time (seconds) available to UI/pause/camera systems
	float rawDeltaTime = 0.016f;
	/// @brief Global simulation time dilation multiplier applied by WorldScene (1.0 = normal speed)
	float worldTimeScale = 1.0f;
	/// @brief True while gameplay simulation is frozen (e.g. Pause Menu open)
	bool isSimulationPaused = false;
	/// @brief True while WorldScene is in Play state (false while stopped in Editor)
	bool isPlaying = true;
	/// @brief True whenever the docked Editor UI overlay is currently visible
	bool isEditorOverlayVisible = false;
	/// @brief True when the Editor Game View panel is hovered by the cursor
	bool isGameViewHovered = false;

	/// @brief Exponentially smoothed per-phase CPU/Present timings in milliseconds
	struct FrameTimingStats
	{
		float updateMs = 0.0f;
		float simActorMs = 0.0f;
		float simPhysMoveMs = 0.0f;
		float simLateIKMs = 0.0f;
		float simPhysColMs = 0.0f;
		float sceneRenderMs = 0.0f;
		float renderSkinMs = 0.0f;
		float renderShadowMs = 0.0f;
		float renderMainMs = 0.0f;
		float imguiMs = 0.0f;
		float presentMs = 0.0f;
		float gpuTotalMs = 0.0f;
		float gpuShadowMs = 0.0f;
		float gpuDepthMs = 0.0f;
		float gpu3DMs = 0.0f;
		float gpuPostMs = 0.0f;
		float gpu2DMs = 0.0f;

		static void SmoothSample(float& dst, double sampleMs) noexcept
		{
			const float s = static_cast<float>(sampleMs);
			dst = (dst <= 0.0001f) ? s : (dst * 0.90f + s * 0.10f);
		}
	};
	FrameTimingStats frameTimings = {};
};

