#include "pch.h"
#include "FactionComponent.h"
#include <algorithm>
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

	FactionComponent::FactionComponent(Actor* owner)
		: IComponent(owner)
	{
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
		}
	}
#else
	void FactionComponent::OnInspectorGUI(GameContext&) {}
#endif
} // namespace HEIN
