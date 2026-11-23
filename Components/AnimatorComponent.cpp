#include "pch.h"
#include "AnimatorComponent.h"
#include "SkinnedModelComponent.h"
#include "TransformComponent.h"
#include "../Animation/DirectionalLocomotionPoseSource.h"
#include "../Animation/MotionMatchingPoseSource.h"
#include "../Common/StringUtils.h"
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

	void AnimatorComponent::SetPoseSourceType(PoseSourceType type)
	{
		if (m_poseSourceType == type && m_poseSource != nullptr) return;
		m_poseSourceType = type;
		if (type == PoseSourceType::MotionMatching)
		{
			SetPoseSource(std::make_unique<MotionMatchingPoseSource>());
		}
		else
		{
			SetPoseSource(std::make_unique<DirectionalLocomotionPoseSource>());
		}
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

	MotionMatchingPoseSource* AnimatorComponent::GetMotionMatchingPoseSource() const noexcept
	{
		return dynamic_cast<MotionMatchingPoseSource*>(m_poseSource.get());
	}

	bool AnimatorComponent::HasRootMotionLocomotion() const noexcept
	{
		const auto* motionMatching = GetMotionMatchingPoseSource();
		return motionMatching != nullptr && motionMatching->HasRootMotionClips();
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
		auto* motionMatching = GetMotionMatchingPoseSource();
		const uint32_t currentVersion = model->GetAnimSetVersion();
		const bool sourceDirty =
			(directional && directional->IsConfigDirty()) ||
			(motionMatching && motionMatching->IsConfigDirty());
		if (model != m_boundModel || currentVersion != m_boundAnimSetVersion || sourceDirty)
		{
			m_poseSource->OnAnimSetChanged(*model);
			m_boundModel = model;
			m_boundAnimSetVersion = currentVersion;
		}

		DirectX::SimpleMath::Vector3 actorForward = DirectX::SimpleMath::Vector3::Forward;
		DirectX::SimpleMath::Vector3 actorRight = DirectX::SimpleMath::Vector3::Right;
		DirectX::SimpleMath::Vector3 actorScale = DirectX::SimpleMath::Vector3::One;
		if (m_owner)
		{
			if (auto* tr = m_owner->GetComponent<TransformComponent>())
			{
				actorScale = tr->GetScale();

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

		PoseQueryContext context;
		context.boneCount = model->GetBoneCount();
		if (model->HasEvaluatedPose())
		{
			context.currentPose = &model->GetCurrentFinalPose();
		}
		const std::vector<int>& parentVec = model->GetParentBoneIndices();
		context.parentBoneIndices = (parentVec.size() == context.boneCount) ? parentVec.data() : nullptr;
		context.currentClip = model->GetCurrentClipHandle();
		context.currentAnimTime = model->GetCurrentAnimationTime();
		context.currentClipDuration = model->GetCurrentAnimationDuration();
		context.currentClipLooping = model->IsCurrentAnimationLooping();
		// Wrap looping playback time into [0, duration) so pose-search distance checks match loop seam phase.
		if (context.currentClipLooping && context.currentClipDuration > 0.0001f)
		{
			context.currentAnimTime = std::fmod(context.currentAnimTime, context.currentClipDuration);
			if (context.currentAnimTime < 0.0f)
			{
				context.currentAnimTime += context.currentClipDuration;
			}
		}
		context.actorScale = actorScale;

		PoseSourceCommand cmd;
		m_poseSource->Evaluate(deltaTime, m_intent, actorForward, actorRight, context, cmd);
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
		data["PoseSourceType"] = (m_poseSourceType == PoseSourceType::MotionMatching) ? "MotionMatching" : "Directional";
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
		else if (auto* motionMatching = GetMotionMatchingPoseSource())
		{
			const MotionMatchingConfig& cfg = motionMatching->GetConfig();
			nlohmann::json mmJson;
			mmJson["FeatureBoneA"] = StringUtils::ToString(cfg.featureBoneAName);
			mmJson["FeatureBoneB"] = StringUtils::ToString(cfg.featureBoneBName);
			mmJson["SampleRateHz"] = cfg.sampleRateHz;
			mmJson["SearchInterval"] = cfg.searchInterval;
			mmJson["BlendDuration"] = cfg.blendDuration;
			mmJson["ContinuingPoseCostBias"] = cfg.continuingPoseCostBias;
			mmJson["MinSameClipJumpDelta"] = cfg.minSameClipJumpDelta;
			mmJson["DefaultWalkSpeed"] = cfg.defaultWalkSpeed;
			mmJson["DefaultRunSpeed"] = cfg.defaultRunSpeed;
			mmJson["TrajectoryPositionWeight"] = cfg.trajectoryPositionWeight;
			mmJson["TrajectoryFacingWeight"] = cfg.trajectoryFacingWeight;
			mmJson["RootVelocityWeight"] = cfg.rootVelocityWeight;
			mmJson["BonePositionWeight"] = cfg.bonePositionWeight;
			mmJson["BoneVelocityWeight"] = cfg.boneVelocityWeight;
			mmJson["VelocityChangeTrigger"] = cfg.velocityChangeTrigger;

			if (!cfg.clipEntries.empty())
			{
				nlohmann::json clipsArr = nlohmann::json::array();
				for (const MotionClipEntry& entry : cfg.clipEntries)
				{
					nlohmann::json entryJson;
					entryJson["ClipName"] = entry.clipName;
					entryJson["Tags"] = entry.tags;
					entryJson["FallbackVelocity"] = {
						entry.fallbackLocalVelocity.x,
						entry.fallbackLocalVelocity.y,
						entry.fallbackLocalVelocity.z
					};
					entryJson["Looping"] = entry.looping;
					entryJson["CostBias"] = entry.costBias;
					clipsArr.push_back(entryJson);
				}
				mmJson["ClipEntries"] = clipsArr;
			}
			data["MotionMatchingConfig"] = mmJson;
		}
		return data;
	}

	void AnimatorComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);
		if (data.contains("PoseSourceType"))
		{
			const std::string typeStr = data["PoseSourceType"].get<std::string>();
			SetPoseSourceType(typeStr == "MotionMatching" ? PoseSourceType::MotionMatching : PoseSourceType::Directional);
		}
		if (data.contains("LocomotionDriven")) m_locomotionDriven = data["LocomotionDriven"];
		if (data.contains("AutoPredictTrajectory")) m_autoPredictTrajectory = data["AutoPredictTrajectory"];
		if (data.contains("TrajectoryResponsiveness")) m_trajectoryResponsiveness = data["TrajectoryResponsiveness"];
		if (data.contains("DefaultBlendDuration")) m_defaultBlendDuration = data["DefaultBlendDuration"];

		if (data.contains("DirectionalConfig") && data["DirectionalConfig"].is_object())
		{
			if (!GetDirectionalPoseSource())
			{
				SetPoseSourceType(PoseSourceType::Directional);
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
		else if (data.contains("MotionMatchingConfig") && data["MotionMatchingConfig"].is_object())
		{
			if (!GetMotionMatchingPoseSource())
			{
				SetPoseSourceType(PoseSourceType::MotionMatching);
			}
			if (auto* motionMatching = GetMotionMatchingPoseSource())
			{
				MotionMatchingConfig cfg = motionMatching->GetConfig();
				const nlohmann::json& mmJson = data["MotionMatchingConfig"];
				if (mmJson.contains("FeatureBoneA")) cfg.featureBoneAName = StringUtils::ToWString(mmJson["FeatureBoneA"].get<std::string>());
				if (mmJson.contains("FeatureBoneB")) cfg.featureBoneBName = StringUtils::ToWString(mmJson["FeatureBoneB"].get<std::string>());
				if (mmJson.contains("SampleRateHz")) cfg.sampleRateHz = mmJson["SampleRateHz"];
				if (mmJson.contains("SearchInterval")) cfg.searchInterval = mmJson["SearchInterval"];
				if (mmJson.contains("BlendDuration")) cfg.blendDuration = mmJson["BlendDuration"];
				if (mmJson.contains("ContinuingPoseCostBias")) cfg.continuingPoseCostBias = mmJson["ContinuingPoseCostBias"];
				if (mmJson.contains("MinSameClipJumpDelta")) cfg.minSameClipJumpDelta = mmJson["MinSameClipJumpDelta"];
				if (mmJson.contains("DefaultWalkSpeed")) cfg.defaultWalkSpeed = mmJson["DefaultWalkSpeed"];
				if (mmJson.contains("DefaultRunSpeed")) cfg.defaultRunSpeed = mmJson["DefaultRunSpeed"];
				if (mmJson.contains("TrajectoryPositionWeight")) cfg.trajectoryPositionWeight = mmJson["TrajectoryPositionWeight"];
				if (mmJson.contains("TrajectoryFacingWeight")) cfg.trajectoryFacingWeight = mmJson["TrajectoryFacingWeight"];
				if (mmJson.contains("RootVelocityWeight")) cfg.rootVelocityWeight = mmJson["RootVelocityWeight"];
				if (mmJson.contains("BonePositionWeight")) cfg.bonePositionWeight = mmJson["BonePositionWeight"];
				if (mmJson.contains("BoneVelocityWeight")) cfg.boneVelocityWeight = mmJson["BoneVelocityWeight"];
				if (mmJson.contains("VelocityChangeTrigger")) cfg.velocityChangeTrigger = mmJson["VelocityChangeTrigger"];

				if (mmJson.contains("ClipEntries") && mmJson["ClipEntries"].is_array())
				{
					cfg.clipEntries.clear();
					for (const auto& entryJson : mmJson["ClipEntries"])
					{
						if (!entryJson.is_object()) continue;
						MotionClipEntry entry;
						if (entryJson.contains("ClipName")) entry.clipName = entryJson["ClipName"].get<std::string>();
						if (entryJson.contains("Tags") && entryJson["Tags"].is_array())
						{
							for (const auto& tagVal : entryJson["Tags"])
							{
								entry.tags.push_back(tagVal.get<std::string>());
							}
						}
						if (entryJson.contains("FallbackVelocity") && entryJson["FallbackVelocity"].is_array() && entryJson["FallbackVelocity"].size() >= 3)
						{
							entry.fallbackLocalVelocity.x = entryJson["FallbackVelocity"][0];
							entry.fallbackLocalVelocity.y = entryJson["FallbackVelocity"][1];
							entry.fallbackLocalVelocity.z = entryJson["FallbackVelocity"][2];
						}
						if (entryJson.contains("Looping")) entry.looping = entryJson["Looping"];
						if (entryJson.contains("CostBias")) entry.costBias = entryJson["CostBias"];
						cfg.clipEntries.push_back(std::move(entry));
					}
				}
				motionMatching->SetConfig(cfg);
			}
		}
	}

#if HEIN_WITH_EDITOR
	void AnimatorComponent::OnInspectorGUI(GameContext& /*gameContext*/)
	{
		if (ImGui::CollapsingHeader("Animator Component", ImGuiTreeNodeFlags_DefaultOpen))
		{
			int modeIndex = static_cast<int>(m_poseSourceType);
			const char* modeLabels[] = { "Directional (8-Way)", "Motion Matching (Pose Search)" };
			if (ImGui::Combo("Pose Source Mode", &modeIndex, modeLabels, 2))
			{
				SetPoseSourceType(static_cast<PoseSourceType>(modeIndex));
			}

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
			else if (auto* motionMatching = GetMotionMatchingPoseSource())
			{
				const MotionDatabase& db = motionMatching->GetDatabase();
				const MotionQueryResult& lastMatch = motionMatching->GetLastQueryResult();
				ImGui::Separator();
				ImGui::Text("Indexed Clips: %u | Pose Frames: %zu", db.GetIndexedClipCount(), db.GetFrameCount());
				if (lastMatch.found)
				{
					SkinnedModelComponent* activeModel = nullptr;
					if (m_owner)
					{
						for (SkinnedModelComponent* candidate : m_owner->GetComponents<SkinnedModelComponent>())
						{
							if (candidate && candidate->IsVisible())
							{
								activeModel = candidate;
								break;
							}
						}
						if (!activeModel)
						{
							activeModel = m_owner->GetComponent<SkinnedModelComponent>();
						}
					}
					const std::string matchedClipName = activeModel ? activeModel->GetClipName(lastMatch.clip) : std::string();
					if (!matchedClipName.empty())
					{
						ImGui::Text(
							"Last Match: %s @ %.2fs (Cost: %.3f)",
							matchedClipName.c_str(),
							lastMatch.time,
							lastMatch.bestCost
						);
					}
					else
					{
						ImGui::Text(
							"Last Match: Slot %u @ %.2fs (Cost: %.3f)",
							static_cast<unsigned int>(lastMatch.clip.index),
							lastMatch.time,
							lastMatch.bestCost
						);
					}
				}
				else
				{
					ImGui::TextUnformatted("Last Match: None");
				}

				MotionMatchingConfig& cfg = motionMatching->EditConfig();
				bool rebuildNeeded = false;
				rebuildNeeded |= ImGui::DragFloat("Sample Rate (Hz)", &cfg.sampleRateHz, 1.0f, 10.0f, 120.0f);
				ImGui::DragFloat("Search Interval", &cfg.searchInterval, 0.01f, 0.01f, 0.5f);
				ImGui::DragFloat("MM Blend Duration", &cfg.blendDuration, 0.01f, 0.0f, 1.0f);
				ImGui::DragFloat("Continuing Bias", &cfg.continuingPoseCostBias, 0.01f, -2.0f, 0.0f);
				ImGui::DragFloat("Min Jump Delta", &cfg.minSameClipJumpDelta, 0.01f, 0.0f, 1.0f);
				rebuildNeeded |= ImGui::DragFloat("Default Walk Speed", &cfg.defaultWalkSpeed, 0.5f, 0.5f, 200.0f);
				rebuildNeeded |= ImGui::DragFloat("Default Run Speed", &cfg.defaultRunSpeed, 0.5f, 0.5f, 200.0f);
				rebuildNeeded |= ImGui::DragFloat("Trajectory Pos Weight", &cfg.trajectoryPositionWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Trajectory Facing Weight", &cfg.trajectoryFacingWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Root Vel Weight", &cfg.rootVelocityWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Bone Pos Weight", &cfg.bonePositionWeight, 0.05f, 0.0f, 10.0f);
				rebuildNeeded |= ImGui::DragFloat("Bone Vel Weight", &cfg.boneVelocityWeight, 0.05f, 0.0f, 10.0f);
				ImGui::DragFloat("Vel Change Trigger", &cfg.velocityChangeTrigger, 0.05f, 0.1f, 20.0f);

				if (rebuildNeeded || ImGui::Button("Rebuild Pose Database"))
				{
					motionMatching->MarkConfigDirty();
				}
			}
		}
	}
#else
	void AnimatorComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif
}
