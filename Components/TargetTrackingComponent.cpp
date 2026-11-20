#include "pch.h"
#include "TargetTrackingComponent.h"
#include "Components/FactionComponent.h"
#include "Components/HealthComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/ActorManager.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif
#include <algorithm>
#include <cfloat>

namespace HEIN
{
	TargetTrackingComponent::TargetTrackingComponent(
		Actor* owner,
		ActorManager* manager,
		HEIN::ActorType targetType
	)
		: IComponent(owner)
		, m_actorManager(manager)
		, m_targetTypeToFind(targetType)
	{
	}

	void TargetTrackingComponent::Start()
	{
		if (!m_actorManager && m_owner)
		{
			m_actorManager = m_owner->GetActorManager();
		}
		m_transform = m_owner ? m_owner->GetComponent<HEIN::TransformComponent>() : nullptr;
	}

	bool TargetTrackingComponent::IsTargetValid(Actor* candidate, float* outDistSq) const
	{
		if (!candidate || !m_owner || candidate == m_owner || !candidate->IsActive())
		{
			return false;
		}

		// Use FactionComponent channel matching when present; fall back to legacy ActorType otherwise
		const FactionComponent* ownerFaction = m_owner->GetComponent<FactionComponent>();
		bool matchesFilter = false;
		if (ownerFaction != nullptr)
		{
			matchesFilter = ownerFaction->IsHostileTo(candidate->GetComponent<FactionComponent>());
		}
		else if (m_targetTypeToFind != ActorType::Default)
		{
			matchesFilter = (candidate->GetActorType() == m_targetTypeToFind);
		}
		if (!matchesFilter)
		{
			return false;
		}

		if (const auto* health = candidate->GetComponent<HealthComponent>())
		{
			if (health->isDead()) return false;
		}

		if (!m_transform) return false;
		const TransformComponent* targetTrans = candidate->GetComponent<TransformComponent>();
		if (!targetTrans) return false;

		const float distSq = DirectX::SimpleMath::Vector3::DistanceSquared(m_transform->GetPosition(), targetTrans->GetPosition());
		const float maxRangeSq = m_maxTrackingRange * m_maxTrackingRange;
		if (distSq > maxRangeSq)
		{
			return false;
		}

		if (outDistSq) *outDistSq = distSq;
		return true;
	}

	void TargetTrackingComponent::RefreshTargetDirectionAndDistance()
	{
		if (m_targetID == INVALID_ACTOR_ID || !m_transform || !m_actorManager)
		{
			m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
			m_distanceToTarget = 0.0f;
			return;
		}

		Actor* target = m_actorManager->GetActor(m_targetID);
		TransformComponent* targetTrans = target ? target->GetComponent<TransformComponent>() : nullptr;
		if (!target || !targetTrans)
		{
			m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
			m_distanceToTarget = 0.0f;
			return;
		}

		DirectX::SimpleMath::Vector3 dir = targetTrans->GetPosition() - m_transform->GetPosition();
		m_distanceToTarget = dir.Length();
		dir.y = 0.0f;
		if (dir.LengthSquared() > 0.001f)
		{
			dir.Normalize();
			m_dirToTarget = dir;
		}
		else
		{
			m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
		}
	}

	void TargetTrackingComponent::SetTargetID(ActorID id)
	{
		m_targetID = id;
		if (m_targetID == INVALID_ACTOR_ID)
		{
			m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
			m_distanceToTarget = 0.0f;
			return;
		}
		// Compute direction immediately so other components never read zero on frame one
		if (!m_transform && m_owner) m_transform = m_owner->GetComponent<TransformComponent>();
		if (!m_actorManager && m_owner) m_actorManager = m_owner->GetActorManager();
		RefreshTargetDirectionAndDistance();
	}

	HEIN::ActorID TargetTrackingComponent::FindBestTarget() const
	{
		if (m_actorManager == nullptr || m_transform == nullptr || m_owner == nullptr)
		{
			return HEIN::INVALID_ACTOR_ID;
		}

		HEIN::ActorID closestTargetID = HEIN::INVALID_ACTOR_ID;
		float minDistanceSq = FLT_MAX;
		const FactionComponent* ownerFaction = m_owner->GetComponent<FactionComponent>();

		if (ownerFaction != nullptr)
		{
			// Fast path: scan only active actors with a FactionComponent instead of every prop in the scene
			for (FactionComponent* candFaction : m_actorManager->GetActiveComponents<FactionComponent>())
			{
				if (!candFaction) continue;
				Actor* candidate = candFaction->GetOwner();
				float distSq = 0.0f;
				if (IsTargetValid(candidate, &distSq) && distSq < minDistanceSq)
				{
					minDistanceSq = distSq;
					closestTargetID = candidate->GetID();
				}
			}
			return closestTargetID;
		}

		const auto& allActors = m_actorManager->GetAllActors();
		for (const auto& actorPair : allActors)
		{
			Actor* candidate = actorPair.second.get();
			float distSq = 0.0f;
			if (IsTargetValid(candidate, &distSq) && distSq < minDistanceSq)
			{
				minDistanceSq = distSq;
				closestTargetID = candidate->GetID();
			}
		}
		return closestTargetID;
	}

