#include "pch.h"
#include "ActorManager.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/SocketAttachmentComponent.h"
#include "Components/TransformComponent.h"
#include "Components/LightComponent.h"
#include "Components/FogComponent.h"
#include "Camera/CameraController.h"
#include "Framework/GameContext.h"


namespace HEIN
{
// LifeCycle
HEIN::Actor* HEIN::ActorManager::CreateActor(const std::wstring& tag)
{
    ActorID newID = m_nextID++;
    auto newActor = std::make_unique<Actor>(newID, tag);

    Actor* ptr = newActor.get();
    m_actors[newID] = std::move(newActor);

    return ptr;
}

void HEIN::ActorManager::DestroyID(ActorID id)
{
    if (id == INVALID_ACTOR_ID)
    {
        return;
    }

    // Check if it's already in the pending list to prevent infinite recursion
    if (std::find(m_pendingDestorys.begin(), m_pendingDestorys.end(), id) != m_pendingDestorys.end())
    {
        return;
    }

    // Don't destroy immediately Put in the pending lists
    m_pendingDestorys.push_back(id);

    // Cascade destroy to any actor that is a child of this actor
    for (const auto& pair : m_actors)
    {
        if (pair.second->GetParentID() != INVALID_ACTOR_ID && pair.second->GetParentID() == id)
        {
            DestroyID(pair.second->GetID());
        }
        else if (pair.second->GetOwnerID() != INVALID_ACTOR_ID && pair.second->GetOwnerID() == id)
        {
            pair.second->SetOwnerID(INVALID_ACTOR_ID);
        }
    }
}

HEIN::Actor* HEIN::ActorManager::GetActor(ActorID id)
{
    auto it = m_actors.find(id);
    if (it != m_actors.end())
    {
        return it->second.get();
    }
    return nullptr;
}

HEIN::Actor* HEIN::ActorManager::GetActorByName(const std::wstring& name)
{
    for (const std::pair<const HEIN::ActorID, std::unique_ptr<HEIN::Actor>>& pair : m_actors)
    {
        
        if (pair.second->GetTag() == name)
        {
            return pair.second.get();
        }
    }
    return nullptr;
}

HEIN::Actor* HEIN::ActorManager::GetFirstActorByType(ActorType type) const
{
    for (const auto& [id, actor] : m_actors)
    {
        if (actor && actor->GetActorType() == type)
        {
            return actor.get();
        }
    }
    return nullptr;
}

std::vector<HEIN::Actor*> HEIN::ActorManager::GetActorsByType(ActorType type) const
{
    std::vector<Actor*> result;
    for (const auto& [id, actor] : m_actors)
    {
        if (actor && actor->GetActorType() == type)
        {
            result.push_back(actor.get());
        }
    }
    return result;
}

// Game Loop
void HEIN::ActorManager::UpdateAll(float deltaTime)
{
    for (auto& pair : m_actors)
    {
        pair.second->Update(deltaTime);
    }
}

void HEIN::ActorManager::LateUpdateAll(float deltaTime)
{
    for (auto& pair : m_actors)
    {
        pair.second->LateUpdate(deltaTime);
    }
}

void HEIN::ActorManager::UpdateAllHierarchies()
{
    for (auto& pair : m_actors)
    {
        Actor* actor = pair.second.get();

        if (actor->GetParentID() == HEIN::INVALID_ACTOR_ID)
        {
            CascadeTransforms(actor->GetID());
        }
    }
}
void HEIN::ActorManager::RefreshLightingCache(const DirectX::BoundingFrustum* cameraFrustum)
{
    m_cachedLighting.directionalLight = nullptr;
    m_cachedLighting.pointLightCount = 0;
    m_cachedLighting.fog = nullptr;
    memset(m_cachedLighting.pointLights, 0, sizeof(m_cachedLighting.pointLights));

    for (const auto& pair : m_actors)
    {
        if (!pair.second || !pair.second->IsActive()) continue;

        if (!m_cachedLighting.fog)
        {
            m_cachedLighting.fog = pair.second->GetComponent<HEIN::FogComponent>();
        }

        if (auto* lc = pair.second->GetComponent<HEIN::LightComponent>())
        {
            if (lc->GetLightType() == HEIN::LightType::Directional && !m_cachedLighting.directionalLight)
            {
                m_cachedLighting.directionalLight = lc;
            }
            else if (lc->GetLightType() == HEIN::LightType::Point && m_cachedLighting.pointLightCount < 8)
            {
                // Frustum cull point light if camera frustum is provided
                if (cameraFrustum != nullptr && !lc->IntersectsFrustum(*cameraFrustum))
                {
                    continue;
                }

                auto* trans = pair.second->GetComponent<HEIN::TransformComponent>();
                if (trans)
                {
                    int idx = m_cachedLighting.pointLightCount;
                    m_cachedLighting.pointLights[idx].Position = trans->GetWorldMatrix().Translation();
                    m_cachedLighting.pointLights[idx].Range = lc->GetRange();
                    m_cachedLighting.pointLights[idx].ColorAndIntensity = DirectX::SimpleMath::Vector4(
                        lc->GetColor().x, lc->GetColor().y, lc->GetColor().z, lc->GetIntensity()
                    );
                    m_cachedLighting.pointLightCount++;
                }
            }
        }
    }

    // Compute Order-1 Spherical Harmonics (L1 SH2) Indirect Lighting Probe
    DirectX::SimpleMath::Vector3 skyColor(0.46f, 0.50f, 0.58f);
    DirectX::SimpleMath::Vector3 groundColor(0.24f, 0.22f, 0.26f);
    DirectX::SimpleMath::Vector3 dirLightDir(0.0f, -1.0f, 0.0f);
    DirectX::SimpleMath::Vector3 dirLightColor(1.0f, 1.0f, 1.0f);
    float dirLightIntensity = 1.0f;
    float bounceIntensity = 1.0f;
    float specOcclusion = 1.0f;
    float wrapDiffuse = 0.2f;

    if (m_cachedLighting.directionalLight)
    {
        auto sky = m_cachedLighting.directionalLight->GetSkyAmbientColor();
        auto ground = m_cachedLighting.directionalLight->GetGroundAmbientColor();
        auto color = m_cachedLighting.directionalLight->GetColor();
        skyColor = DirectX::SimpleMath::Vector3(sky.x, sky.y, sky.z);
        groundColor = DirectX::SimpleMath::Vector3(ground.x, ground.y, ground.z);
        dirLightColor = DirectX::SimpleMath::Vector3(color.x, color.y, color.z);
        dirLightIntensity = m_cachedLighting.directionalLight->GetIntensity();
        bounceIntensity = m_cachedLighting.directionalLight->GetIndirectBounceIntensity();
        specOcclusion = m_cachedLighting.directionalLight->GetSpecularOcclusion();
        wrapDiffuse = m_cachedLighting.directionalLight->GetWrapDiffuse();

        if (auto* owner = m_cachedLighting.directionalLight->GetOwner())
        {
            if (auto* trans = owner->GetComponent<HEIN::TransformComponent>())
            {
                dirLightDir = trans->GetWorldMatrix().Forward();
                dirLightDir.Normalize();
            }
        }
    }

    // Direction opposite to sunlight receives indirect bounce off stage surfaces
    DirectX::SimpleMath::Vector3 bounceDir = -dirLightDir;
    DirectX::SimpleMath::Vector3 sunBounce = dirLightColor * (dirLightIntensity * bounceIntensity * 0.25f);

    // Sum ambient contribution from visible point lights into probe DC term
    DirectX::SimpleMath::Vector3 pointLightAmbient(0.0f, 0.0f, 0.0f);
    for (int i = 0; i < m_cachedLighting.pointLightCount; ++i)
    {
        DirectX::SimpleMath::Vector3 ptColor(
            m_cachedLighting.pointLights[i].ColorAndIntensity.x,
            m_cachedLighting.pointLights[i].ColorAndIntensity.y,
            m_cachedLighting.pointLights[i].ColorAndIntensity.z
        );
        float ptIntensity = m_cachedLighting.pointLights[i].ColorAndIntensity.w;
        pointLightAmbient += ptColor * (ptIntensity * 0.05f);
    }

    DirectX::SimpleMath::Vector3 dc = (skyColor + groundColor) * 0.5f + sunBounce * 0.25f + pointLightAmbient;
    DirectX::SimpleMath::Vector3 gy = (skyColor - groundColor) * 0.5f;
    DirectX::SimpleMath::Vector3 gBounce = sunBounce * 0.5f;

    m_cachedLighting.SH_Ar = DirectX::SimpleMath::Vector4(gBounce.x * bounceDir.x, gy.x + gBounce.x * bounceDir.y, gBounce.x * bounceDir.z, dc.x);
    m_cachedLighting.SH_Ag = DirectX::SimpleMath::Vector4(gBounce.y * bounceDir.x, gy.y + gBounce.y * bounceDir.y, gBounce.y * bounceDir.z, dc.y);
    m_cachedLighting.SH_Ab = DirectX::SimpleMath::Vector4(gBounce.z * bounceDir.x, gy.z + gBounce.z * bounceDir.y, gBounce.z * bounceDir.z, dc.z);
    m_cachedLighting.indirectParams = DirectX::SimpleMath::Vector4(bounceIntensity, specOcclusion, wrapDiffuse, 0.0f);
}

void HEIN::ActorManager::Draw3D(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& view, 
    const DirectX::SimpleMath::Matrix& proj
)
{
    // Build camera frustum for culling active point lights and actors
    DirectX::SimpleMath::Matrix cullingView = view;
    DirectX::SimpleMath::Matrix cullingProj = proj;

    if (gameContext.mainCamera != nullptr)
    {
        cullingView = gameContext.mainCamera->GetView();

        D3D11_VIEWPORT vp = gameContext.deviceResources.GetScreenViewport();
        float aspect = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : (1280.0f / 720.0f);
        float fov = gameContext.mainCamera->GetFov();
        if (fov <= 0.0f) fov = DirectX::XM_PI / 4.0f;

        cullingProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(
            fov, aspect, 0.1f, 5000.0f
        );
    }

    DirectX::BoundingFrustum worldFrustum(cullingProj, true);
    DirectX::SimpleMath::Matrix camWorld;
    if (std::abs(cullingView.Determinant()) < 1e-6f)
        camWorld = DirectX::SimpleMath::Matrix::Identity;
    else
        camWorld = cullingView.Invert();

    worldFrustum.Transform(worldFrustum, camWorld);
    DirectX::XMVECTOR q = DirectX::XMLoadFloat4(&worldFrustum.Orientation);
    q = DirectX::XMQuaternionNormalize(q);
    DirectX::XMStoreFloat4(&worldFrustum.Orientation, q);

    // Cache active lighting environment once for all 3D mesh and terrain components
    RefreshLightingCache(gameContext.enableFrustumCulling ? &worldFrustum : nullptr);

    // Draw all opaque 3D components for non-ghost actors
    for (std::pair<const HEIN::ActorID, std::unique_ptr<HEIN::Actor>>& pair : m_actors)
    {
        if (pair.second && pair.second->GetActorType() != HEIN::ActorType::Ghost)
        {
            pair.second->Draw(gameContext, view, proj);
        }
    }

    // Draw transparent/ghost actors after opaque world geometry
    for (std::pair<const HEIN::ActorID, std::unique_ptr<HEIN::Actor>>& pair : m_actors)
    {
        if (pair.second && pair.second->GetActorType() == HEIN::ActorType::Ghost)
        {
            pair.second->Draw(gameContext, view, proj);
        }
    }

    // Draw transparent 3D VFX (e.g. Weapon Ribbon Trails) after all opaque geometry
    for (std::pair<const HEIN::ActorID, std::unique_ptr<HEIN::Actor>>& pair : m_actors)
    {
        if (pair.second)
        {
            pair.second->DrawTransparent(gameContext, view, proj);
        }
    }
}

void HEIN::ActorManager::DrawDepthPrePass(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& view,
    const DirectX::SimpleMath::Matrix& proj
)
{
    // Draw depth-only for all active opaque actors
    for (const auto& pair : m_actors)
    {
        if (pair.second && pair.second->IsActive() && pair.second->IsVisible() && pair.second->GetActorType() != HEIN::ActorType::Ghost)
        {
            pair.second->DrawDepthOnly(gameContext, view, proj);
        }
    }
}

void HEIN::ActorManager::Draw2DAll(GameContext& gameContext)
{
    // Draw all 2D UI components on top of 3D geometry
    if (gameContext.showUI)
    {
        for (std::pair<const HEIN::ActorID, std::unique_ptr<HEIN::Actor>>& pair : m_actors)
        {
            pair.second->Draw2D(gameContext);
        }
    }
}

void HEIN::ActorManager::DrawAll(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& view, 
    const DirectX::SimpleMath::Matrix& proj
)
{
    Draw3D(gameContext, view, proj);
    Draw2DAll(gameContext);
}
void HEIN::ActorManager::DrawAllShadows(GameContext& gameContext, const DirectX::SimpleMath::Matrix& lightViewProj)
{
    for (auto& pair : m_actors)
    {
        if (!pair.second->IsVisible() || !pair.second->IsActive()) continue;
        if (pair.second->GetActorType() == HEIN::ActorType::Ghost) continue; // Ghosts don't cast opaque shadows

        auto components = pair.second->GetComponents<IComponent>();
        for (auto* comp : components)
        {
            // Call the new DrawShadow method from IComponent
            comp->DrawShadow(gameContext, lightViewProj);
        }
    }
}

void HEIN::ActorManager::DeleteActor(ActorID id)
{
    DestroyID(id);
    CleanUpDestroyedActors();
}

void HEIN::ActorManager::CleanUpDestroyedActors()
{
    if (m_pendingDestorys.empty()) return;

    for (ActorID deadID : m_pendingDestorys)
    {
        Actor* deadActor = GetActor(deadID);
        if (deadActor != nullptr)
        {
            ActorID parentID = deadActor->GetParentID();
            if (parentID != HEIN::INVALID_ACTOR_ID)
            {
                Actor* parent = GetActor(parentID);
                if (parent != nullptr)
                {
                    parent->RemoveChild(deadID);
                }
            }
        }
        m_actors.erase(deadID);
    }
    m_pendingDestorys.clear();
}

nlohmann::json HEIN::ActorManager::Serialize()
{
    nlohmann::json sceneData;
    nlohmann::json actorsArray = nlohmann::json::array();

    for (auto& pair : m_actors)
    {
        HEIN::Actor* actor = pair.second.get();

        // Only serialize ROOT actors. Children are serialized recursively by their parents.
        if (actor != nullptr && actor->GetParentID() == HEIN::INVALID_ACTOR_ID)
        {
            actorsArray.push_back(actor->Serialize(this));
        }

    }
    sceneData["Actors"] = actorsArray;

    return sceneData;
}

void HEIN::ActorManager::Deserialize(const nlohmann::json& sceneData)
{
    if (sceneData.contains("Actors"))
    {
        for (const auto& actorData : sceneData["Actors"])
        {
            std::wstring actorTag = L"Unknown";

            if (actorData.contains("Name"))
            {
                actorTag = StringUtils::ToWString(actorData["Name"].get<std::string>());
            }

            HEIN::Actor* targetActor = GetActorByName(actorTag);
            
            if (targetActor == nullptr)
            {
                targetActor = CreateActor(actorTag);
            }

            if (targetActor != nullptr)
            {
                targetActor->Deserialize(actorData, this);
            }
        }
        
    }
}

void HEIN::ActorManager::InitializeAfterDeserialize(GameContext& gameContext)
{
    for (auto& pair : m_actors)
    {
        pair.second->InitializeAfterDeserialize(gameContext);
    }
}

HEIN::Actor* HEIN::ActorManager::DuplicateActor(Actor* sourceActor, GameContext& gameContext, ActorID newParentID)
{
    if (sourceActor == nullptr) return nullptr;

    // Generate unique name for copy
    std::wstring baseName = sourceActor->GetTag();
    std::wstring copyName = baseName + L"_Copy";
    int count = 1;
    while (GetActorByName(copyName) != nullptr)
    {
        copyName = baseName + L"_Copy" + std::to_wstring(count++);
    }

    HEIN::Actor* newActor = CreateActor(copyName);
    if (!newActor) return nullptr;

    newActor->SetActorType(sourceActor->GetActorType());

    // Serialize source actor excluding children from JSON payload (children are cloned recursively)
    nlohmann::json actorJson = sourceActor->Serialize(nullptr);
    actorJson["Name"] = std::string(copyName.begin(), copyName.end());

    newActor->Deserialize(actorJson, this);

    // Parent and Owner assignment:
    ActorID parentToSet = (newParentID != INVALID_ACTOR_ID) ? newParentID : sourceActor->GetParentID();
    if (parentToSet != INVALID_ACTOR_ID)
    {
        Actor* parent = GetActor(parentToSet);
        if (parent)
        {
            newActor->SetParent(parent->GetID());
            parent->AddChild(newActor->GetID());
            newActor->SetOwnerID(parent->GetID());

            // If this child actor has a socket attachment, re-target to the new parent
            if (auto* socketComp = newActor->GetComponent<SocketAttachmentComponent>())
            {
                socketComp->SetOwnerTag(parent->GetTag());
                socketComp->Initialize(parent->GetID(), socketComp->GetSocketName());
            }
        }
    }

    // If this is the root duplicated object, offset position slightly so it does not perfectly overlap
    if (newParentID == INVALID_ACTOR_ID)
    {
        HEIN::TransformComponent* trans = newActor->GetComponent<HEIN::TransformComponent>();
        if (trans)
        {
            DirectX::SimpleMath::Vector3 pos = trans->GetPosition();
            pos.x += 1.0f;
            pos.z += 1.0f;
            trans->SetPosition(pos);
        }
    }

    // Recursively duplicate any children of sourceActor
    for (ActorID childID : sourceActor->GetChildren())
    {
        Actor* child = GetActor(childID);
        if (child)
        {
            DuplicateActor(child, gameContext, newActor->GetID());
        }
    }

    newActor->InitializeAfterDeserialize(gameContext);
    newActor->Start();

    return newActor;
}

void HEIN::ActorManager::ClearAllActors()
{
    m_pendingDestorys.clear();

    // Detach each actor from the map before destroying it, so component destructors
    // that query this manager never observe a half-cleared container.
    while (!m_actors.empty())
    {
        auto it = m_actors.begin();
        std::unique_ptr<Actor> doomed = std::move(it->second);
        m_actors.erase(it);
        doomed.reset();
    }
}

void HEIN::ActorManager::ReleaseEditorResources()
{
    for (auto& pair : m_actors)
    {
        if (!pair.second) continue;
        std::vector<ColliderComponent*> colliders = pair.second->GetComponents<ColliderComponent>();
        for (auto* col : colliders)
        {
            if (col) col->ReleaseDebugResources();
        }
    }
}

bool HEIN::ActorManager::IsDescendantOf(ActorID potentialChild, ActorID potentialParent) const
{
    if (potentialChild == INVALID_ACTOR_ID || potentialParent == INVALID_ACTOR_ID) return false;
    if (potentialChild == potentialParent) return true;

    auto it = m_actors.find(potentialChild);
    if (it == m_actors.end()) return false;

    for (ActorID cID : it->second->GetChildren())
    {
        if (cID == potentialParent || IsDescendantOf(cID, potentialParent))
        {
            return true;
        }
    }
    return false;
}

void HEIN::ActorManager::SetParent(ActorID childID, ActorID newParentID, bool keepWorldTransform)
{
    Actor* child = GetActor(childID);
    if (!child) return;

    // Prevent parenting to self or cyclic parenting to one of child's descendants
    if (childID == newParentID || (newParentID != INVALID_ACTOR_ID && IsDescendantOf(childID, newParentID)))
    {
        return;
    }

    ActorID oldParentID = child->GetParentID();
    if (oldParentID == newParentID) return;

    TransformComponent* childTransform = child->GetComponent<TransformComponent>();
    DirectX::SimpleMath::Matrix worldMat = childTransform ? childTransform->GetWorldMatrix() : DirectX::SimpleMath::Matrix::Identity;

    // Remove from old parent's children list
    if (oldParentID != INVALID_ACTOR_ID)
    {
        Actor* oldParent = GetActor(oldParentID);
        if (oldParent)
        {
            oldParent->RemoveChild(childID);
        }
    }

    // Set new parent
    child->SetParent(newParentID);
    if (newParentID != INVALID_ACTOR_ID)
    {
        Actor* newParent = GetActor(newParentID);
        if (newParent)
        {
            newParent->AddChild(childID);
        }
    }

    // Keep world transform if requested
    if (keepWorldTransform && childTransform)
    {
        DirectX::SimpleMath::Matrix newParentWorld = DirectX::SimpleMath::Matrix::Identity;
        if (newParentID != INVALID_ACTOR_ID)
        {
            Actor* newParent = GetActor(newParentID);
            if (newParent)
            {
                TransformComponent* parentTrans = newParent->GetComponent<TransformComponent>();
                if (parentTrans)
                {
                    newParentWorld = parentTrans->GetWorldMatrix();
                }
            }
        }

        DirectX::SimpleMath::Matrix parentInverse = DirectX::SimpleMath::Matrix::Identity;
        if (std::abs(newParentWorld.Determinant()) > 1e-6f)
        {
            parentInverse = newParentWorld.Invert();
        }

        DirectX::SimpleMath::Matrix localMat = worldMat * parentInverse;
        DirectX::SimpleMath::Vector3 scale, pos;
        DirectX::SimpleMath::Quaternion rot;
        if (localMat.Decompose(scale, rot, pos))
        {
            rot.Normalize();
            childTransform->SetPosition(pos);
            childTransform->SetRotation(rot);
            childTransform->SetScale(scale);
        }
        childTransform->SetParentMatrix(newParentWorld);
    }

    UpdateAllHierarchies();
}

void HEIN::ActorManager::CascadeTransforms(ActorID parentID)
{
    Actor* parent = GetActor(parentID);
    if (parent == nullptr) return;

    HEIN::TransformComponent* parentTransform = parent->GetComponent<HEIN::TransformComponent>();
    if (parentTransform == nullptr) return;

    // Get the parent Final world Matrix
    DirectX::SimpleMath::Matrix parentWorld = parentTransform->GetWorldMatrix();

    const std::vector<ActorID>& children = parent->GetChildren();
    // Give the matrix to every child 
    for (size_t i = 0; i < children.size(); ++i)
    {
        Actor* child = GetActor(children[i]);
        if (child != nullptr)
        {
            // If the child uses SocketAttachmentComponent, its parent matrix is dynamically driven by the bone socket
            if (child->GetComponent<HEIN::SocketAttachmentComponent>() != nullptr)
            {
                continue;
            }

            HEIN::TransformComponent* childTransform = child->GetComponent<HEIN::TransformComponent>();

            if (childTransform != nullptr)
            {
                childTransform->SetParentMatrix(parentWorld);
            }

            CascadeTransforms(child->GetID());
        }
    }
}


} // namespace HEIN
