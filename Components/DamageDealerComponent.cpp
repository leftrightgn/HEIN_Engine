#include "pch.h"
#include "DamageDealerComponent.h"
#include "Components/SocketAttachmentComponent.h"
#include "Entities/Actor.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif
#include "Message/Messenger.h"
#include <cstring>


namespace HEIN
{
HEIN::DamageDealerComponent::DamageDealerComponent(Actor* owner)
	: IComponent(owner)
	, m_damageAmount(0.0f)
	, m_damageType(DamageType::Physical)
	, m_isActive(true)
	, m_causesStun(false)
	, m_knockbackForce(20.0f)
	, m_registeredListenID(INVALID_ACTOR_ID)
{
}

HEIN::DamageDealerComponent::~DamageDealerComponent()
{
	if (Messenger* msg = Messenger::GetInstance())
	{
		msg->UnRegisterObserver(this);
	}
	m_registeredListenID = INVALID_ACTOR_ID;
}

// Match comma-separated slot filters (e.g. "RightHand,Body") against a weapon slot tag
static bool SlotFilterMatches(const std::string& filter, const std::string& slot)
{
	if (filter.empty() || filter == "Both" || slot.empty())
	{
		return true;
	}
	size_t start = 0;
	while (start < filter.size())
	{
		const size_t comma = filter.find(',', start);
		size_t end = (comma == std::string::npos) ? filter.size() : comma;
		while (start < end && filter[start] == ' ')
		{
			++start;
		}
		while (end > start && filter[end - 1] == ' ')
		{
			--end;
		}
		const size_t len = end - start;
		if (len == slot.size() && filter.compare(start, len, slot) == 0)
		{
			return true;
		}
		if (comma == std::string::npos)
		{
			break;
		}
		start = comma + 1;
	}
	return false;
}

void HEIN::DamageDealerComponent::RegisterToWielderMessages()
{
	if (!m_owner) return;

	// Resolve wielder ID dynamically: prefer socket owner, then parent ID, then external owner, then self
	ActorID listenID = INVALID_ACTOR_ID;
	if (auto* socketAttach = m_owner->GetComponent<SocketAttachmentComponent>())
	{
		listenID = socketAttach->GetSocketOwnerActorID();
	}
	if (listenID == INVALID_ACTOR_ID && m_owner->GetParentID() != INVALID_ACTOR_ID)
	{
		listenID = m_owner->GetParentID();
	}
	if (listenID == INVALID_ACTOR_ID && m_owner->GetOwnerID() != INVALID_ACTOR_ID && m_owner->GetOwnerID() != m_owner->GetID())
	{
		listenID = m_owner->GetOwnerID();
	}
	if (listenID == INVALID_ACTOR_ID)
	{
		listenID = m_owner->GetID();
	}

	if (listenID != INVALID_ACTOR_ID && listenID != m_registeredListenID)
	{
		Messenger* msg = Messenger::GetInstance();
		if (!msg)
		{
			return;
		}
		if (m_registeredListenID != INVALID_ACTOR_ID)
		{
			msg->UnRegisterObserver(this);
		}
		msg->Register(listenID, this);
		m_registeredListenID = listenID;
	}
}

void HEIN::DamageDealerComponent::Start()
{
	RegisterToWielderMessages();
}

void HEIN::DamageDealerComponent::Update(float /*deltaTime*/)
{
	RegisterToWielderMessages();
}

void HEIN::DamageDealerComponent::OnMessageAccepted(Message::MessageID messageID)
{
	if (messageID == Message::HITBOX_ACTIVATE)
	{
		const bool slotMatches = SlotFilterMatches(m_activeSlotFilter, m_weaponSlot);
		if (slotMatches)
		{
			if (!m_isActive)
			{
				m_hitActorsThisSwing.clear();
			}
			m_isActive = true;
		}
		else
		{
			m_isActive = false;
			m_hitActorsThisSwing.clear();
		}
	}
	else if (messageID == Message::HITBOX_DEACTIVATE)
	{
		m_isActive = false;
		m_hitActorsThisSwing.clear();
	}
	else if (messageID == Message::HITBOX_RESET)
	{
		m_hitActorsThisSwing.clear();
	}
}

void HEIN::DamageDealerComponent::Initialize(float damageAmount, DamageType damageType, bool causesStun, float knockbackForce)
{
	m_damageAmount = damageAmount;
	m_damageType = damageType;
	m_causesStun = causesStun;
	m_knockbackForce = knockbackForce;
	m_hitstopFrames = causesStun ? 8 : 5;
}

nlohmann::json HEIN::DamageDealerComponent::Serialize()
{
    nlohmann::json data = IComponent::Serialize();
    data["DamageAmount"] = m_damageAmount;
    data["DamageType"] = static_cast<int>(m_damageType);
    data["IsActive"] = m_isActive;
    data["CausesStun"] = m_causesStun;
    data["KnockbackForce"] = m_knockbackForce;
    data["HitstopFrames"] = m_hitstopFrames;
    if (!m_weaponSlot.empty())
    {
        data["WeaponSlot"] = m_weaponSlot;
    }
    if (!m_triggerColliderTag.empty())
    {
        data["TriggerColliderTag"] = m_triggerColliderTag;
    }
    return data;
}

void HEIN::DamageDealerComponent::Deserialize(const nlohmann::json& data)
{
    IComponent::Deserialize(data);
    if (data.contains("DamageAmount")) m_damageAmount = data["DamageAmount"];
    if (data.contains("DamageType")) m_damageType = static_cast<DamageType>(data["DamageType"]);
    if (data.contains("IsActive")) m_isActive = data["IsActive"];
    if (data.contains("CausesStun")) m_causesStun = data["CausesStun"];
    if (data.contains("KnockbackForce"))
        m_knockbackForce = data["KnockbackForce"];
    else
        m_knockbackForce = 20.0f;

    if (data.contains("HitstopFrames"))
        m_hitstopFrames = data["HitstopFrames"];
    else
        m_hitstopFrames = m_causesStun ? 8 : 5;

    if (data.contains("WeaponSlot") && data["WeaponSlot"].is_string())
        m_weaponSlot = data["WeaponSlot"].get<std::string>();
    else
        m_weaponSlot.clear();

    if (data.contains("TriggerColliderTag") && data["TriggerColliderTag"].is_string())
        m_triggerColliderTag = data["TriggerColliderTag"].get<std::string>();
    else
        m_triggerColliderTag.clear();
}

#if HEIN_WITH_EDITOR
void HEIN::DamageDealerComponent::OnInspectorGUI(GameContext& /*gameContext*/)
{
    if (ImGui::CollapsingHeader("DamageDealerComponent", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::DragFloat("Damage Amount", &m_damageAmount, 0.5f);
        ImGui::DragFloat("Knockback Force", &m_knockbackForce, 0.5f, 0.0f, 200.0f);
        ImGui::SliderInt("Hitstop Frames (60fps)", &m_hitstopFrames, 0, 20);
        ImGui::Checkbox("Is Active", &m_isActive);
        ImGui::Checkbox("Causes Stun", &m_causesStun);

        char slotBuf[64] = {};
        strncpy_s(slotBuf, sizeof(slotBuf), m_weaponSlot.c_str(), _TRUNCATE);
        if (ImGui::InputText("Weapon Slot", slotBuf, sizeof(slotBuf)))
        {
            m_weaponSlot = slotBuf;
        }

        char tagBuf[64] = {};
        strncpy_s(tagBuf, sizeof(tagBuf), m_triggerColliderTag.c_str(), _TRUNCATE);
        if (ImGui::InputText("Trigger Collider Tag (Optional)", tagBuf, sizeof(tagBuf)))
        {
            m_triggerColliderTag = tagBuf;
        }

        const char* damageTypeNames[] = { "Physical", "Magical", "Fire", "Poison", "Stun" };
        int currentType = static_cast<int>(m_damageType);
        if (currentType >= 0 && currentType < static_cast<int>(IM_ARRAYSIZE(damageTypeNames)))
        {
            if (ImGui::Combo("Damage Type", &currentType, damageTypeNames, IM_ARRAYSIZE(damageTypeNames)))
            {
                m_damageType = static_cast<DamageType>(currentType);
            }
        }
    }
}
#else
void HEIN::DamageDealerComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif


} // namespace HEIN
