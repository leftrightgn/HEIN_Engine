#pragma once
#include "Common/json.hpp"
#include "DebugingTools/DebugDisplayController.h"
#include "Entities/Actor.h"
#include "Scene/IScene.h"
#include "Scene/SceneWorld.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace HEIN
{
	class CameraController;

	/**
	 * @brief Project-level boot configuration loaded from Resources/Data/ProjectConfig.json.
	 */
	struct ProjectConfig
	{
		std::string projectName = "HEIN Project";
		std::string startupScene = "TitleScene";
		std::string editorStartupScene = "";
		std::string scenesDirectory = "Resources/Data";
	};

	/**
	 * @brief Per-scene world configuration serialized under "SceneSettings" inside each scene JSON.
	 */
	struct SceneSettings
	{
		std::string skyboxTexturePath = "Resources/Textures/cloudyskybox.dds";
		bool enableSkybox = true;
		bool enablePhysics = true;
		bool enablePostProcess = true;
		bool resetAudioOnEnter = true;
		bool resetMessengerOnEnter = true;
		float bgmFadeOutOnExit = 0.0f;
		bool showFPS = true;
		bool lockCursorInPlay = false;
		bool skipShadowIfNoCaster = true;
		UINT shadowMapWidth = 2048;
		UINT shadowMapHeight = 2048;
		float clearColor[4] = { 0.10f, 0.10f, 0.12f, 1.0f };
		float autoSaveIntervalSeconds = 0.0f;

		nlohmann::json Serialize() const;
		void Deserialize(const nlohmann::json& data);
	};

	/**
	 * @class WorldScene
	 * @brief Generic, 100% data-driven engine scene that loads any JSON level (SceneSettings + Actors),
	 * drives SceneWorld simulation and SceneRenderer passes, and hosts Editor Play/Stop/Save/Load tooling.
	 * Game-specific rules live in gameplay components attached to actors in the scene JSON.
	 */
	class WorldScene : public IScene
	{
	public:
		using BeforeSaveHook = std::function<void(ActorManager&, GameContext&)>;
		using AfterSaveHook = std::function<void(ActorManager&, GameContext&)>;
		using CreateStageHook = std::function<ActorID(ActorManager&, GameContext&)>;

		explicit WorldScene(const std::string& sceneName);
		~WorldScene() override = default;

		void OnEnter(GameContext& gameContext) override;
		void OnExit(GameContext& gameContext) override;
		void Update(GameContext& gameContext) override;
		void Render(GameContext& gameContext) override;
		void SaveScene(GameContext& gameContext) override;

		const std::string& GetSceneName() const noexcept { return m_sceneName; }
		const SceneSettings& GetSceneSettings() const noexcept { return m_settings; }
		SceneSettings& GetSceneSettings() noexcept { return m_settings; }
		ActorManager& GetActorManager() noexcept { return m_sceneWorld.actorManager; }

		static ProjectConfig LoadProjectConfig(const std::string& path = "Resources/Data/ProjectConfig.json");
		static bool SaveProjectConfig(const ProjectConfig& config, const std::string& path = "Resources/Data/ProjectConfig.json");
		static std::function<std::unique_ptr<IScene>(const std::string&)> CreateDefaultFactory();
		static void SetBeforeSaveHook(BeforeSaveHook hook) { s_beforeSaveHook = std::move(hook); }
		static void SetAfterSaveHook(AfterSaveHook hook) { s_afterSaveHook = std::move(hook); }
		static void SetCreateStageHook(CreateStageHook hook) { s_createStageHook = std::move(hook); }

	private:
		void OpenEditor();
		void UnloadEditor(GameContext& gameContext);
		void ApplySkyboxFromSettings(GameContext& gameContext);
		void RefreshActiveCamera(GameContext& gameContext);
		void UpdateProjection(const D3D11_VIEWPORT& vp);
		void HandleEditorActions(GameContext& gameContext, float deltaTime);
		void LoadActorsFromJson(GameContext& gameContext, const nlohmann::json& doc, bool applySettings);
		nlohmann::json BuildSceneJson(GameContext& gameContext);
		std::vector<std::string> GetMirrorSavePaths() const;
		void RestoreCursorToVisibleArrow();

		inline static BeforeSaveHook s_beforeSaveHook = nullptr;
		inline static AfterSaveHook s_afterSaveHook = nullptr;
		inline static CreateStageHook s_createStageHook = nullptr;

		std::string m_sceneName;
		std::string m_activeSceneFilePath;
		SceneSettings m_settings;
		SceneWorld m_sceneWorld;

		DirectX::SimpleMath::Matrix m_proj = DirectX::SimpleMath::Matrix::Identity;
		ActorID m_cameraID = INVALID_ACTOR_ID;
		CameraController* m_cameraController = nullptr;

		std::unique_ptr<DebugDisplayController> m_debugDisplay;
		bool m_isPlaying = true;
		bool m_hasPlaySnapshot = false;
		nlohmann::json m_playStartSnapshot;
		float m_autoSaveTimer = 0.0f;
	};
}
