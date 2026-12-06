#include "pch.h"
#include "RigidBodyComponent.h"
#include "Components/TransformComponent.h"
#include "DebugingTools/DebugUIManager.h"
#include "Entities/Actor.h"


namespace HEIN
{
HEIN::RigidBodyComponent::RigidBodyComponent(Actor* owner)
	: IComponent(owner)
	, m_transform(nullptr)
	, m_velocity(DirectX::SimpleMath::Vector3::Zero)
	, m_acceleration(DirectX::SimpleMath::Vector3::Zero)
	, m_mass(1.0f)
	, m_useGravity(true)
	, m_isKinematic(false)
{
}

void HEIN::RigidBodyComponent::Initialize(float mass, bool useGravity, bool isKinematic)
{
	m_mass = mass;
	m_useGravity = useGravity;
	m_isKinematic = isKinematic;
}

void HEIN::RigidBodyComponent::Start()
{
	m_transform = GetOwner()->GetComponent<HEIN::TransformComponent>();
}

void HEIN::RigidBodyComponent::Update(float /*deltaTime*/)
{
	
}

void HEIN::RigidBodyComponent::AddForce(const DirectX::SimpleMath::Vector3& force)
{
	if (m_mass > 0.0f)
	{
		m_acceleration += (force / m_mass);
	}
}

void HEIN::RigidBodyComponent::SetVelocity(const DirectX::SimpleMath::Vector3& velocity)
{
	m_velocity = velocity;
}

void HEIN::RigidBodyComponent::SetHorizontalVelocity(const DirectX::SimpleMath::Vector3& velocity)
{
	m_velocity.x = velocity.x;
	m_velocity.z = velocity.z;
}

DirectX::SimpleMath::Vector3 HEIN::RigidBodyComponent::GetVelocity() const
{
	return m_velocity;
}

nlohmann::json HEIN::RigidBodyComponent::Serialize()
{
    nlohmann::json data = IComponent::Serialize();
    data["Mass"] = m_mass;
    data["UseGravity"] = m_useGravity;
    data["IsKinematic"] = m_isKinematic;
	data["NeedsInitialSnap"] = m_needsInitialSnap;
	data["AllowDistanceCulling"] = m_allowDistanceCulling;
	data["GroundSnapOffset"] = m_groundSnapOffset;
	data["GroundHoverOffset"] = m_groundHoverOffset;
	data["GravityScale"] = m_gravityScale;
	data["MaxStepDownHeight"] = m_maxStepDownHeight;
	data["MinWalkableSlopeNormalY"] = m_minWalkableSlopeNormalY;
    return data;
}

void HEIN::RigidBodyComponent::Deserialize(const nlohmann::json& data)
{
    IComponent::Deserialize(data);
    if (data.contains("Mass")) m_mass = data["Mass"];
    if (data.contains("UseGravity")) m_useGravity = data["UseGravity"];
    if (data.contains("IsKinematic")) m_isKinematic = data["IsKinematic"];
	if (data.contains("NeedsInitialSnap")) m_needsInitialSnap = data["NeedsInitialSnap"];
	if (data.contains("AllowDistanceCulling")) m_allowDistanceCulling = data["AllowDistanceCulling"];
	if (data.contains("GroundSnapOffset")) m_groundSnapOffset = data["GroundSnapOffset"];
	if (data.contains("GroundHoverOffset")) m_groundHoverOffset = data["GroundHoverOffset"];
	if (data.contains("GravityScale")) SetGravityScale(data["GravityScale"].get<float>());
	if (data.contains("MaxStepDownHeight")) SetMaxStepDownHeight(data["MaxStepDownHeight"].get<float>());
	if (data.contains("MinWalkableSlopeNormalY")) SetMinWalkableSlopeNormalY(data["MinWalkableSlopeNormalY"].get<float>());
}

#if HEIN_WITH_EDITOR
void HEIN::RigidBodyComponent::OnInspectorGUI(GameContext& /*gameContext*/)
{
	if (ImGui::CollapsingHeader("RigidBodyComponent", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::DragFloat("Mass", &m_mass, 0.1f, 0.0f, 1000.0f);
		ImGui::Checkbox("Use Gravity", &m_useGravity);
		ImGui::Checkbox("Is Kinematic", &m_isKinematic);
		ImGui::Checkbox("Allow Distance Culling", &m_allowDistanceCulling);
		ImGui::DragFloat("Ground Snap Offset", &m_groundSnapOffset, 0.05f, 0.0f, 20.0f);
		ImGui::DragFloat("Ground Hover Offset", &m_groundHoverOffset, 0.05f, 0.0f, 20.0f);
		if (ImGui::DragFloat("Gravity Scale", &m_gravityScale, 0.05f, 0.0f, 5.0f)) SetGravityScale(m_gravityScale);
		if (ImGui::DragFloat("Max Step-Down Height", &m_maxStepDownHeight, 0.05f, 0.0f, 10.0f)) SetMaxStepDownHeight(m_maxStepDownHeight);
		if (ImGui::DragFloat("Min Walkable Slope Normal Y", &m_minWalkableSlopeNormalY, 0.01f, 0.1f, 1.0f)) SetMinWalkableSlopeNormalY(m_minWalkableSlopeNormalY);
		ImGui::Text("Terrain Tools");
		ImGui::Checkbox("Snap To Ground on Play/Load", &m_needsInitialSnap);

		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("If checked, this actor will instantly snap to the Terrain Height on the first frame of gameplay.");
		}
	}
}
#else
void HEIN::RigidBodyComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif


} // namespace HEIN