	void TargetTrackingComponent::Update(float deltaTime)
	{
		if (!m_transform && m_owner) m_transform = m_owner->GetComponent<HEIN::TransformComponent>();
		if (!m_actorManager && m_owner) m_actorManager = m_owner->GetActorManager();
		if (!m_transform || !m_actorManager) return;

		// Re-check current target every frame in case it died, moved out of range, or got locked
		float currentDistSq = 0.0f;
		if (m_targetID != INVALID_ACTOR_ID)
		{
			Actor* target = m_actorManager->GetActor(m_targetID);
			if (!IsTargetValid(target, &currentDistSq))
			{
				m_targetID = INVALID_ACTOR_ID;
				if (!m_autoAcquire)
				{
					m_isLockedOn = false;
				}
			}
		}

		if (m_isLockedOn || m_autoAcquire)
		{
			if (m_targetID == INVALID_ACTOR_ID)
			{
				m_targetID = FindBestTarget();
				m_retargetTimer = 0.0f;
				if (m_targetID == INVALID_ACTOR_ID)
				{
					m_isLockedOn = false;
				}
				else if (m_autoAcquire)
				{
					m_isLockedOn = true;
				}
			}
			else if (m_autoAcquire && m_retargetInterval > 0.0f)
			{
				m_retargetTimer += deltaTime;
				if (m_retargetTimer >= m_retargetInterval)
				{
					m_retargetTimer = 0.0f;
					ActorID bestID = FindBestTarget();
					if (bestID != INVALID_ACTOR_ID && bestID != m_targetID)
					{
						float bestDistSq = 0.0f;
						Actor* bestActor = m_actorManager->GetActor(bestID);
						if (IsTargetValid(bestActor, &bestDistSq))
						{
							// Only switch targets if the new threat is noticeably closer (prevents rapid flipping in crowds)
							const float hyst = std::clamp(m_switchHysteresis, 0.1f, 1.0f);
							if (bestDistSq < currentDistSq * (hyst * hyst))
							{
								m_targetID = bestID;
							}
						}
					}
				}
			}
		}
		else
		{
			m_targetID = INVALID_ACTOR_ID;
		}

		RefreshTargetDirectionAndDistance();
	}

	nlohmann::json TargetTrackingComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		data["TargetType"] = static_cast<int>(m_targetTypeToFind);
		data["MaxTrackingRange"] = m_maxTrackingRange;
		data["AutoAcquire"] = m_autoAcquire;
		data["RetargetInterval"] = m_retargetInterval;
		data["SwitchHysteresis"] = m_switchHysteresis;
		return data;
	}

	void TargetTrackingComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);
		if (data.contains("TargetType")) m_targetTypeToFind = static_cast<ActorType>(data["TargetType"]);
		if (data.contains("MaxTrackingRange") && data["MaxTrackingRange"].is_number())
		{
			m_maxTrackingRange = std::max(1.0f, data["MaxTrackingRange"].get<float>());
		}
		if (data.contains("AutoAcquire") && data["AutoAcquire"].is_boolean())
		{
			m_autoAcquire = data["AutoAcquire"].get<bool>();
		}
		if (data.contains("RetargetInterval") && data["RetargetInterval"].is_number())
		{
			m_retargetInterval = std::max(0.0f, data["RetargetInterval"].get<float>());
		}
		if (data.contains("SwitchHysteresis") && data["SwitchHysteresis"].is_number())
		{
			m_switchHysteresis = std::clamp(data["SwitchHysteresis"].get<float>(), 0.1f, 1.0f);
		}
	}

#if HEIN_WITH_EDITOR
	void TargetTrackingComponent::OnInspectorGUI(GameContext& /*gameContext*/)
	{
		if (ImGui::CollapsingHeader("TargetTrackingComponent", ImGuiTreeNodeFlags_DefaultOpen))
		{
			int type = static_cast<int>(m_targetTypeToFind);
			if (ImGui::Combo("Legacy Filter Type", &type, "Default (0)\0Type 1\0Type 2\0Type 3\0Type 4\0Type 5\0\0"))
			{
				m_targetTypeToFind = static_cast<ActorType>(type);
			}
			ImGui::TextDisabled("Note: FactionComponent overrides Legacy Filter Type when present.");
			ImGui::DragFloat("Max Tracking Range", &m_maxTrackingRange, 1.0f, 1.0f, 5000.0f);
			ImGui::Checkbox("Auto Acquire Hostile", &m_autoAcquire);
			ImGui::DragFloat("Retarget Interval (s)", &m_retargetInterval, 0.05f, 0.0f, 5.0f);
			ImGui::SliderFloat("Switch Hysteresis", &m_switchHysteresis, 0.1f, 1.0f);
			ImGui::Text("Is Locked On: %s | Target ID: %u", m_isLockedOn ? "True" : "False", m_targetID);
			ImGui::Text("Distance: %.2f", m_distanceToTarget);
		}
	}
#else
	void TargetTrackingComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif
} // namespace HEIN
