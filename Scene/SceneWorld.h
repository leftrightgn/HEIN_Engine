#pragma once
#include "Assets/AssetRegistry.h"
#include "Effect/Skybox.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#include "Message/Messenger.h"
#include "System/AudioSystem.h"
#include "System/PhysicsSystem.h"
#include "System/PostProcessSystem.h"
#include "System/ShadowSystem.h"
#include "System/SkeletalColliderSystem.h"
#include "System/WindFieldSystem.h"
#include <functional>
#include <memory>
#include <string>

namespace HEIN
{
	struct SceneWorldConfig
	{
		UINT shadowMapWidth = 2048;
		UINT shadowMapHeight = 2048;
		bool enablePhysicsAndDamage = true;
		bool enablePostProcess = true;
		bool enableSkybox = true;
		bool resetAudioOnEnter = true;
		bool resetMessengerOnEnter = true;
		std::wstring skyboxTexturePath;
	};

	/**
	 * @class SceneWorld
	 * @brief Reusable engine-level world container bundling ECS actors, physics, skeletal colliders,
	 * damage resolution, shadows, post-processing, and skybox lifecycle so scenes stay focused on game flow.
	 */
	class SceneWorld
	{
	public:
		using TriggerOverlapHandler = std::function<void(const TriggerEventPayLoad&, ActorManager&)>;
		inline static TriggerOverlapHandler s_globalTriggerHandler = nullptr;
		static void SetGlobalTriggerHandler(TriggerOverlapHandler handler) { s_globalTriggerHandler = std::move(handler); }

		ActorManager actorManager;
		PhysicsSystem physicsSystem;
		SkeletalColliderSystem skeletalColliderSystem;
		ShadowSystem shadowSystem;
		PostProcessSystem postProcessSystem;
		WindFieldSystem windFieldSystem;
		std::unique_ptr<Skybox> skybox;

		void Initialize(GameContext& gameContext, const SceneWorldConfig& config = SceneWorldConfig{})
		{
			m_hasPostProcess = config.enablePostProcess;
			m_hasPhysicsAndDamage = config.enablePhysicsAndDamage;

			if (gameContext.eventManager)
			{
				gameContext.eventManager->ClearTriggerListeners();
			}

			if (config.resetAudioOnEnter)
			{
				if (auto* audio = AudioSystem::GetInstance())
				{
					audio->ResetAllDucking();
					audio->StopAllLoopingSFX();
					audio->StopBGM(0.0f);
				}
			}

			actorManager.ClearAllActors();

			if (auto* messenger = Messenger::GetInstance())
			{
				if (config.resetMessengerOnEnter)
				{
					messenger->Reset();
				}
				gameContext.messenger = messenger;
			}

			if (ID3D11Device* device = gameContext.deviceResources.GetD3DDevice())
			{
				shadowSystem.Initialize(device, config.shadowMapWidth, config.shadowMapHeight);
				if (config.enablePostProcess)
				{
					postProcessSystem.Initialize(device);
				}
				windFieldSystem.Initialize(device);
			}

			if (config.enableSkybox)
			{
				skybox = std::make_unique<Skybox>();
				const std::wstring resolvedSky = config.skyboxTexturePath.empty()
					? L""
					: AssetRegistry::ResolvePathW(config.skyboxTexturePath);
				skybox->Initialize(gameContext, resolvedSky.empty() ? nullptr : resolvedSky.c_str());
			}
			else
			{
				skybox.reset();
			}

			BindToContext(gameContext);

			if (config.enablePhysicsAndDamage && gameContext.eventManager)
			{
				gameContext.eventManager->AddTriggerListener([this](const TriggerEventPayLoad& payLoad)
				{
					if (s_globalTriggerHandler)
					{
						s_globalTriggerHandler(payLoad, actorManager);
					}
				});
			}
		}

		void BindToContext(GameContext& gameContext)
		{
			actorManager.SetGameContext(&gameContext);
			gameContext.actorManager = &actorManager;
			gameContext.shadowSystem = &shadowSystem;
			if (m_hasPostProcess)
			{
				gameContext.postProcessSystem = &postProcessSystem;
			}
			gameContext.windFieldSystem = &windFieldSystem;
		}

