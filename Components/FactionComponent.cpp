#include "pch.h"
#include "FactionComponent.h"
#include "Components/HealthComponent.h"
#include "Components/TransformComponent.h"
#include "Entities/ActorManager.h"
#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstring>
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif

namespace HEIN
{
	std::array<std::string, FactionComponent::kMaxDisplayedChannels> FactionComponent::s_channelNames = {
		"Channel 0 (Team A)",
		"Channel 1 (Team B)",
		"Channel 2",
		"Channel 3",
		"Channel 4",
		"Channel 5",
		"Channel 6",
		"Channel 7"
	};

	static const std::string kFallbackChannelName = "Channel";

	void FactionComponent::SetChannelName(size_t bitIndex, const std::string& name)
	{
		if (bitIndex < kMaxDisplayedChannels && !name.empty())
		{
			s_channelNames[bitIndex] = name;
		}
	}

	const std::string& FactionComponent::GetChannelName(size_t bitIndex)
	{
		if (bitIndex < kMaxDisplayedChannels)
		{
			return s_channelNames[bitIndex];
		}
		return kFallbackChannelName;
	}

	FactionComponent::FactionComponent(Actor* owner, ActorManager* manager)
		: IComponent(owner)
		, m_actorManager(manager)
	{
	}

	void FactionComponent::Start()
	{
		if (!m_actorManager && m_owner)
		{
			m_actorManager = m_owner->GetActorManager();
		}
		m_transform = m_owner ? m_owner->GetComponent<TransformComponent>() : nullptr;
	}

