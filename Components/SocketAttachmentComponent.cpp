#include "pch.h"
#include "SocketAttachmentComponent.h"
#include "Components/SocketComponent.h"
#include "Components/TransformComponent.h"
#include "DebugingTools/DebugUIManager.h"
#include "Entities/ActorManager.h"


namespace HEIN
{
HEIN::SocketAttachmentComponent::SocketAttachmentComponent(Actor* owner, ActorManager* manager)
	: IComponent(owner)
	, m_actorManager(manager)
	, m_socketOwnerActorID(HEIN::INVALID_ACTOR_ID)
	, m_socketOwnerTag(L"")
	, m_socketName(L"")
{
}

void HEIN::SocketAttachmentComponent::Initialize(HEIN::ActorID targetActorID, const std::wstring& socketName)
{
	m_socketOwnerActorID = targetActorID;
	m_socketName = socketName;
	if (m_owner && targetActorID != HEIN::INVALID_ACTOR_ID)
	{
		m_owner->SetOwnerID(targetActorID);
	}
	if (m_actorManager)
	{
		Actor* target = m_actorManager->GetActor(targetActorID);
		if (target) m_socketOwnerTag = target->GetTag();
	}
}

void HEIN::SocketAttachmentComponent::RemapActorReferences(const ActorRemapTable& remap)
{
	// Re-point socket owner ID and tag to the cloned actor when duplicated together
	if (!m_socketOwnerTag.empty())
	{
		m_socketOwnerTag = remap.RemapTag(m_socketOwnerTag);
	}
	if (remap.HasID(m_socketOwnerActorID))
	{
		m_socketOwnerActorID = remap.RemapID(m_socketOwnerActorID);
	}
	else if (m_actorManager != nullptr && !m_socketOwnerTag.empty())
	{
		Actor* target = m_actorManager->GetActorByName(m_socketOwnerTag);
		if (target)
		{
			m_socketOwnerActorID = target->GetID();
		}
	}
	else if (m_owner && m_owner->GetParentID() != HEIN::INVALID_ACTOR_ID)
	{
		m_socketOwnerActorID = m_owner->GetParentID();
		if (m_actorManager)
		{
			if (Actor* parent = m_actorManager->GetActor(m_socketOwnerActorID))
			{
				m_socketOwnerTag = parent->GetTag();
			}
		}
	}
	if (m_owner && m_socketOwnerActorID != HEIN::INVALID_ACTOR_ID)
	{
		m_owner->SetOwnerID(m_socketOwnerActorID);
	}
}

void HEIN::SocketAttachmentComponent::LateUpdate(float /*deltaTime*/)
{
	if (m_actorManager == nullptr) return;

	if (m_socketOwnerActorID == HEIN::INVALID_ACTOR_ID && m_socketOwnerTag != L"")
	{
		Actor* target = m_actorManager->GetActorByName(m_socketOwnerTag);
		if (target)
		{
			m_socketOwnerActorID = target->GetID();
			if (m_owner) m_owner->SetOwnerID(m_socketOwnerActorID);
		}
	}

	// Fallback to parent actor if no socket owner is set or found by tag
	if (m_socketOwnerActorID == HEIN::INVALID_ACTOR_ID && m_owner && m_owner->GetParentID() != HEIN::INVALID_ACTOR_ID)
	{
		Actor* parent = m_actorManager->GetActor(m_owner->GetParentID());
		if (parent)
		{
			m_socketOwnerActorID = parent->GetID();
			m_socketOwnerTag = parent->GetTag();
			m_owner->SetOwnerID(m_socketOwnerActorID);
		}
	}

	if (m_socketOwnerActorID == HEIN::INVALID_ACTOR_ID) return;

	HEIN::Actor* targetActor = m_actorManager->GetActor(m_socketOwnerActorID);
	if (targetActor == nullptr)
	{
		// Target actor was destroyed or missing; fallback to parent actor
		m_socketOwnerActorID = HEIN::INVALID_ACTOR_ID;
		if (m_owner && m_owner->GetParentID() != HEIN::INVALID_ACTOR_ID)
		{
			targetActor = m_actorManager->GetActor(m_owner->GetParentID());
			if (targetActor)
			{
				m_socketOwnerActorID = targetActor->GetID();
				m_socketOwnerTag = targetActor->GetTag();
				m_owner->SetOwnerID(m_socketOwnerActorID);
			}
		}
		if (targetActor == nullptr) return;
	}

	if (m_owner && m_owner->GetOwnerID() != m_socketOwnerActorID)
	{
		m_owner->SetOwnerID(m_socketOwnerActorID);
	}

	HEIN::SocketComponent* targetSocket = targetActor->GetComponent<HEIN::SocketComponent>();

	DirectX::SimpleMath::Matrix socketWorld = DirectX::SimpleMath::Matrix::Identity;
	bool foundSocket = false;

	if (targetSocket != nullptr)
	{
		if (!m_socketName.empty() && targetSocket->HasSocket(m_socketName))
		{
			socketWorld = targetSocket->GetSocketWorldMatrix(m_socketName);
			foundSocket = true;
		}
	}

	if (!foundSocket)
	{
		if (auto* targetTrans = targetActor->GetComponent<HEIN::TransformComponent>())
		{
			socketWorld = targetTrans->GetWorldMatrix();
			foundSocket = true;
		}
	}

	if (foundSocket)
	{
		HEIN::TransformComponent* myTransform = m_owner->GetComponent<HEIN::TransformComponent>();
		if (myTransform != nullptr)
		{
			myTransform->SetParentMatrix(socketWorld);
		}
	}
}

nlohmann::json HEIN::SocketAttachmentComponent::Serialize()
{
    nlohmann::json data = IComponent::Serialize();
    data["OwnerTag"] = StringUtils::ToString(m_socketOwnerTag);
    data["SocketName"] = StringUtils::ToString(m_socketName);
    return data;
}

void HEIN::SocketAttachmentComponent::Deserialize(const nlohmann::json& data)
{
    IComponent::Deserialize(data);
    if (data.contains("OwnerTag"))
    {
        m_socketOwnerTag = StringUtils::ToWString(data["OwnerTag"].get<std::string>());
    }
    if (data.contains("SocketName"))
    {
        m_socketName = StringUtils::ToWString(data["SocketName"].get<std::string>());
    }
}

#if HEIN_WITH_EDITOR
void HEIN::SocketAttachmentComponent::OnInspectorGUI(GameContext& /*gameContext*/)
{
	if (ImGui::CollapsingHeader("SocketAttachmentComponent", ImGuiTreeNodeFlags_DefaultOpen))
	{
		std::string narrowTag = StringUtils::ToString(m_socketOwnerTag);
		char bufferTag[256];
		strcpy_s(bufferTag, sizeof(bufferTag), narrowTag.c_str());
		if (ImGui::InputText("Owner Tag", bufferTag, sizeof(bufferTag)))
		{
			m_socketOwnerTag = StringUtils::ToWString(bufferTag);
			m_socketOwnerActorID = HEIN::INVALID_ACTOR_ID;
		}

		std::string narrowName = StringUtils::ToString(m_socketName);
		char bufferName[256];
		strcpy_s(bufferName, sizeof(bufferName), narrowName.c_str());
		if (ImGui::InputText("Socket Name", bufferName, sizeof(bufferName)))
		{
			m_socketName = StringUtils::ToWString(bufferName);
		}
	}
}
#else
void HEIN::SocketAttachmentComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif


} // namespace HEIN
