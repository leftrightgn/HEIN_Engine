#include "pch.h"
#include "AnimatorComponent.h"
#include "SkinnedModelComponent.h"
#include "TransformComponent.h"
#include "../Animation/DirectionalLocomotionPoseSource.h"
#include "../Entities/Actor.h"
#include "../Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "../ImGui/imgui.h"
#include "../ImGui/imgui_stdlib.h"
#endif
#include <algorithm>
#include <cmath>

namespace HEIN
{
	AnimatorComponent::AnimatorComponent(Actor* owner)
		: IComponent(owner)
		, m_poseSource(std::make_unique<DirectionalLocomotionPoseSource>())
	{
	}

	void AnimatorComponent::SetPoseSource(std::unique_ptr<IPoseSource> source)
	{
		m_poseSource = std::move(source);
		m_boundModel = nullptr;
		m_boundAnimSetVersion = 0;
	}

	DirectionalLocomotionPoseSource* AnimatorComponent::GetDirectionalPoseSource() const noexcept
	{
		return dynamic_cast<DirectionalLocomotionPoseSource*>(m_poseSource.get());
	}

	void AnimatorComponent::PredictFutureTrajectory(
		const DirectX::SimpleMath::Vector3& actorForward,
		const DirectX::SimpleMath::Vector3& actorRight
	)
	{
		static constexpr float kSampleTimes[LocomotionIntent::MAX_TRAJECTORY_SAMPLES] = { 0.15f, 0.30f, 0.45f, 0.60f };

		const DirectX::SimpleMath::Vector3 v0(m_intent.currentVelocity.x, 0.0f, m_intent.currentVelocity.z);
		const DirectX::SimpleMath::Vector3 vd(m_intent.desiredVelocity.x, 0.0f, m_intent.desiredVelocity.z);
		const DirectX::SimpleMath::Vector3 dv = v0 - vd;
		const float k = std::max(0.5f, m_trajectoryResponsiveness);

		DirectX::SimpleMath::Vector3 facingWorld(m_intent.desiredFacing.x, 0.0f, m_intent.desiredFacing.z);
		if (facingWorld.LengthSquared() > 0.0001f)
		{
			facingWorld.Normalize();
		}
		else
		{
			facingWorld = actorForward;
		}
		const DirectX::SimpleMath::Vector3 localFacing(
			facingWorld.Dot(actorRight),
			0.0f,
			facingWorld.Dot(actorForward)
		);

		m_intent.trajectoryCount = LocomotionIntent::MAX_TRAJECTORY_SAMPLES;
		for (uint8_t i = 0; i < LocomotionIntent::MAX_TRAJECTORY_SAMPLES; ++i)
		{
			const float t = kSampleTimes[i];
			// Analytical integral of exponential velocity approach into actor-local coordinates.
			const float decayFactor = (1.0f - std::exp(-k * t)) / k;
			const DirectX::SimpleMath::Vector3 worldDisp = vd * t + dv * decayFactor;
			m_intent.futureTrajectory[i].timeOffset = t;
			m_intent.futureTrajectory[i].position = DirectX::SimpleMath::Vector3(
				worldDisp.Dot(actorRight),
				0.0f,
				worldDisp.Dot(actorForward)
			);
			m_intent.futureTrajectory[i].facing = localFacing;
		}
	}

	void AnimatorComponent::DriveModel(SkinnedModelComponent* model, float deltaTime)
	{
		if (!model || !model->IsVisible() || !m_locomotionDriven || !m_poseSource)
		{
			return;
		}

		auto* directional = GetDirectionalPoseSource();
		const uint32_t currentVersion = model->GetAnimSetVersion();
		if (model != m_boundModel || currentVersion != m_boundAnimSetVersion || (directional && directional->IsConfigDirty()))
		{
			m_poseSource->OnAnimSetChanged(*model);
			m_boundModel = model;
			m_boundAnimSetVersion = currentVersion;
		}

		DirectX::SimpleMath::Vector3 actorForward = DirectX::SimpleMath::Vector3::Forward;
		DirectX::SimpleMath::Vector3 actorRight = DirectX::SimpleMath::Vector3::Right;
		if (m_owner)
		{
			if (auto* tr = m_owner->GetComponent<TransformComponent>())
			{
				actorForward = tr->GetForward();
				actorForward.y = 0.0f;
				if (actorForward.LengthSquared() > 0.0001f) actorForward.Normalize();
				else actorForward = DirectX::SimpleMath::Vector3::Forward;

				actorRight = tr->GetRight();
				actorRight.y = 0.0f;
				if (actorRight.LengthSquared() > 0.0001f) actorRight.Normalize();
				else actorRight = DirectX::SimpleMath::Vector3::Right;
			}
		}

		if (m_autoPredictTrajectory && m_intent.trajectoryCount == 0)
		{
			PredictFutureTrajectory(actorForward, actorRight);
		}

		PoseSourceCommand cmd;
		m_poseSource->Evaluate(deltaTime, m_intent, actorForward, actorRight, cmd);
		if (cmd.hasCommand)
		{
			if (cmd.blendDuration <= 0.0f)
			{
				cmd.blendDuration = m_defaultBlendDuration;
			}
			model->ApplyPoseSourceCommand(cmd);
		}
	}

	nlohmann::json AnimatorComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		data["LocomotionDriven"] = m_locomotionDriven;
		data["AutoPredictTrajectory"] = m_autoPredictTrajectory;
		data["TrajectoryResponsiveness"] = m_trajectoryResponsiveness;
		data["DefaultBlendDuration"] = m_defaultBlendDuration;

