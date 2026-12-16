#include "pch.h"
#include "ColliderComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/TransformComponent.h"
#include "DebugingTools/DebugCollisionRenderer.h"
#include "DebugingTools/DebugUIManager.h"
#include "Entities/Actor.h"
#include "Framework/GameContext.h"


namespace HEIN
{
HEIN::ColliderComponent::ColliderComponent(
	Actor* owner,
	ColliderShape shape
)
	: IComponent(owner)
	, m_shape(shape)
	, m_offset(DirectX::SimpleMath::Vector3::Zero)
	, m_rotationOffset(DirectX::SimpleMath::Quaternion::Identity)
	, m_isTrigger(false)
{
}

void HEIN::ColliderComponent::Start()
{
	if (GetOwner() != nullptr)
	{
		m_transform = GetOwner()->GetComponent<TransformComponent>();
		// If attached to an actor with a static model, default to Environment layer
		if (m_layer == CollisionLayer::Layer_Default)
		{
			if (GetOwner()->GetComponent<StaticModelComponent>() != nullptr)
			{
				m_layer = CollisionLayer::Layer_Environment;
			}
		}
	}
}


DirectX::SimpleMath::Matrix HEIN::ColliderComponent::CalculateWorldMatrix()
{
	if (m_transform == nullptr && GetOwner() != nullptr)
	{
		m_transform = GetOwner()->GetComponent<TransformComponent>();
	}

	DirectX::SimpleMath::Vector3 effectiveOffset = m_offset;
	if (m_runtimeModifier.hasOverride)
	{
		effectiveOffset += m_runtimeModifier.offsetDelta;
	}

	DirectX::SimpleMath::Matrix localOffset =
		DirectX::SimpleMath::Matrix::CreateFromQuaternion(m_rotationOffset) * 
		DirectX::SimpleMath::Matrix::CreateTranslation(effectiveOffset);

	if (m_useManualMatrix)
	{
		return localOffset * m_manualMatrix;
	}

	DirectX::SimpleMath::Matrix finalMatrix = localOffset;

	if (m_transform != nullptr)
	{
		finalMatrix = finalMatrix * m_transform->GetWorldMatrix();
	}

	return finalMatrix;
}

void HEIN::ColliderComponent::CollectCollisionShapes(
	bool isStaticActorBase,
	float deltaTime,
	std::vector<CollisionShapeView>& outShapes
)
{
	const bool effectiveEnabled = m_isEnabled && (!m_runtimeModifier.hasOverride || m_runtimeModifier.enabled);
	if (!effectiveEnabled) return;

	TickContactSoundTimer(deltaTime);
	SyncColliderState();

	CollisionShapeView view;
	view.owner = GetOwner();
	view.sourceComponent = this;
	view.contactAudio = &m_contactAudio;
	view.colliderTag = &m_colliderTag;
	view.shape = m_shape;
	view.layer = m_layer;
	view.mask = m_mask;
	view.isTrigger = m_isTrigger;
	view.isStaticNonTrigger = !m_isTrigger && isStaticActorBase;
	view.collidingFlag = &m_isCollidingThisFrame;
	view.hasFiniteBounds = TryGetWorldBounds(view.worldBounds);
	if (view.hasFiniteBounds)
	{
		view.minX = view.worldBounds.Center.x - view.worldBounds.Extents.x;
		view.maxX = view.worldBounds.Center.x + view.worldBounds.Extents.x;
	}
	PopulateShapeView(view);
	outShapes.push_back(view);
}

void HEIN::ColliderComponent::CollectColliderTags(std::vector<std::string>& outTags) const
{
	if (!m_colliderTag.empty())
	{
		outTags.push_back(StringUtils::ToString(m_colliderTag));
	}
}

bool HEIN::ColliderComponent::ApplyRuntimeModifierByTag(const std::wstring& tag, const ColliderRuntimeModifier& mod)
{
	if (tag.empty() || m_colliderTag != tag) return false;
	m_runtimeModifier = mod;
	m_runtimeModifier.hasOverride = true;
	return true;
}

#if HEIN_WITH_EDITOR
void HEIN::ColliderComponent::OnInspectorGUI(GameContext& /*gameContext*/)
{
    ImGui::PushID((void*)this);

    bool isActive = (HEIN::g_ActiveGizmoTarget == this);
    if (ImGui::RadioButton("Edit Collider with Gizmo", isActive))
    {
        HEIN::g_ActiveGizmoTarget = this;
    }

    std::string headerName = "Collider Component";
    if (m_shape == ColliderShape::Sphere) headerName = "Sphere Collider";
    else if (m_shape == ColliderShape::AABB) headerName = "AABB Collider";
    else if (m_shape == ColliderShape::OBB) headerName = "OBB Collider";
    else if (m_shape == ColliderShape::Capsule) headerName = "Capsule Collider";
    else if (m_shape == ColliderShape::Mesh) headerName = "Mesh Collider";

    if (ImGui::CollapsingHeader(headerName.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        // Collider Tag
        char tagBuffer[256];
        std::string tagStr = StringUtils::ToString(m_colliderTag);
        strncpy_s(tagBuffer, tagStr.c_str(), sizeof(tagBuffer));
        if (ImGui::InputText("Collider Tag", tagBuffer, sizeof(tagBuffer)))
        {
            m_colliderTag = StringUtils::ToWString(tagBuffer);
        }

        // Collision Layer Dropdown
        const char* layerNames[] = {
            "Default (1)",
            "Environment (2)",
            "Player (4)",
            "Enemy (8)",
            "PlayerWeapon (16)",
            "EnemyWeapon (32)",
            "Ground (64)",
            "Wall (128)"
        };
        uint32_t layerValues[] = {
            CollisionLayer::Layer_Default,
            CollisionLayer::Layer_Environment,
            CollisionLayer::Layer_Player,
            CollisionLayer::Layer_Enemy,
            CollisionLayer::Layer_PlayerWeapon,
            CollisionLayer::Layer_EnemyWeapon,
            CollisionLayer::Layer_Ground,
            CollisionLayer::Layer_Wall
        };
        int currentLayerIdx = 0;
        for (int i = 0; i < 8; ++i)
        {
            if (m_layer == layerValues[i])
            {
                currentLayerIdx = i;
                break;
            }
        }
        if (ImGui::Combo("Collision Layer", &currentLayerIdx, layerNames, 8))
        {
            m_layer = layerValues[currentLayerIdx];
        }

        // Quick Collision Mask Presets / Bit Toggles
        if (ImGui::TreeNode("Collision Mask Settings"))
        {
            auto DrawMaskBit = [&](const char* name, uint32_t bit)
            {
                bool enabled = (m_mask & bit) != 0;
                if (ImGui::Checkbox(name, &enabled))
                {
                    if (enabled) m_mask |= bit;
                    else m_mask &= ~bit;
                }
            };
            DrawMaskBit("Collide with Default", CollisionLayer::Layer_Default);
            DrawMaskBit("Collide with Environment", CollisionLayer::Layer_Environment);
            DrawMaskBit("Collide with Player", CollisionLayer::Layer_Player);
            DrawMaskBit("Collide with Enemy", CollisionLayer::Layer_Enemy);
            DrawMaskBit("Collide with PlayerWeapon", CollisionLayer::Layer_PlayerWeapon);
            DrawMaskBit("Collide with EnemyWeapon", CollisionLayer::Layer_EnemyWeapon);
            DrawMaskBit("Collide with Ground", CollisionLayer::Layer_Ground);
            DrawMaskBit("Collide with Wall", CollisionLayer::Layer_Wall);

            if (ImGui::Button("Collide With All")) m_mask = CollisionLayer::Layer_All;
            ImGui::TreePop();
        }

        // Offset
        DirectX::SimpleMath::Vector3 offset = GetOffset();
        if (ImGui::DragFloat3("Offset", &offset.x, 0.05f))
        {
            SetOffset(offset);
        }

        // Rotation Offset
        DirectX::SimpleMath::Vector3 euler = GetRotationOffset();
        euler.x = DirectX::XMConvertToDegrees(euler.x);
        euler.y = DirectX::XMConvertToDegrees(euler.y);
        euler.z = DirectX::XMConvertToDegrees(euler.z);

        if (ImGui::DragFloat3("Rotation Offset", &euler.x, 0.5f))
        {
            float radX = DirectX::XMConvertToRadians(euler.x);
            float radY = DirectX::XMConvertToRadians(euler.y);
            float radZ = DirectX::XMConvertToRadians(euler.z);

            DirectX::SimpleMath::Vector3 newRotEuler(radX, radY, radZ);
            SetRotationOffset(newRotEuler);
        }
        // Trigger
        bool isEnabled = IsEnabled();
        if (ImGui::Checkbox("Enabled", &isEnabled))
        {
            SetEnabled(isEnabled);
        }
        bool isTrigger = IsTrigger();
        if (ImGui::Checkbox("Is Trigger", &isTrigger))
        {
            SetTrigger(isTrigger);
        }

        if (ImGui::TreeNode("Contact Audio Settings"))
        {
            char cueBuffer[256];
            strncpy_s(cueBuffer, m_contactAudio.cue.c_str(), sizeof(cueBuffer));
            if (ImGui::InputText("Contact Sound Cue", cueBuffer, sizeof(cueBuffer)))
            {
                m_contactAudio.cue = cueBuffer;
            }
            ImGui::DragFloat("Contact Cooldown (s)", &m_contactAudio.cooldown, 0.01f, 0.0f, 5.0f);
            ImGui::Checkbox("Require Owner Movement", &m_contactAudio.requireOwnerMovement);

            auto DrawContactMaskBit = [&](const char* name, uint32_t bit)
            {
                bool enabled = (m_contactAudio.layerMask & bit) != 0;
                if (ImGui::Checkbox(name, &enabled))
                {
                    if (enabled) m_contactAudio.layerMask |= bit;
                    else m_contactAudio.layerMask &= ~bit;
                }
            };
            DrawContactMaskBit("Sound on Default", CollisionLayer::Layer_Default);
            DrawContactMaskBit("Sound on Environment", CollisionLayer::Layer_Environment);
            DrawContactMaskBit("Sound on Ground", CollisionLayer::Layer_Ground);
            DrawContactMaskBit("Sound on Wall", CollisionLayer::Layer_Wall);
            DrawContactMaskBit("Sound on Player", CollisionLayer::Layer_Player);
            DrawContactMaskBit("Sound on Enemy", CollisionLayer::Layer_Enemy);
            ImGui::TreePop();
        }
    }

    ImGui::PopID();
}
#else
void HEIN::ColliderComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

#if HEIN_WITH_EDITOR
void HEIN::ColliderComponent::DrawGizmo(
    const DirectX::SimpleMath::Matrix& view, 
    const DirectX::SimpleMath::Matrix& proj,
    int operation,
    int mode
)
{
    ImGuizmo::SetOrthographic(false);
    // Drawlist is configured by DebugUIManager for the active Scene View / Game View window
    float vpX = 0.0f, vpY = 0.0f, vpW = 1280.0f, vpH = 720.0f;
    HEIN::DebugUIManager::GetActiveViewportRect(vpX, vpY, vpW, vpH);
    ImGuizmo::SetRect(vpX, vpY, vpW, vpH);
    ImGuizmo::SetGizmoSizeClipSpace(0.2f);

    DirectX::SimpleMath::Matrix worldMat = GetCalculateWorldMatrix();

    bool isPerspective = (std::abs(proj.m[3][3]) < 1e-4f);
    if (isPerspective)
    {
        DirectX::SimpleMath::Vector3 worldPos = worldMat.Translation();
        DirectX::SimpleMath::Vector4 clipPos = DirectX::SimpleMath::Vector4::Transform(
            DirectX::SimpleMath::Vector4(worldPos.x, worldPos.y, worldPos.z, 1.0f),
            view * proj
        );
        if (clipPos.w <= 0.1f && !ImGuizmo::IsUsing())
        {
            return;
        }
    }

    // Use the operation/mode passed in from the UI manager
    ImGuizmo::Manipulate(
        (float*)&view.m[0][0], 
        (float*)&proj.m[0][0], 
        (ImGuizmo::OPERATION)operation, 
        (ImGuizmo::MODE)mode, 
        (float*)&worldMat.m[0][0]
    );

    if (ImGuizmo::IsUsing())
    {
        DirectX::SimpleMath::Matrix parentMat = DirectX::SimpleMath::Matrix::Identity;
        if (m_useManualMatrix)
        {
            parentMat = m_manualMatrix;
        }
        else if (m_transform != nullptr)
        {
            parentMat = m_transform->GetWorldMatrix();
        }

        DirectX::SimpleMath::Matrix localOffset = worldMat * parentMat.Invert();
        
        DirectX::SimpleMath::Vector3 scale, localPos;
        DirectX::SimpleMath::Quaternion localRot;
        if (localOffset.Decompose(scale, localRot, localPos))
        {
            localRot.Normalize();
            SetOffset(localPos);

            // Extract Euler angles for DirectX Y-X-Z order
            DirectX::SimpleMath::Vector3 euler;
            
            // Pitch (X-axis): domain-clamped to prevent asin domain violation
            float sinp = std::clamp(2.0f * (localRot.w * localRot.x + localRot.y * localRot.z), -1.0f, 1.0f);
            euler.x = std::asin(sinp);

            // Yaw (Y-axis): azimuthal angle
            float siny = 2.0f * (localRot.w * localRot.y - localRot.z * localRot.x);
            float cosy = 1.0f - 2.0f * (localRot.x * localRot.x + localRot.y * localRot.y);
            euler.y = std::atan2(siny, cosy);

            // Roll (Z-axis): bank angle
            float sinr = 2.0f * (localRot.w * localRot.z - localRot.x * localRot.y);
            float cosr = 1.0f - 2.0f * (localRot.x * localRot.x + localRot.z * localRot.z);
            euler.z = std::atan2(sinr, cosr);

            SetRotationOffset(euler);
        }
    }
}
#else
void HEIN::ColliderComponent::DrawGizmo(const DirectX::SimpleMath::Matrix&, const DirectX::SimpleMath::Matrix&, int, int) {}
#endif

nlohmann::json HEIN::ColliderComponent::Serialize()
{
    nlohmann::json data = IComponent::Serialize();
    data["ColliderTag"] = StringUtils::ToString(m_colliderTag);
    
    data["OffsetX"] = m_offset.x;
    data["OffsetY"] = m_offset.y;
    data["OffsetZ"] = m_offset.z;

    data["RotX"] = m_rotationOffset.x;
    data["RotY"] = m_rotationOffset.y;
    data["RotZ"] = m_rotationOffset.z;
    data["RotW"] = m_rotationOffset.w;

    data["IsTrigger"] = m_isTrigger;
    data["Enabled"] = m_isEnabled;
    data["Layer"] = m_layer;
    data["Mask"] = m_mask;
    if (!m_contactAudio.cue.empty())
    {
        data["ContactSoundCue"] = m_contactAudio.cue;
        data["ContactSoundLayerMask"] = m_contactAudio.layerMask;
        data["ContactSoundCooldown"] = m_contactAudio.cooldown;
        data["RequireMovementForContactSound"] = m_contactAudio.requireOwnerMovement;
    }
    return data;
}

void HEIN::ColliderComponent::Deserialize(const nlohmann::json& data)
{
    IComponent::Deserialize(data);
    if (data.contains("ColliderTag"))
    {
        m_colliderTag = StringUtils::ToWString(data["ColliderTag"].get<std::string>());
    }
    
    if (data.contains("OffsetX")) m_offset.x = data["OffsetX"];
    if (data.contains("OffsetY")) m_offset.y = data["OffsetY"];
    if (data.contains("OffsetZ")) m_offset.z = data["OffsetZ"];

    if (data.contains("RotX")) m_rotationOffset.x = data["RotX"];
    if (data.contains("RotY")) m_rotationOffset.y = data["RotY"];
    if (data.contains("RotZ")) m_rotationOffset.z = data["RotZ"];
    if (data.contains("RotW")) m_rotationOffset.w = data["RotW"];

    if (data.contains("IsTrigger")) m_isTrigger = data["IsTrigger"];
    if (data.contains("Enabled")) m_isEnabled = data["Enabled"];
    if (data.contains("Layer")) m_layer = data["Layer"];
    if (data.contains("Mask")) m_mask = data["Mask"];
    if (data.contains("ContactSoundCue") && data["ContactSoundCue"].is_string())
    {
        m_contactAudio.cue = data["ContactSoundCue"].get<std::string>();
    }
    if (data.contains("ContactSoundLayerMask") && data["ContactSoundLayerMask"].is_number_unsigned())
    {
        m_contactAudio.layerMask = data["ContactSoundLayerMask"].get<uint32_t>();
    }
    if (data.contains("ContactSoundCooldown") && data["ContactSoundCooldown"].is_number())
    {
        m_contactAudio.cooldown = data["ContactSoundCooldown"].get<float>();
    }
    if (data.contains("RequireMovementForContactSound") && data["RequireMovementForContactSound"].is_boolean())
    {
        m_contactAudio.requireOwnerMovement = data["RequireMovementForContactSound"].get<bool>();
    }
}

static HEIN::ColliderComponent::DebugStateResolver s_colliderDebugStateResolver;

void HEIN::ColliderComponent::SetDebugStateResolver(DebugStateResolver resolver)
{
    s_colliderDebugStateResolver = std::move(resolver);
}

bool HEIN::ColliderComponent::ResolveOwnerDebugVisualState(Actor* owner, ColliderDebugVisualState& outState)
{
    if (s_colliderDebugStateResolver && owner)
    {
        return s_colliderDebugStateResolver(owner, outState);
    }
    return false;
}

ColliderDebugVisualState HEIN::ColliderComponent::EvaluateDebugVisualState() const
{
    if (!IsEffectivelyEnabled())
    {
        return ColliderDebugVisualState::Disabled;
    }
    ColliderDebugVisualState overrideState = ColliderDebugVisualState::Active;
    if (ResolveOwnerDebugVisualState(GetOwner(), overrideState))
    {
        return overrideState;
    }
    if (m_isCollidingThisFrame)
    {
        return ColliderDebugVisualState::Colliding;
    }
    if (m_isTrigger)
    {
        return ColliderDebugVisualState::Trigger;
    }
    return ColliderDebugVisualState::Active;
}

DirectX::SimpleMath::Color HEIN::ColliderComponent::ResolveDebugColor(const GameContext& gameContext) const
{
    const ColliderDebugVisualState state = EvaluateDebugVisualState();
    bool isSelected = false;
#if HEIN_WITH_EDITOR
    isSelected = (HEIN::g_ActiveGizmoTarget == this);
#endif
    if (gameContext.debugCollisionRenderer != nullptr)
    {
        return gameContext.debugCollisionRenderer->ResolveColliderColor(state, isSelected);
    }
    const ColliderDebugPalette fallbackPalette;
    return (state == ColliderDebugVisualState::Disabled) ? fallbackPalette.disabledColor : fallbackPalette.activeColor;
}

} // namespace HEIN