		// Executes one deterministic phased simulation step:
		// Intent -> State/Loadout -> Locomotion -> Animation -> Physics Movement -> Hierarchy -> Post-Physics IK/Sockets -> Skeletal Colliders -> Collisions -> Final Hierarchy.
		void StepSimulation(GameContext& gameContext, float deltaTime)
		{
			LARGE_INTEGER freq = {};
			LARGE_INTEGER t0 = {}, t1 = {}, t2 = {}, t3 = {}, t4 = {};
			QueryPerformanceFrequency(&freq);
			const double toMs = (freq.QuadPart > 0) ? (1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;

			QueryPerformanceCounter(&t0);
			windFieldSystem.StepTime(deltaTime);
			actorManager.UpdateAll(deltaTime);
			QueryPerformanceCounter(&t1);
			if (m_hasPhysicsAndDamage)
			{
				physicsSystem.UpdateMovement(gameContext, actorManager, deltaTime);
			}
			actorManager.UpdateAllHierarchies();
			QueryPerformanceCounter(&t2);
			actorManager.LateUpdateAll(deltaTime);
			QueryPerformanceCounter(&t3);
			if (m_hasPhysicsAndDamage)
			{
				skeletalColliderSystem.SyncAll(actorManager);
				physicsSystem.UpdateCollisions(gameContext, actorManager, deltaTime);
				actorManager.UpdateAllHierarchies();
			}
			QueryPerformanceCounter(&t4);

			GameContext::FrameTimingStats::SmoothSample(gameContext.frameTimings.simActorMs, static_cast<double>(t1.QuadPart - t0.QuadPart) * toMs);
			GameContext::FrameTimingStats::SmoothSample(gameContext.frameTimings.simPhysMoveMs, static_cast<double>(t2.QuadPart - t1.QuadPart) * toMs);
			GameContext::FrameTimingStats::SmoothSample(gameContext.frameTimings.simLateIKMs, static_cast<double>(t3.QuadPart - t2.QuadPart) * toMs);
			GameContext::FrameTimingStats::SmoothSample(gameContext.frameTimings.simPhysColMs, static_cast<double>(t4.QuadPart - t3.QuadPart) * toMs);
		}

		// Updates scene hierarchies, sockets, Foot IK, and skeletal colliders while paused in Editor mode.
		void StepPausedEditorPreview()
		{
			actorManager.UpdateAllHierarchies();
			actorManager.LateUpdateAll(0.0f);
			skeletalColliderSystem.SyncAll(actorManager);
		}

		void Shutdown(GameContext& gameContext, float bgmFadeOutSeconds = 0.0f)
		{
			if (gameContext.eventManager)
			{
				gameContext.eventManager->ClearTriggerListeners();
			}

			gameContext.mainCamera = nullptr;

			if (auto* audio = AudioSystem::GetInstance())
			{
				audio->ResetAllDucking();
				audio->StopAllLoopingSFX();
				audio->StopBGM(bgmFadeOutSeconds);
			}

			actorManager.ClearAllActors();

			if (auto* messenger = Messenger::GetInstance())
			{
				messenger->ClearDelayedMessages();
			}

			skybox.reset();
			shadowSystem.Release();
			if (m_hasPostProcess)
			{
				postProcessSystem.Release();
			}
			windFieldSystem.Release();

			actorManager.SetGameContext(nullptr);
			if (gameContext.actorManager == &actorManager) gameContext.actorManager = nullptr;
			if (gameContext.shadowSystem == &shadowSystem) gameContext.shadowSystem = nullptr;
			if (gameContext.postProcessSystem == &postProcessSystem) gameContext.postProcessSystem = nullptr;
			if (gameContext.windFieldSystem == &windFieldSystem) gameContext.windFieldSystem = nullptr;

			if (ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext())
			{
				context->ClearState();
				context->Flush();
			}
		}

	private:
		bool m_hasPostProcess = false;
		bool m_hasPhysicsAndDamage = false;
	};
}