		if (auto* directional = GetDirectionalPoseSource())
		{
			const DirectionalLocomotionConfig& cfg = directional->GetConfig();
			nlohmann::json dirJson;
			dirJson["IdleClip"] = cfg.idleClip;
			dirJson["WalkFallbackClip"] = cfg.walkFallbackClip;
			dirJson["WalkClips"] = { cfg.walkClips[0], cfg.walkClips[1], cfg.walkClips[2], cfg.walkClips[3] };
			dirJson["RunClips"] = { cfg.runClips[0], cfg.runClips[1], cfg.runClips[2], cfg.runClips[3] };
			dirJson["SprintTag"] = cfg.sprintTag;
			dirJson["StrafeTag"] = cfg.strafeTag;
			dirJson["MoveSpeedThreshold"] = cfg.moveSpeedThreshold;
			dirJson["BlendDuration"] = cfg.blendDuration;
			data["DirectionalConfig"] = dirJson;
		}
		return data;
	}

	void AnimatorComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);
		if (data.contains("LocomotionDriven")) m_locomotionDriven = data["LocomotionDriven"];
		if (data.contains("AutoPredictTrajectory")) m_autoPredictTrajectory = data["AutoPredictTrajectory"];
		if (data.contains("TrajectoryResponsiveness")) m_trajectoryResponsiveness = data["TrajectoryResponsiveness"];
		if (data.contains("DefaultBlendDuration")) m_defaultBlendDuration = data["DefaultBlendDuration"];

		if (data.contains("DirectionalConfig") && data["DirectionalConfig"].is_object())
		{
			if (!GetDirectionalPoseSource())
			{
				SetPoseSource(std::make_unique<DirectionalLocomotionPoseSource>());
			}
			if (auto* directional = GetDirectionalPoseSource())
			{
				DirectionalLocomotionConfig cfg = directional->GetConfig();
				const nlohmann::json& dirJson = data["DirectionalConfig"];
				if (dirJson.contains("IdleClip")) cfg.idleClip = dirJson["IdleClip"].get<std::string>();
				if (dirJson.contains("WalkFallbackClip")) cfg.walkFallbackClip = dirJson["WalkFallbackClip"].get<std::string>();
				if (dirJson.contains("WalkClips") && dirJson["WalkClips"].is_array())
				{
					for (size_t i = 0; i < 4 && i < dirJson["WalkClips"].size(); ++i)
					{
						cfg.walkClips[i] = dirJson["WalkClips"][i].get<std::string>();
					}
				}
				if (dirJson.contains("RunClips") && dirJson["RunClips"].is_array())
				{
					for (size_t i = 0; i < 4 && i < dirJson["RunClips"].size(); ++i)
					{
						cfg.runClips[i] = dirJson["RunClips"][i].get<std::string>();
					}
				}
				if (dirJson.contains("SprintTag")) cfg.sprintTag = dirJson["SprintTag"].get<std::string>();
				if (dirJson.contains("StrafeTag")) cfg.strafeTag = dirJson["StrafeTag"].get<std::string>();
				if (dirJson.contains("MoveSpeedThreshold")) cfg.moveSpeedThreshold = dirJson["MoveSpeedThreshold"];
				if (dirJson.contains("BlendDuration")) cfg.blendDuration = dirJson["BlendDuration"];
				directional->SetConfig(cfg);
			}
		}
	}

#if HEIN_WITH_EDITOR
	void AnimatorComponent::OnInspectorGUI(GameContext& /*gameContext*/)
	{
		if (ImGui::CollapsingHeader("Animator Component", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Locomotion Driven", &m_locomotionDriven);
			ImGui::Checkbox("Auto Predict Trajectory", &m_autoPredictTrajectory);
			ImGui::DragFloat("Trajectory Responsiveness", &m_trajectoryResponsiveness, 0.25f, 0.5f, 40.0f);
			ImGui::DragFloat("Default Blend Duration", &m_defaultBlendDuration, 0.01f, 0.0f, 1.0f);

			const char* sourceName = m_poseSource ? m_poseSource->GetTypeName() : "None";
			ImGui::Text("Pose Source: %s", sourceName);
			ImGui::Text(
				"Desired Vel: (%.2f, %.2f, %.2f)",
				m_intent.desiredVelocity.x,
				m_intent.desiredVelocity.y,
				m_intent.desiredVelocity.z
			);
			ImGui::Text(
				"Current Vel: (%.2f, %.2f, %.2f)",
				m_intent.currentVelocity.x,
				m_intent.currentVelocity.y,
				m_intent.currentVelocity.z
			);
			ImGui::Text("Required Tags: %s", TagRegistry::Instance().FormatMask(m_intent.requiredTags).c_str());
			ImGui::Text("Trajectory Samples: %u", static_cast<unsigned int>(m_intent.trajectoryCount));

			if (auto* directional = GetDirectionalPoseSource())
			{
				DirectionalLocomotionConfig cfg = directional->GetConfig();
				bool edited = false;
				edited |= ImGui::InputText("Idle Clip", &cfg.idleClip);
				edited |= ImGui::InputText("Walk Fallback Clip", &cfg.walkFallbackClip);
				edited |= ImGui::InputText("Sprint Tag", &cfg.sprintTag);
				edited |= ImGui::InputText("Strafe Tag", &cfg.strafeTag);
				edited |= ImGui::DragFloat("Move Threshold", &cfg.moveSpeedThreshold, 0.01f, 0.0f, 5.0f);
				edited |= ImGui::DragFloat("Locomotion Blend", &cfg.blendDuration, 0.01f, 0.0f, 1.0f);
				if (edited)
				{
					directional->SetConfig(cfg);
				}
			}
		}
	}
#else
	void AnimatorComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif
}
