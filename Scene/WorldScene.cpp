#include "pch.h"
#include "WorldScene.h"
#include "Assets/AssetRegistry.h"
#include "Camera/CameraController.h"
#include "Camera/DebugCameraMode.h"
#include "Camera/ManualCameraMode.h"
#include "Common/InputManager.h"
#include "Common/StringUtils.h"
#include "Components/AnimatorComponent.h"
#include "Components/UIComponent.h"
#include "Factory/ComponentFactory.h"
#include "System/AudioSystem.h"
#include "System/SceneRenderer.h"
#include <Windows.h>
#include <algorithm>
#include <commdlg.h>
#include <filesystem>
#include <fstream>
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#include "ImGui/ImGuizmo.h"
#endif

namespace HEIN
{
	static bool ParseSceneJsonFile(const std::filesystem::path& filePath, nlohmann::json& outJson)
	{
		std::ifstream file(filePath);
		if (!file.is_open()) return false;
		try
		{
			file.seekg(0, std::ios::end);
			const std::streampos fileSize = file.tellg();
			file.seekg(0, std::ios::beg);
			if (fileSize <= 0) return false;
			nlohmann::json parsed;
			file >> parsed;
			if (parsed.empty()) return false;
			outJson = std::move(parsed);
			return true;
		}
		catch (const std::exception& e)
		{
			OutputDebugStringA(("WorldScene failed to parse JSON (" + StringUtils::PathToUtf8(filePath) + "): ").c_str());
			OutputDebugStringA(e.what());
			OutputDebugStringA("\n");
			return false;
		}
	}

