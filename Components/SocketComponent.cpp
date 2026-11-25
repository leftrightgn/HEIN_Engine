#include "pch.h"
#include "SocketComponent.h"
#include "Components/SkinnedModelComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/TransformComponent.h"
#include "DebugingTools/DebugUIManager.h"
#include "Entities/Actor.h"


namespace HEIN
{
HEIN::SocketComponent::SocketComponent(Actor* owner)
    : IComponent(owner)
    , m_model(nullptr)
    , m_staticModel(nullptr)
    , m_transform(nullptr)
{
}

void HEIN::SocketComponent::Start()
{
    m_model = m_owner->GetComponent<SkinnedModelComponent>();
    if (!m_model)
    {
        m_staticModel = m_owner->GetComponent<StaticModelComponent>();
    }
    m_transform = m_owner->GetComponent<TransformComponent>();
}

void HEIN::SocketComponent::UpdateSocketOffset(
    const std::wstring& socketName,
    const DirectX::SimpleMath::Vector3& newPos,
    const DirectX::SimpleMath::Vector3& newRot
)
{
    if (HasSocket(socketName))
    {
        m_sockets[socketName].localPosition = newPos;
        m_sockets[socketName].localRotation = newRot;
    }
}

#if HEIN_WITH_EDITOR
void HEIN::SocketComponent::OnInspectorGUI(GameContext& /*gameContext*/)
{
    bool isActive = (HEIN::g_ActiveGizmoTarget == this);
    if (ImGui::RadioButton("Edit socket with Gizmo", isActive))
    {
        HEIN::g_ActiveGizmoTarget = this;
    }
    if (ImGui::CollapsingHeader("Socket Component", ImGuiTreeNodeFlags_DefaultOpen))
    {
        // Loop through all the sockets attached to this character
        for (auto& pair : m_sockets)
        {
            Socket& socket = pair.second;

            // Convert the wstring name to a normal string for ImGui
            std::string narrowName(socket.name.begin(), socket.name.end());
            ImGui::Text("Socket: %s", narrowName.c_str());

            // Scope identifier to prevent ImGui widget ID collision across multiple sockets
            ImGui::PushID(narrowName.c_str());

            // Edit the Local Position offset
            ImGui::DragFloat3("Position Offset", &socket.localPosition.x, 0.05f);

            // Edit the Local Rotation offset (Convert Radians to Degrees for the UI)
            DirectX::SimpleMath::Vector3 degreesRot;
            degreesRot.x = DirectX::XMConvertToDegrees(socket.localRotation.x);
            degreesRot.y = DirectX::XMConvertToDegrees(socket.localRotation.y);
            degreesRot.z = DirectX::XMConvertToDegrees(socket.localRotation.z);

            if (ImGui::DragFloat3("Rotation Offset", &degreesRot.x, 0.5f))
            {
                // Convert back to Radians when saving
                socket.localRotation.x = DirectX::XMConvertToRadians(degreesRot.x);
                socket.localRotation.y = DirectX::XMConvertToRadians(degreesRot.y);
                socket.localRotation.z = DirectX::XMConvertToRadians(degreesRot.z);
            }

            ImGui::PopID();
            ImGui::Separator();
        }
    }
}
#else
void HEIN::SocketComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

#if HEIN_WITH_EDITOR
void HEIN::SocketComponent::DrawGizmo(
    const DirectX::SimpleMath::Matrix& view,
    const DirectX::SimpleMath::Matrix& proj,
    int operation,
    int mode
)
{
    if (m_model == nullptr && m_staticModel == nullptr)
    {
        m_model = m_owner->GetComponent<SkinnedModelComponent>();
        if (!m_model) m_staticModel = m_owner->GetComponent<StaticModelComponent>();
    }
    if ((m_model == nullptr && m_staticModel == nullptr) || m_transform == nullptr) return;

    ImGuizmo::SetOrthographic(false);
    // Drawlist is configured by DebugUIManager for the active Scene View / Game View window
    float vpX = 0.0f, vpY = 0.0f, vpW = 1280.0f, vpH = 720.0f;
    HEIN::DebugUIManager::GetActiveViewportRect(vpX, vpY, vpW, vpH);
    ImGuizmo::SetRect(vpX, vpY, vpW, vpH);
    ImGuizmo::SetGizmoSizeClipSpace(0.2f);

    DirectX::SimpleMath::Matrix ownerWorld = m_transform->GetWorldMatrix();

    // Since a character can have multiple sockets, the system loops through all of them
    int gizmoId = 0;
    for (auto& pair : m_sockets)
    {
        Socket& socket = pair.second;

        // Get the base Bone matrix without the socket offset
        DirectX::SimpleMath::Matrix boneWorld = m_model ? 
            m_model->GetBoneWorldMatrix(socket.boneName.c_str(), ownerWorld) :
            (m_staticModel ? m_staticModel->GetBoneWorldMatrix(socket.boneName.c_str(), ownerWorld) : ownerWorld);

        DirectX::SimpleMath::Vector3 extractedScale;
        DirectX::SimpleMath::Quaternion extractedRotation;
        DirectX::SimpleMath::Vector3 extractedTranslation;

        if (boneWorld.Decompose(extractedScale, extractedRotation, extractedTranslation))
        {
            extractedRotation.Normalize();

            // Strip out the scaling to prevent the socket math from warping
            DirectX::SimpleMath::Matrix cleanBoneMatrix =
                DirectX::SimpleMath::Matrix::CreateFromQuaternion(extractedRotation) *
                DirectX::SimpleMath::Matrix::CreateTranslation(extractedTranslation);

            // Build the Socket's current Local Offset Matrix
            DirectX::SimpleMath::Matrix offsetMatrix =
                DirectX::SimpleMath::Matrix::CreateFromYawPitchRoll(socket.localRotation.y, socket.localRotation.x, socket.localRotation.z) *
                DirectX::SimpleMath::Matrix::CreateTranslation(socket.localPosition);

            // Combine them to get the Socket's true World position for the Gizmo
            DirectX::SimpleMath::Matrix socketWorld = offsetMatrix * cleanBoneMatrix;

            bool isPerspective = (std::abs(proj.m[3][3]) < 1e-4f);
            if (isPerspective)
            {
                DirectX::SimpleMath::Vector3 socketWorldPos = socketWorld.Translation();
                DirectX::SimpleMath::Vector4 clipPos = DirectX::SimpleMath::Vector4::Transform(
                    DirectX::SimpleMath::Vector4(socketWorldPos.x, socketWorldPos.y, socketWorldPos.z, 1.0f),
                    view * proj
                );
                if (clipPos.w <= 0.1f && !ImGuizmo::IsUsing())
                {
                    continue;
                }
            }

            // Scope identifier to prevent ImGuizmo state collision across multiple sockets
            ImGuizmo::PushID(gizmoId++);

            ImGuizmo::Manipulate(
                (float*)&view.m[0][0],
                (float*)&proj.m[0][0],
                (ImGuizmo::OPERATION)operation,
                (ImGuizmo::MODE)mode,
                (float*)&socketWorld.m[0][0]
            );

            // Apply dragged changes back to the Socket's LOCAL variables
            if (ImGuizmo::IsUsing())
            {
                // Detach the socket from the bone mathematically
                DirectX::SimpleMath::Matrix newLocal = socketWorld * cleanBoneMatrix.Invert();

                DirectX::SimpleMath::Vector3 scale, pos;
                DirectX::SimpleMath::Quaternion rot;

                if (newLocal.Decompose(scale, rot, pos))
                {
                    rot.Normalize();
                    // Save the new position
                    socket.localPosition = pos;

                    // Extract and save the new Euler angles for DirectX Y-X-Z order
                    float sinp = std::clamp(2.0f * (rot.w * rot.x + rot.y * rot.z), -1.0f, 1.0f);
                    socket.localRotation.x = std::asin(sinp);

                    float siny = 2.0f * (rot.w * rot.y - rot.z * rot.x);
                    float cosy = 1.0f - 2.0f * (rot.x * rot.x + rot.y * rot.y);
                    socket.localRotation.y = std::atan2(siny, cosy);

                    float sinr = 2.0f * (rot.w * rot.z - rot.x * rot.y);
                    float cosr = 1.0f - 2.0f * (rot.x * rot.x + rot.z * rot.z);
                    socket.localRotation.z = std::atan2(sinr, cosr);
                }
            }
            ImGuizmo::PopID();
        }
    }
}
#else
void HEIN::SocketComponent::DrawGizmo(const DirectX::SimpleMath::Matrix&, const DirectX::SimpleMath::Matrix&, int, int) {}
#endif


void HEIN::SocketComponent::AddSocket(const Socket& socket)
{
    m_sockets[socket.name] = socket;
}

bool HEIN::SocketComponent::HasSocket(const std::wstring& socketName) const
{
    return m_sockets.find(socketName) != m_sockets.end();
}

HEIN::Socket* HEIN::SocketComponent::GetSocket(const std::wstring& socketName)
{
    if (HasSocket(socketName))
    {
        return &m_sockets[socketName];
    }
    return nullptr;
}

DirectX::SimpleMath::Matrix HEIN::SocketComponent::GetSocketWorldMatrixForOwnerWorld(
    const std::wstring& socketName,
    const DirectX::SimpleMath::Matrix& customOwnerWorld
)
{
    SkinnedModelComponent* activeModel = nullptr;
    if (m_owner)
    {
        for (SkinnedModelComponent* candidate : m_owner->GetComponents<SkinnedModelComponent>())
        {
            if (!candidate) continue;
            if (!activeModel) activeModel = candidate;
            if (candidate->IsVisible())
            {
                activeModel = candidate;
                break;
            }
        }
    }
    if (!activeModel) activeModel = m_model;

    if (activeModel == nullptr && m_staticModel == nullptr && m_owner != nullptr)
    {
        m_staticModel = m_owner->GetComponent<StaticModelComponent>();
    }

    if (!HasSocket(socketName) || (activeModel == nullptr && m_staticModel == nullptr))
    {
        return customOwnerWorld;
    }

    const Socket& socket = m_sockets[socketName];
    DirectX::SimpleMath::Matrix boneWorld = activeModel
        ? activeModel->GetBoneWorldMatrix(socket.boneName.c_str(), customOwnerWorld)
        : (m_staticModel ? m_staticModel->GetBoneWorldMatrix(socket.boneName.c_str(), customOwnerWorld) : customOwnerWorld);

    DirectX::SimpleMath::Vector3 extractedScale;
    DirectX::SimpleMath::Quaternion extractedRotation;
    DirectX::SimpleMath::Vector3 extractedTranslation;

    if (boneWorld.Decompose(extractedScale, extractedRotation, extractedTranslation))
    {
        DirectX::SimpleMath::Matrix offsetMatrix =
            DirectX::SimpleMath::Matrix::CreateFromYawPitchRoll(socket.localRotation.y, socket.localRotation.x, socket.localRotation.z) *
            DirectX::SimpleMath::Matrix::CreateTranslation(socket.localPosition);

        extractedRotation.Normalize();

        DirectX::SimpleMath::Matrix cleanBoneMatrix =
            DirectX::SimpleMath::Matrix::CreateFromQuaternion(extractedRotation) *
            DirectX::SimpleMath::Matrix::CreateTranslation(extractedTranslation);

        return offsetMatrix * cleanBoneMatrix;
    }

    return customOwnerWorld;
}

DirectX::SimpleMath::Matrix HEIN::SocketComponent::GetSocketWorldMatrix(const std::wstring& socketName)
{
    if (m_transform == nullptr && m_owner != nullptr)
    {
        m_transform = m_owner->GetComponent<TransformComponent>();
    }
    const DirectX::SimpleMath::Matrix ownerWorld = m_transform ? m_transform->GetWorldMatrix() : DirectX::SimpleMath::Matrix::Identity;
    return GetSocketWorldMatrixForOwnerWorld(socketName, ownerWorld);
}
nlohmann::json HEIN::SocketComponent::Serialize()
{
    nlohmann::json data = IComponent::Serialize();
    nlohmann::json socketsArr = nlohmann::json::array();
    for (const auto& pair : m_sockets)
    {
        nlohmann::json sData;
        sData["Name"] = StringUtils::ToString(pair.second.name);
        sData["BoneName"] = StringUtils::ToString(pair.second.boneName);
        sData["PosX"] = pair.second.localPosition.x;
        sData["PosY"] = pair.second.localPosition.y;
        sData["PosZ"] = pair.second.localPosition.z;
        sData["RotX"] = pair.second.localRotation.x;
        sData["RotY"] = pair.second.localRotation.y;
        sData["RotZ"] = pair.second.localRotation.z;
        socketsArr.push_back(sData);
    }
    data["Sockets"] = socketsArr;
    return data;
}

void HEIN::SocketComponent::Deserialize(const nlohmann::json& data)
{
    IComponent::Deserialize(data);
    if (data.contains("Sockets"))
    {
        for (const auto& sData : data["Sockets"])
        {
            Socket s;
            if (sData.contains("Name"))
            {
                s.name = StringUtils::ToWString(sData["Name"].get<std::string>());
            }
            if (sData.contains("BoneName"))
            {
                s.boneName = StringUtils::ToWString(sData["BoneName"].get<std::string>());
            }
            if (sData.contains("PosX")) s.localPosition.x = sData["PosX"].is_number() ? sData["PosX"].get<float>() : 0.0f;
            if (sData.contains("PosY")) s.localPosition.y = sData["PosY"].is_number() ? sData["PosY"].get<float>() : 0.0f;
            if (sData.contains("PosZ")) s.localPosition.z = sData["PosZ"].is_number() ? sData["PosZ"].get<float>() : 0.0f;
            if (sData.contains("RotX")) s.localRotation.x = sData["RotX"].is_number() ? sData["RotX"].get<float>() : 0.0f;
            if (sData.contains("RotY")) s.localRotation.y = sData["RotY"].is_number() ? sData["RotY"].get<float>() : 0.0f;
            if (sData.contains("RotZ")) s.localRotation.z = sData["RotZ"].is_number() ? sData["RotZ"].get<float>() : 0.0f;
            m_sockets[s.name] = s;
        }
    }
}


} // namespace HEIN