	bool FactionComponent::IsTargetValid(Actor* candidate, float* outDistSq) const
	{
		if (!candidate || !m_owner || candidate == m_owner || !candidate->IsActive())
		{
			return false;
		}
		if (!IsHostileTo(candidate->GetComponent<FactionComponent>()))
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

	void FactionComponent::RefreshTargetDirectionAndDistance()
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

	void FactionComponent::SetTargetID(ActorID id)
	{
		m_targetID = id;
		if (m_targetID == INVALID_ACTOR_ID)
		{
			m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
			m_distanceToTarget = 0.0f;
			return;
		}
		// Compute direction immediately so other components never read zero on frame one.
		if (!m_transform && m_owner) m_transform = m_owner->GetComponent<TransformComponent>();
		if (!m_actorManager && m_owner) m_actorManager = m_owner->GetActorManager();
		RefreshTargetDirectionAndDistance();
	}

	ActorID FactionComponent::FindBestTarget() const
	{
		if (m_actorManager == nullptr || m_transform == nullptr || m_owner == nullptr)
		{
			return INVALID_ACTOR_ID;
		}

		ActorID closestTargetID = INVALID_ACTOR_ID;
		float minDistanceSq = FLT_MAX;
		// Scan only actors with a FactionComponent instead of walking every prop in the scene.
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

	void FactionComponent::Update(float deltaTime)
	{
		// Fast early-out for passive targetable props/barrels that do not track enemies.
		if (!m_isLockedOn && !m_autoAcquire && m_targetID == INVALID_ACTOR_ID)
		{
			m_dirToTarget = DirectX::SimpleMath::Vector3::Zero;
			m_distanceToTarget = 0.0f;
			return;
		}

		if (!m_transform && m_owner) m_transform = m_owner->GetComponent<TransformComponent>();
		if (!m_actorManager && m_owner) m_actorManager = m_owner->GetActorManager();
		if (!m_transform || !m_actorManager) return;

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
							// Switch only when the new threat is noticeably closer to prevent target flipping.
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

	bool FactionComponent::IsTargetable() const noexcept
	{
		// Only allow targeting when the master switch is ON and zero padlocks are active
		return m_isTargetable && m_targetLocks.empty();
	}

	void FactionComponent::AddTargetLock(const void* lockOwner)
	{
		if (!lockOwner) return;
		if (std::find(m_targetLocks.begin(), m_targetLocks.end(), lockOwner) == m_targetLocks.end())
		{
			m_targetLocks.push_back(lockOwner);
		}
	}

	void FactionComponent::RemoveTargetLock(const void* lockOwner)
	{
		if (!lockOwner) return;
		// Remove only this caller's padlock so other systems' locks stay intact
		m_targetLocks.erase(
			std::remove(m_targetLocks.begin(), m_targetLocks.end(), lockOwner),
			m_targetLocks.end()
		);
	}

	bool FactionComponent::IsHostileTo(const FactionComponent* other) const noexcept
	{
		// Bitwise AND checks if any target bit in our hostile mask matches their team bits
		return other != nullptr && other->IsTargetable() && (m_hostileMask & other->GetFactionMask()) != 0u;
	}

	nlohmann::json FactionComponent::Serialize()
	{
		nlohmann::json data = IComponent::Serialize();
		data["FactionMask"] = m_factionMask;
		data["HostileMask"] = m_hostileMask;
		data["IsTargetable"] = m_isTargetable;
		data["LockOnOffset"] = { m_lockOnOffset.x, m_lockOnOffset.y, m_lockOnOffset.z };
		data["MaxTrackingRange"] = m_maxTrackingRange;
		data["AutoAcquire"] = m_autoAcquire;
		data["RetargetInterval"] = m_retargetInterval;
		data["SwitchHysteresis"] = m_switchHysteresis;
		return data;
	}

	void FactionComponent::Deserialize(const nlohmann::json& data)
	{
		IComponent::Deserialize(data);
		if (data.contains("FactionMask") && data["FactionMask"].is_number())
		{
			m_factionMask = data["FactionMask"].get<uint32_t>();
		}
		if (data.contains("HostileMask") && data["HostileMask"].is_number())
		{
			m_hostileMask = data["HostileMask"].get<uint32_t>();
		}
		if (data.contains("IsTargetable") && data["IsTargetable"].is_boolean())
		{
			m_isTargetable = data["IsTargetable"].get<bool>();
		}
		if (data.contains("LockOnOffset") && data["LockOnOffset"].is_array() && data["LockOnOffset"].size() >= 3)
		{
			m_lockOnOffset.x = data["LockOnOffset"][0].get<float>();
			m_lockOnOffset.y = data["LockOnOffset"][1].get<float>();
			m_lockOnOffset.z = data["LockOnOffset"][2].get<float>();
		}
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
	void FactionComponent::OnInspectorGUI(GameContext& /*gameContext*/)
	{
		if (ImGui::CollapsingHeader("FactionComponent", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Master Targetable (Saved)", &m_isTargetable);
			ImGui::Text("Effective Targetable: %s (Active Padlocks: %zu)", IsTargetable() ? "YES" : "NO", m_targetLocks.size());
			ImGui::DragFloat3("Lock-On Offset", &m_lockOnOffset.x, 0.25f);
			ImGui::Separator();

			for (size_t i = 0; i < kMaxDisplayedChannels; ++i)
			{
				const uint32_t bit = (1u << i);
				bool isMember = (m_factionMask & bit) != 0u;
				bool isHostile = (m_hostileMask & bit) != 0u;

				ImGui::PushID(static_cast<int>(i));
				if (ImGui::Checkbox("Team", &isMember))
				{
					if (isMember) m_factionMask |= bit;
					else m_factionMask &= ~bit;
				}
				ImGui::SameLine();
				if (ImGui::Checkbox("Target", &isHostile))
				{
					if (isHostile) m_hostileMask |= bit;
					else m_hostileMask &= ~bit;
				}
				ImGui::SameLine();
				ImGui::TextUnformatted(GetChannelName(i).c_str());
				ImGui::PopID();
			}

			if (ImGui::TreeNode("Edit Project Channel Labels"))
			{
				for (size_t i = 0; i < kMaxDisplayedChannels; ++i)
				{
					char buf[64] = {};
					strncpy_s(buf, s_channelNames[i].c_str(), sizeof(buf) - 1);
					char label[32];
					snprintf(label, sizeof(label), "Bit %zu Label", i);
					if (ImGui::InputText(label, buf, sizeof(buf)))
					{
						s_channelNames[i] = buf;
					}
				}
				ImGui::TreePop();
			}

			ImGui::Separator();
			ImGui::TextUnformatted("Target Sensor");
			ImGui::DragFloat("Max Tracking Range", &m_maxTrackingRange, 1.0f, 1.0f, 5000.0f);
			ImGui::Checkbox("Auto Acquire Hostile", &m_autoAcquire);
			ImGui::DragFloat("Retarget Interval (s)", &m_retargetInterval, 0.05f, 0.0f, 5.0f);
			ImGui::SliderFloat("Switch Hysteresis", &m_switchHysteresis, 0.1f, 1.0f);
			ImGui::Text("Is Locked On: %s | Target ID: %u | Dist: %.2f", m_isLockedOn ? "True" : "False", m_targetID, m_distanceToTarget);
		}
	}
#else
	void FactionComponent::OnInspectorGUI(GameContext&) {}
#endif
} // namespace HEIN