	static bool LoadSceneJsonFromCandidates(
		const std::vector<std::string>& candidates,
		nlohmann::json& outJson,
		std::string* outLoadedPath = nullptr
	)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		if (AssetRegistry* registry = AssetRegistry::GetActiveInstance())
		{
			for (const std::string& candidate : candidates)
			{
				const fs::path resolved = registry->ResolveDiskPath(candidate);
				if (!resolved.empty() && fs::exists(resolved, ec) && ParseSceneJsonFile(resolved, outJson))
				{
					if (outLoadedPath) *outLoadedPath = StringUtils::PathToUtf8(resolved);
					return true;
				}
			}
		}
		for (const std::string& candidate : candidates)
		{
			const fs::path p = StringUtils::Utf8ToPath(candidate);
			if (!fs::exists(p, ec)) continue;
			if (ParseSceneJsonFile(p, outJson))
			{
				if (outLoadedPath) *outLoadedPath = candidate;
				return true;
			}
		}
		return false;
	}

	static std::string ResolveSceneWritePath(const std::string& virtualFilePath)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const std::string target = AssetRegistry::ResolveWritePath(virtualFilePath);
		fs::create_directories(StringUtils::Utf8ToPath(target).parent_path(), ec);
		return target;
	}

	static void WriteSceneTextToPaths(const std::string& content, const std::vector<std::string>& paths)
	{
		for (const std::string& path : paths)
		{
			if (path.empty()) continue;
			std::ofstream out(path);
			if (out.is_open())
			{
				out << content;
			}
		}
	}

	static bool OpenSceneJsonDialog(HWND hwndOwner, nlohmann::json& outJson, std::string* outSelectedPath = nullptr)
	{
		WCHAR szFile[260] = {};
		OPENFILENAMEW ofn = {};
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = hwndOwner;
		ofn.lpstrFile = szFile;
		ofn.nMaxFile = sizeof(szFile) / sizeof(WCHAR);
		ofn.lpstrFilter = L"JSON Files\0*.json\0Scene Files\0*.Scene\0All Files\0*.*\0";
		ofn.nFilterIndex = 1;
		ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
		if (GetOpenFileNameW(&ofn) != TRUE) return false;
		const std::filesystem::path chosen(szFile);
		if (!ParseSceneJsonFile(chosen, outJson)) return false;
		if (outSelectedPath) *outSelectedPath = StringUtils::PathToUtf8(chosen);
		return true;
	}

	static bool SaveSceneJsonDialog(
		HWND hwndOwner,
		const std::string& serializedJson,
		const std::vector<std::string>& mirrorWritePaths
	)
	{
		WCHAR szFile[260] = {};
		OPENFILENAMEW ofn = {};
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = hwndOwner;
		ofn.lpstrFile = szFile;
		ofn.nMaxFile = sizeof(szFile) / sizeof(WCHAR);
		ofn.lpstrFilter = L"JSON Files\0*.json\0Scene Files\0*.Scene\0All Files\0*.*\0";
		ofn.nFilterIndex = 1;
		ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
		ofn.lpstrDefExt = L"json";
		if (GetSaveFileNameW(&ofn) != TRUE) return false;
		{
			std::ofstream chosenFile(szFile);
			if (chosenFile.is_open())
			{
				chosenFile << serializedJson;
			}
		}
		WriteSceneTextToPaths(serializedJson, mirrorWritePaths);
		return true;
	}

	nlohmann::json SceneSettings::Serialize() const
	{
		nlohmann::json j;
		j["SkyboxTexturePath"] = skyboxTexturePath;
		j["EnableSkybox"] = enableSkybox;
		j["EnablePhysics"] = enablePhysics;
		j["EnablePostProcess"] = enablePostProcess;
		j["ResetAudioOnEnter"] = resetAudioOnEnter;
		j["ResetMessengerOnEnter"] = resetMessengerOnEnter;
		j["BgmFadeOutOnExit"] = bgmFadeOutOnExit;
		j["ShowFPS"] = showFPS;
		j["LockCursorInPlay"] = lockCursorInPlay;
		j["SkipShadowIfNoCaster"] = skipShadowIfNoCaster;
		j["ShadowMapWidth"] = shadowMapWidth;
		j["ShadowMapHeight"] = shadowMapHeight;
		j["ClearColor"] = { clearColor[0], clearColor[1], clearColor[2], clearColor[3] };
		if (autoSaveIntervalSeconds > 0.0f)
		{
			j["AutoSaveIntervalSeconds"] = autoSaveIntervalSeconds;
		}
		return j;
	}

	void SceneSettings::Deserialize(const nlohmann::json& data)
	{
		if (!data.is_object()) return;
		if (data.contains("SkyboxTexturePath") && data["SkyboxTexturePath"].is_string())
		{
			skyboxTexturePath = data["SkyboxTexturePath"].get<std::string>();
		}
		if (data.contains("EnableSkybox")) enableSkybox = data["EnableSkybox"].get<bool>();
		if (data.contains("EnablePhysics")) enablePhysics = data["EnablePhysics"].get<bool>();
		if (data.contains("EnablePostProcess")) enablePostProcess = data["EnablePostProcess"].get<bool>();
		if (data.contains("ResetAudioOnEnter")) resetAudioOnEnter = data["ResetAudioOnEnter"].get<bool>();
		if (data.contains("ResetMessengerOnEnter")) resetMessengerOnEnter = data["ResetMessengerOnEnter"].get<bool>();
		if (data.contains("BgmFadeOutOnExit")) bgmFadeOutOnExit = data["BgmFadeOutOnExit"].get<float>();
		if (data.contains("ShowFPS")) showFPS = data["ShowFPS"].get<bool>();
		if (data.contains("LockCursorInPlay")) lockCursorInPlay = data["LockCursorInPlay"].get<bool>();
		if (data.contains("SkipShadowIfNoCaster")) skipShadowIfNoCaster = data["SkipShadowIfNoCaster"].get<bool>();
		if (data.contains("ShadowMapWidth")) shadowMapWidth = data["ShadowMapWidth"].get<UINT>();
		if (data.contains("ShadowMapHeight")) shadowMapHeight = data["ShadowMapHeight"].get<UINT>();
		if (data.contains("ClearColor") && data["ClearColor"].is_array() && data["ClearColor"].size() >= 4)
		{
			clearColor[0] = data["ClearColor"][0].get<float>();
			clearColor[1] = data["ClearColor"][1].get<float>();
			clearColor[2] = data["ClearColor"][2].get<float>();
			clearColor[3] = data["ClearColor"][3].get<float>();
		}
		if (data.contains("AutoSaveIntervalSeconds"))
		{
			autoSaveIntervalSeconds = data["AutoSaveIntervalSeconds"].get<float>();
		}
	}

	ProjectConfig WorldScene::LoadProjectConfig(const std::string& path)
	{
		ProjectConfig cfg;
		nlohmann::json j;
		if (LoadSceneJsonFromCandidates({ path, "Resources/Data/ProjectConfig.json" }, j))
		{
			if (j.contains("ProjectName") && j["ProjectName"].is_string()) cfg.projectName = j["ProjectName"].get<std::string>();
			if (j.contains("StartupScene") && j["StartupScene"].is_string()) cfg.startupScene = j["StartupScene"].get<std::string>();
			if (j.contains("EditorStartupScene") && j["EditorStartupScene"].is_string()) cfg.editorStartupScene = j["EditorStartupScene"].get<std::string>();
			if (j.contains("ScenesDirectory") && j["ScenesDirectory"].is_string()) cfg.scenesDirectory = j["ScenesDirectory"].get<std::string>();
		}
		return cfg;
	}

	bool WorldScene::SaveProjectConfig(const ProjectConfig& config, const std::string& path)
	{
		nlohmann::json j;
		j["ProjectName"] = config.projectName;
		j["StartupScene"] = config.startupScene;
		j["EditorStartupScene"] = config.editorStartupScene;
		j["ScenesDirectory"] = config.scenesDirectory.empty() ? "Resources/Data" : config.scenesDirectory;

		const std::string virtualPath = path.empty() ? "Resources/Data/ProjectConfig.json" : path;
		const std::string targetPath = ResolveSceneWritePath(virtualPath);
		std::ofstream out(StringUtils::Utf8ToPath(targetPath));
		if (!out.is_open())
		{
			return false;
		}
		out << j.dump(4) << "\n";
		return out.good();
	}

	std::function<std::unique_ptr<IScene>(const std::string&)> WorldScene::CreateDefaultFactory()
	{
		return [](const std::string& sceneName) -> std::unique_ptr<IScene>
		{
			return std::make_unique<WorldScene>(sceneName);
		};
	}

	WorldScene::WorldScene(const std::string& sceneName)
		: m_sceneName(sceneName)
	{
	}

	void WorldScene::OnEnter(GameContext& gameContext)
	{
		ComponentFactory::Initialize();

		// Pre-load the scene JSON so SceneSettings configure SceneWorld before systems initialize.
		const ProjectConfig projCfg = LoadProjectConfig();
		const std::string baseDir = projCfg.scenesDirectory.empty() ? "Resources/Data" : projCfg.scenesDirectory;
		std::vector<std::string> candidates;
		if (m_sceneName.find('/') != std::string::npos || m_sceneName.find('\\') != std::string::npos || m_sceneName.ends_with(".json"))
		{
			candidates.push_back(m_sceneName);
		}
		else
		{
			candidates.push_back(baseDir + "/" + m_sceneName + ".json");
			candidates.push_back("Resources/Data/" + m_sceneName + ".json");
			candidates.push_back(baseDir + "/" + m_sceneName + "AutoSave.json");
		}

		nlohmann::json loadedDoc;
		const bool hasLoadedDoc = LoadSceneJsonFromCandidates(candidates, loadedDoc, &m_activeSceneFilePath);
		if (hasLoadedDoc && loadedDoc.contains("SceneSettings"))
		{
			m_settings.Deserialize(loadedDoc["SceneSettings"]);
		}

		SceneWorldConfig worldConfig;
		worldConfig.shadowMapWidth = m_settings.shadowMapWidth;
		worldConfig.shadowMapHeight = m_settings.shadowMapHeight;
		worldConfig.enablePhysicsAndDamage = m_settings.enablePhysics;
		worldConfig.enablePostProcess = m_settings.enablePostProcess;
		worldConfig.enableSkybox = m_settings.enableSkybox;
		worldConfig.resetAudioOnEnter = m_settings.resetAudioOnEnter;
		worldConfig.resetMessengerOnEnter = m_settings.resetMessengerOnEnter;
		worldConfig.skyboxTexturePath = StringUtils::ToWString(m_settings.skyboxTexturePath);

		m_sceneWorld.Initialize(gameContext, worldConfig);
		gameContext.activeViewerActorID = INVALID_ACTOR_ID;
		gameContext.showFPS = m_settings.showFPS;
		gameContext.requestStopPlay = false;
		gameContext.worldTimeScale = 1.0f;
		gameContext.isSimulationPaused = false;
		gameContext.rawDeltaTime = 0.016f;
		gameContext.isGameViewHovered = false;
		m_hasPlaySnapshot = false;
		m_playStartSnapshot.clear();
		m_autoSaveTimer = 0.0f;

		if (hasLoadedDoc)
		{
			LoadActorsFromJson(gameContext, loadedDoc, false);
		}
		else
		{
			RefreshActiveCamera(gameContext);
		}

		const D3D11_VIEWPORT vp = gameContext.deviceResources.GetScreenViewport();
		gameContext.gameViewport = vp;
		UIComponent::SetActiveUIViewport(vp);
		UpdateProjection(vp);

		if (gameContext.isEditorApplication)
		{
			OpenEditor();
			m_isPlaying = false;
			gameContext.isPlaying = false;
			gameContext.isEditorOverlayVisible = true;
			gameContext.isEditorMode = true;
			gameContext.showColliders = true;
			gameContext.showUI = true;
			gameContext.isGameViewFocused = false;
			RestoreCursorToVisibleArrow();
		}
		else
		{
			m_debugDisplay.reset();
			m_isPlaying = true;
			gameContext.isPlaying = true;
			gameContext.isEditorOverlayVisible = false;
			gameContext.isEditorMode = false;
			gameContext.showColliders = false;
			gameContext.showUI = true;
			if (!m_settings.lockCursorInPlay)
			{
				RestoreCursorToVisibleArrow();
			}
		}
	}

	void WorldScene::OnExit(GameContext& gameContext)
	{
		m_sceneWorld.postProcessSystem.ClearRuntimeOverride();
		gameContext.worldTimeScale = 1.0f;
		gameContext.isSimulationPaused = false;
		gameContext.isEditorOverlayVisible = false;
		gameContext.isGameViewHovered = false;
		UnloadEditor(gameContext);
		RestoreCursorToVisibleArrow();
		m_cameraController = nullptr;
		m_cameraID = INVALID_ACTOR_ID;
		m_hasPlaySnapshot = false;
		m_playStartSnapshot.clear();
		m_sceneWorld.Shutdown(gameContext, m_settings.bgmFadeOutOnExit);
	}

	void WorldScene::Update(GameContext& gameContext)
	{
		m_sceneWorld.BindToContext(gameContext);
		ActorManager& actorManager = m_sceneWorld.actorManager;

		float deltaTime = static_cast<float>(gameContext.timer.GetElapsedSeconds());
		if (deltaTime > 0.05f) deltaTime = 0.05f;
		if (deltaTime < 0.0f) deltaTime = 0.0f;
		gameContext.rawDeltaTime = deltaTime;

		m_sceneWorld.postProcessSystem.Update(deltaTime);

		// Quick-save trigger set by any Editor panel or shortcut.
		if (gameContext.requestQuickSaveScene)
		{
			gameContext.requestQuickSaveScene = false;
			SaveScene(gameContext);
		}

		// Dedicated Editor toggle hotkey (F3).
		if (gameContext.isEditorApplication && InputManager::WasActionPressed(gameContext, InputAction::EditorToggle))
		{
			if (!m_debugDisplay)
			{
				OpenEditor();
				m_isPlaying = false;
			}
		}

		const bool wasEditorVisible = (m_debugDisplay && m_debugDisplay->isVisible());
		if (m_debugDisplay)
		{
			m_debugDisplay->Update(gameContext, actorManager);
		}
		const bool isEditorVisible = (m_debugDisplay && m_debugDisplay->isVisible());

		// Resuming fullscreen Play when F3 hides the Editor overlay.
		if (wasEditorVisible && !isEditorVisible)
		{
			m_isPlaying = true;
		}

		if (isEditorVisible)
		{
			HandleEditorActions(gameContext, deltaTime);
		}

		gameContext.isPlaying = m_isPlaying;
		gameContext.isEditorOverlayVisible = isEditorVisible;
		gameContext.isEditorMode = isEditorVisible && !m_isPlaying;
		if (isEditorVisible)
		{
			gameContext.showUI = m_debugDisplay->IsShowUIEnabled();
			gameContext.showColliders = m_debugDisplay->GetDebugUI().IsShowCollidersEnabled();
			gameContext.viewportLayout = m_debugDisplay->GetViewportLayout();
			gameContext.gameViewport = m_debugDisplay->GetDebugUI().GetGameViewport(gameContext);
			gameContext.sceneViewport = m_debugDisplay->GetDebugUI().GetSceneViewport(gameContext);
			gameContext.isSceneViewHovered = m_debugDisplay->GetDebugUI().IsSceneViewHovered();
			gameContext.isGameViewHovered = m_debugDisplay->GetDebugUI().IsGameViewHovered();
		}
		else
		{
			gameContext.showColliders = false;
			gameContext.viewportLayout = EditorViewportLayout::GameViewOnly;
			gameContext.gameViewport = gameContext.deviceResources.GetScreenViewport();
			gameContext.isSceneViewHovered = false;
			gameContext.isGameViewHovered = true;
		}
		UIComponent::SetActiveUIViewport(gameContext.gameViewport);

		// Manage cursor in non-focused Editor mode or non-locked menu scenes; gameplay components own Play cursor lock.
		if ((isEditorVisible && !gameContext.isGameViewFocused) || !m_settings.lockCursorInPlay)
		{
			RestoreCursorToVisibleArrow();
		}

		RefreshActiveCamera(gameContext);
		UpdateProjection(gameContext.gameViewport);

		if (m_isPlaying)
		{
			if (gameContext.isSimulationPaused)
			{
				actorManager.UpdatePausedAll(deltaTime);
			}
			else
			{
				const float timeScale = std::clamp(gameContext.worldTimeScale, 0.0f, 4.0f);
				const float worldDt = deltaTime * timeScale;
				m_sceneWorld.StepSimulation(gameContext, worldDt);

				// Keep the active camera responsive at real-time speed during slow-mo time dilation.
				const float cameraMakeupDt = std::max(0.0f, deltaTime - worldDt);
				if (cameraMakeupDt > 0.0001f && m_cameraController)
				{
					m_cameraController->Update(cameraMakeupDt);
				}

				if (m_cameraController && gameContext.isGameViewFocused && !isEditorVisible)
				{
					m_cameraController->UpdateMouseMode();
				}
			}
		}
		else
		{
			m_sceneWorld.StepPausedEditorPreview();
		}

		actorManager.CleanUpDestroyedActors();
	}

	void WorldScene::Render(GameContext& gameContext)
	{
		m_sceneWorld.BindToContext(gameContext);
		ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext();
		if (!context) return;

		ActorManager& actorManager = m_sceneWorld.actorManager;
		RefreshActiveCamera(gameContext);

		const bool isEditorVisible = (m_debugDisplay && m_debugDisplay->isVisible());
		const D3D11_VIEWPORT activeVp = isEditorVisible
			? m_debugDisplay->GetDebugUI().GetGameViewport(gameContext)
			: gameContext.deviceResources.GetScreenViewport();
		gameContext.gameViewport = activeVp;
		UIComponent::SetActiveUIViewport(activeVp);
		UpdateProjection(activeVp);

		const DirectX::SimpleMath::Matrix view = m_cameraController
			? m_cameraController->GetView()
			: DirectX::SimpleMath::Matrix::CreateLookAt(
				DirectX::SimpleMath::Vector3(0.0f, 3.0f, -8.0f),
				DirectX::SimpleMath::Vector3::Zero,
				DirectX::SimpleMath::Vector3::Up);

		LARGE_INTEGER freq = {};
		LARGE_INTEGER t0 = {}, t1 = {}, t2 = {}, t3 = {};
		QueryPerformanceFrequency(&freq);
		const double toMs = (freq.QuadPart > 0) ? (1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;

		QueryPerformanceCounter(&t0);
		actorManager.DispatchSkinningAll(gameContext);
		QueryPerformanceCounter(&t1);

		SceneShadowPassDesc shadowDesc;
		shadowDesc.actorManager = &actorManager;
		shadowDesc.shadowSystem = &m_sceneWorld.shadowSystem;
		shadowDesc.cameraView = view;
		shadowDesc.cameraFov = m_cameraController ? m_cameraController->GetFov() : DirectX::XM_PI / 4.0f;
		shadowDesc.skipRenderIfNoCaster = m_settings.skipShadowIfNoCaster;
		SceneRenderer::RenderShadowPass(gameContext, context, shadowDesc);
		QueryPerformanceCounter(&t2);

		if (isEditorVisible)
		{
			m_debugDisplay->Render(gameContext, actorManager, m_sceneWorld.skybox.get(), view, m_proj);
		}
		else
		{
			gameContext.isSceneViewPass = false;
			gameContext.showColliders = false;

			SceneMainPassDesc mainDesc;
			mainDesc.actorManager = &actorManager;
			mainDesc.shadowSystem = &m_sceneWorld.shadowSystem;
			mainDesc.postProcessSystem = m_settings.enablePostProcess ? &m_sceneWorld.postProcessSystem : nullptr;
			mainDesc.hdrTarget = m_settings.enablePostProcess ? &m_sceneWorld.postProcessSystem.GetStandaloneHDRTarget() : nullptr;
			mainDesc.skybox = m_sceneWorld.skybox.get();
			mainDesc.outputRTV = gameContext.deviceResources.GetRenderTargetView();
			mainDesc.outputDSV = gameContext.deviceResources.GetDepthStencilView();
			mainDesc.viewport = gameContext.deviceResources.GetScreenViewport();
			mainDesc.view = view;
			mainDesc.proj = m_proj;
			for (int i = 0; i < 4; ++i) mainDesc.clearColor[i] = m_settings.clearColor[i];
			mainDesc.bindOutputTargetWhenNoPostProcess = true;
			mainDesc.clearOutputRTVBeforePostProcess = true;
			mainDesc.draw2D = true;
			mainDesc.drawDebugBefore2D = false;
			mainDesc.flushDebugCollision = true;
			mainDesc.clearDebugCollisionWhenEmpty = true;
			SceneRenderer::RenderMainPass(gameContext, context, mainDesc);
		}
		QueryPerformanceCounter(&t3);

		GameContext::FrameTimingStats::SmoothSample(gameContext.frameTimings.renderSkinMs, static_cast<double>(t1.QuadPart - t0.QuadPart) * toMs);
		GameContext::FrameTimingStats::SmoothSample(gameContext.frameTimings.renderShadowMs, static_cast<double>(t2.QuadPart - t1.QuadPart) * toMs);
		GameContext::FrameTimingStats::SmoothSample(gameContext.frameTimings.renderMainMs, static_cast<double>(t3.QuadPart - t2.QuadPart) * toMs);
	}

	void WorldScene::SaveScene(GameContext& gameContext)
	{
		const std::string serialized = BuildSceneJson(gameContext).dump(4);
		WriteSceneTextToPaths(serialized, GetMirrorSavePaths());
	}

	void WorldScene::OpenEditor()
	{
#if HEIN_WITH_EDITOR
		if (!m_debugDisplay)
		{
			m_debugDisplay = std::make_unique<DebugDisplayController>();
			m_debugDisplay->Initialize();
		}
#endif
	}

	void WorldScene::UnloadEditor(GameContext& gameContext)
	{
		m_debugDisplay.reset();
		m_sceneWorld.actorManager.ReleaseEditorResources();
		if (gameContext.debugCollisionRenderer)
		{
			gameContext.debugCollisionRenderer->Clear();
		}
		gameContext.isEditorMode = false;
		gameContext.showColliders = false;
		gameContext.isGameViewFocused = false;
	}

	void WorldScene::ApplySkyboxFromSettings(GameContext& gameContext)
	{
		if (m_settings.enableSkybox)
		{
			m_sceneWorld.skybox = std::make_unique<Skybox>();
			const std::wstring resolvedSky = m_settings.skyboxTexturePath.empty()
				? L""
				: AssetRegistry::ResolvePathW(StringUtils::ToWString(m_settings.skyboxTexturePath));
			m_sceneWorld.skybox->Initialize(gameContext, resolvedSky.empty() ? nullptr : resolvedSky.c_str());
		}
		else
		{
			m_sceneWorld.skybox.reset();
		}
	}

	void WorldScene::RefreshActiveCamera(GameContext& gameContext)
	{
		ActorManager& actorManager = m_sceneWorld.actorManager;
		Actor* camActor = (m_cameraID != INVALID_ACTOR_ID) ? actorManager.GetActor(m_cameraID) : nullptr;
		m_cameraController = camActor ? camActor->GetComponent<CameraController>() : nullptr;

		if (!m_cameraController)
		{
			for (const auto& pair : actorManager.GetAllActors())
			{
				Actor* candidate = pair.second.get();
				if (!candidate || !candidate->IsActive()) continue;
				if (CameraController* cc = candidate->GetComponent<CameraController>())
				{
					m_cameraID = candidate->GetID();
					m_cameraController = cc;
					break;
				}
			}
		}

		// Guarantee basic engine camera modes exist so newly authored or menu scenes always have a valid view.
		if (m_cameraController && !m_cameraController->GetCurrentCameraMode())
		{
			m_cameraController->RegisterCamera(CameraType::Manual, []() { return std::make_unique<ManualCameraMode>(); });
			m_cameraController->RegisterCamera(CameraType::Debug, []() { return std::make_unique<DebugCameraMode>(); });
			const CameraType desired = m_cameraController->GetSavedCameraType().value_or(CameraType::Manual);
			if (desired == CameraType::Manual || desired == CameraType::Debug)
			{
				m_cameraController->SetFirstCamera(desired);
			}
			else
			{
				m_cameraController->SetFirstCamera(CameraType::Manual);
			}
		}

		gameContext.mainCamera = m_cameraController;
	}

	void WorldScene::UpdateProjection(const D3D11_VIEWPORT& vp)
	{
		const float width = (vp.Width > 1.0f) ? vp.Width : 1280.0f;
		const float height = (vp.Height > 1.0f) ? vp.Height : 720.0f;
		const float aspect = width / height;
		const float fov = m_cameraController ? m_cameraController->GetFov() : DirectX::XM_PI / 4.0f;
		m_proj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(fov, aspect, 0.1f, 5000.0f);
	}

	void WorldScene::HandleEditorActions(GameContext& gameContext, float deltaTime)
	{
#if HEIN_WITH_EDITOR
		if (!m_debugDisplay) return;
		ActorManager& actorManager = m_sceneWorld.actorManager;
		const EditorAction action = m_debugDisplay->GetUIAction();
		const bool stopRequested = (action == EditorAction::StopPressed) || gameContext.requestStopPlay;
		gameContext.requestStopPlay = false;

		if (action == EditorAction::PlayPressed)
		{
			if (!m_isPlaying)
			{
				m_playStartSnapshot = BuildSceneJson(gameContext);
				m_hasPlaySnapshot = !m_playStartSnapshot.empty();
			}
			m_isPlaying = true;
			if (!gameContext.isEditorApplication)
			{
				UnloadEditor(gameContext);
				return;
			}
		}
		else if (stopRequested)
		{
			const bool wasPlaying = m_isPlaying;
			m_isPlaying = false;
			gameContext.isPlaying = false;
			gameContext.isGameViewFocused = false;
			gameContext.isSimulationPaused = false;
			gameContext.worldTimeScale = 1.0f;
			m_sceneWorld.postProcessSystem.ClearRuntimeOverride();
			if (auto* audio = AudioSystem::GetInstance())
			{
				audio->ResetAllDucking();
				audio->StopAllLoopingSFX();
				audio->StopBGM(0.0f);
			}
			if (wasPlaying && m_hasPlaySnapshot && !m_playStartSnapshot.empty())
			{
				LoadActorsFromJson(gameContext, m_playStartSnapshot, false);
				m_hasPlaySnapshot = false;
				m_playStartSnapshot.clear();
			}
			RestoreCursorToVisibleArrow();
		}
		else if (action == EditorAction::SavePressed)
		{
			const std::string serialized = BuildSceneJson(gameContext).dump(4);
			SaveSceneJsonDialog(gameContext.deviceResources.GetWindow(), serialized, GetMirrorSavePaths());
		}
		else if (action == EditorAction::AutoSavePressed)
		{
			SaveScene(gameContext);
		}
		else if (action == EditorAction::LoadPressed)
		{
			nlohmann::json loaded;
			std::string chosenPath;
			if (OpenSceneJsonDialog(gameContext.deviceResources.GetWindow(), loaded, &chosenPath))
			{
				m_activeSceneFilePath = chosenPath;
				m_isPlaying = false;
				m_hasPlaySnapshot = false;
				LoadActorsFromJson(gameContext, loaded, true);
			}
		}
		else if (action == EditorAction::LoadSceneAssetRequested)
		{
			const std::string requestedPath = m_debugDisplay->GetDebugUI().GetRequestedSceneAssetPath();
			nlohmann::json loaded;
			std::string loadedPath;
			if (!requestedPath.empty() && LoadSceneJsonFromCandidates({ requestedPath }, loaded, &loadedPath))
			{
				m_activeSceneFilePath = loadedPath;
				m_sceneName = StringUtils::Utf8ToPath(requestedPath).stem().string();
				m_isPlaying = false;
				m_hasPlaySnapshot = false;
				LoadActorsFromJson(gameContext, loaded, true);
			}
		}
		else if (action == EditorAction::NewScenePressed)
		{
			if (auto* audio = AudioSystem::GetInstance())
			{
				audio->ResetAllDucking();
				audio->StopAllLoopingSFX();
				audio->StopBGM(0.0f);
			}
			gameContext.mainCamera = nullptr;
			m_cameraController = nullptr;
			m_cameraID = INVALID_ACTOR_ID;
			m_debugDisplay->GetDebugUI().SetSelectedActor(nullptr);
			actorManager.ClearAllActors();
			m_isPlaying = false;
			m_hasPlaySnapshot = false;
		}
		else if (action == EditorAction::CreateStagePressed)
		{
			if (s_createStageHook)
			{
				const ActorID createdId = s_createStageHook(actorManager, gameContext);
				if (createdId != INVALID_ACTOR_ID)
				{
					m_debugDisplay->GetDebugUI().SetSelectedActor(actorManager.GetActor(createdId));
				}
			}
		}

		// Optional periodic auto-save while editing (never overwrites during Play Mode).
		if (!m_isPlaying && m_settings.autoSaveIntervalSeconds > 0.0f)
		{
			m_autoSaveTimer += deltaTime;
			if (m_autoSaveTimer >= m_settings.autoSaveIntervalSeconds)
			{
				m_autoSaveTimer = 0.0f;
				SaveScene(gameContext);
			}
		}
#else
		(void)gameContext;
		(void)deltaTime;
#endif
	}

	void WorldScene::LoadActorsFromJson(GameContext& gameContext, const nlohmann::json& doc, bool applySettings)
	{
		if (auto* audio = AudioSystem::GetInstance())
		{
			audio->ResetAllDucking();
			audio->StopAllLoopingSFX();
			audio->StopBGM(0.0f);
		}
		if (m_debugDisplay)
		{
			m_debugDisplay->GetDebugUI().SetSelectedActor(nullptr);
		}

		gameContext.mainCamera = nullptr;
		m_cameraController = nullptr;
		m_cameraID = INVALID_ACTOR_ID;

		if (applySettings && doc.contains("SceneSettings"))
		{
			m_settings.Deserialize(doc["SceneSettings"]);
			ApplySkyboxFromSettings(gameContext);
		}

		ActorManager& actorManager = m_sceneWorld.actorManager;
		actorManager.ClearAllActors();
		actorManager.Deserialize(doc);
		actorManager.InitializeAfterDeserialize(gameContext);

		for (const auto& pair : actorManager.GetAllActors())
		{
			if (pair.second)
			{
				pair.second->Start();
			}
		}

		actorManager.UpdateAllHierarchies();
		RefreshActiveCamera(gameContext);
	}

	nlohmann::json WorldScene::BuildSceneJson(GameContext& gameContext)
	{
		ActorManager& actorManager = m_sceneWorld.actorManager;
		AnimatorComponent::SaveAllLinkedStanceProfiles(actorManager);
		if (s_beforeSaveHook)
		{
			s_beforeSaveHook(actorManager, gameContext);
		}
		nlohmann::json doc = actorManager.Serialize();
		doc["SceneSettings"] = m_settings.Serialize();
		if (s_afterSaveHook)
		{
			s_afterSaveHook(actorManager, gameContext);
		}
		return doc;
	}

	std::vector<std::string> WorldScene::GetMirrorSavePaths() const
	{
		std::vector<std::string> paths;
		if (!m_activeSceneFilePath.empty())
		{
			paths.push_back(m_activeSceneFilePath);
		}
		if (!m_sceneName.empty())
		{
			const ProjectConfig projCfg = LoadProjectConfig();
			const std::string baseDir = projCfg.scenesDirectory.empty() ? "Resources/Data" : projCfg.scenesDirectory;
			const std::string primary = ResolveSceneWritePath(baseDir + "/" + m_sceneName + ".json");
			if (std::find(paths.begin(), paths.end(), primary) == paths.end())
			{
				paths.push_back(primary);
			}
		}
		return paths;
	}

	void WorldScene::RestoreCursorToVisibleArrow()
	{
		::ClipCursor(nullptr);
		if (DirectX::Mouse::Get().GetState().positionMode != DirectX::Mouse::MODE_ABSOLUTE)
		{
			DirectX::Mouse::Get().SetMode(DirectX::Mouse::MODE_ABSOLUTE);
		}
#if HEIN_WITH_EDITOR
		if (ImGui::GetCurrentContext())
		{
			ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
			ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
		}
#endif
		int safety = 0;
		while (::ShowCursor(TRUE) < 0 && safety++ < 16)
		{
		}
	}
}
