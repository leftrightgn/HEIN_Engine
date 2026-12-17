#include "pch.h"
#include "ActorManager.h"
#include "Assets/AssetRegistry.h"
#include "Assets/PrefabAsset.h"
#include "Common/StringUtils.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "System/ColliderPrimitives.h"
#include "Components/SocketAttachmentComponent.h"
#include "Components/TransformComponent.h"
#include "Components/LightComponent.h"
#include "Components/FogComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/SkinnedModelComponent.h"
#include "Components/TerrainComponent.h"
#include "Components/ParticleComponent.h"
#include "Camera/CameraController.h"
#include "Framework/GameContext.h"
#include <algorithm>
#include <cmath>

namespace HEIN
{
    static void ComputeCullingViewProj(
        const GameContext& gameContext,
        const DirectX::SimpleMath::Matrix& view,
        const DirectX::SimpleMath::Matrix& proj,
        DirectX::SimpleMath::Matrix& outView,
        DirectX::SimpleMath::Matrix& outProj)
    {
        outView = view;
        outProj = proj;

        if (gameContext.mainCamera != nullptr)
        {
            outView = gameContext.mainCamera->GetView();

            D3D11_VIEWPORT vp = gameContext.deviceResources.GetScreenViewport();
            float aspect = (vp.Height > 0.0f) ? (vp.Width / vp.Height) : (1280.0f / 720.0f);
            float fov = gameContext.mainCamera->GetFov();
            if (fov <= 0.0f) fov = DirectX::XM_PI / 4.0f;

            outProj = DirectX::SimpleMath::Matrix::CreatePerspectiveFieldOfView(
                fov, aspect, 0.1f, 5000.0f
            );
        }
    }

    static DirectX::SimpleMath::Vector3 ExtractCameraPosition(const DirectX::SimpleMath::Matrix& view)
    {
        DirectX::SimpleMath::Matrix invView = (std::abs(view.Determinant()) < 1e-6f)
            ? DirectX::SimpleMath::Matrix::Identity
            : view.Invert();
        return invView.Translation();
    }

    static DirectX::BoundingFrustum ComputeWorldFrustum(
        const DirectX::SimpleMath::Matrix& cullingView,
        const DirectX::SimpleMath::Matrix& cullingProj)
    {
        DirectX::BoundingFrustum worldFrustum(cullingProj, true);
        DirectX::SimpleMath::Matrix camWorld = (std::abs(cullingView.Determinant()) < 1e-6f)
            ? DirectX::SimpleMath::Matrix::Identity
            : cullingView.Invert();

        worldFrustum.Transform(worldFrustum, camWorld);
        DirectX::XMVECTOR q = DirectX::XMLoadFloat4(&worldFrustum.Orientation);
        q = DirectX::XMQuaternionNormalize(q);
        DirectX::XMStoreFloat4(&worldFrustum.Orientation, q);
        return worldFrustum;
    }

    static bool IsProxyVisibleInCameraFrustum(
        const RenderProxy& proxy,
        const DirectX::BoundingFrustum& worldFrustum,
        const SIMDFrustumPlanes& cameraFrustum)
    {
        if (!proxy.shapeProviders.empty())
        {
            for (const auto* provider : proxy.shapeProviders)
            {
                if (provider && provider->IntersectsAnyFrustum(worldFrustum))
                {
                    return true;
                }
            }
            return false;
        }

        if (proxy.light != nullptr)
        {
            return proxy.light->IntersectsFrustum(worldFrustum);
        }

        return cameraFrustum.IntersectsSphere(proxy.worldBounds);
    }

// LifeCycle
HEIN::Actor* HEIN::ActorManager::CreateActor(const std::wstring& tag)
{
    ActorID newID = m_nextID++;
    auto newActor = std::make_unique<Actor>(newID, tag);
    newActor->SetActorManager(this);

    Actor* ptr = newActor.get();
    m_actors[newID] = std::move(newActor);
    m_componentCacheDirty = true;
    m_renderProxiesDirty = true;

    return ptr;
}

void HEIN::ActorManager::DestroyID(ActorID id)
{
    if (id == INVALID_ACTOR_ID)
    {
        return;
    }
    m_componentCacheDirty = true;
    m_renderProxiesDirty = true;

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
void HEIN::ActorManager::BeginFrameTickAll(float deltaTime)
{
    m_componentCacheDirty = true;
    m_renderProxiesDirty = true;
    for (auto& pair : m_actors)
    {
        if (pair.second) pair.second->BeginFrameTick(deltaTime);
    }
}

void HEIN::ActorManager::UpdatePhaseAll(TickPhase phase)
{
    for (auto& pair : m_actors)
    {
        if (pair.second) pair.second->UpdatePhase(phase);
    }
}

void HEIN::ActorManager::EvaluateAnimationsAll()
{
    for (auto& pair : m_actors)
    {
        if (pair.second) pair.second->EvaluateAnimationPhase();
    }
}

void HEIN::ActorManager::LateUpdatePhaseAll(TickPhase phase, float deltaTime)
{
    for (auto& pair : m_actors)
    {
        if (pair.second) pair.second->LateUpdatePhase(phase, deltaTime);
    }
}

void HEIN::ActorManager::UpdateAll(float deltaTime)
{
    // Lockstep phase execution across all actors prevents component attachment order and map order bugs.
    BeginFrameTickAll(deltaTime);
    UpdatePhaseAll(TickPhase::Intent);
    UpdatePhaseAll(TickPhase::StateAndLoadout);
    UpdatePhaseAll(TickPhase::Locomotion);
    EvaluateAnimationsAll();
    UpdatePhaseAll(TickPhase::Default);
    UpdatePhaseAll(TickPhase::PostPhysicsIK);
    UpdatePhaseAll(TickPhase::Attachments);
}

void HEIN::ActorManager::UpdatePausedAll(float rawDeltaTime)
{
    for (auto& pair : m_actors)
    {
        if (pair.second) pair.second->UpdatePaused(rawDeltaTime);
    }
}

void HEIN::ActorManager::LateUpdateAll(float deltaTime)
{
    // Post-physics IK inside AnimatorComponent::LateUpdate runs before attached sockets read parent bone transforms.
    LateUpdatePhaseAll(TickPhase::PostPhysicsIK, deltaTime);
    LateUpdatePhaseAll(TickPhase::Animation, deltaTime);
    LateUpdatePhaseAll(TickPhase::Attachments, deltaTime);
    LateUpdatePhaseAll(TickPhase::Intent, deltaTime);
    LateUpdatePhaseAll(TickPhase::StateAndLoadout, deltaTime);
    LateUpdatePhaseAll(TickPhase::Locomotion, deltaTime);
    LateUpdatePhaseAll(TickPhase::Default, deltaTime);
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

    m_renderProxiesDirty = true;
}

void HEIN::ActorManager::BuildRenderProxies()
{
    m_renderProxies.clear();
    m_renderProxies.reserve(m_actors.size());
    m_renderProxiesDirty = false;

    for (const auto& pair : m_actors)
    {
        Actor* actor = pair.second.get();
        if (!actor || !actor->IsActive() || !actor->IsVisible())
        {
            continue;
        }

        TransformComponent* transform = actor->GetComponent<TransformComponent>();
        if (!transform)
        {
            continue;
        }

        RenderProxy proxy;
        proxy.actor = actor;
        proxy.worldMatrix = transform->GetWorldMatrix();
        proxy.staticModel = actor->GetComponent<StaticModelComponent>();
        proxy.skinnedModel = actor->GetComponent<SkinnedModelComponent>();
        proxy.terrain = actor->GetComponent<TerrainComponent>();
        proxy.particle = actor->GetComponent<ParticleComponent>();
        proxy.light = actor->GetComponent<LightComponent>();
        proxy.shapeProviders = actor->GetComponents<ICollisionShapeProvider>();
        proxy.isGhost = (proxy.skinnedModel && proxy.skinnedModel->IsGhostMode()) || (proxy.staticModel && proxy.staticModel->IsGhostMode());

        if (proxy.skinnedModel != nullptr && proxy.staticModel != nullptr)
        {
            DirectX::BoundingSphere::CreateMerged(
                proxy.worldBounds,
                proxy.skinnedModel->GetWorldBoundingSphere(proxy.worldMatrix),
                proxy.staticModel->GetWorldBoundingSphere(proxy.worldMatrix));
        }
        else if (proxy.skinnedModel != nullptr)
        {
            proxy.worldBounds = proxy.skinnedModel->GetWorldBoundingSphere(proxy.worldMatrix);
        }
        else if (proxy.staticModel != nullptr)
        {
            proxy.worldBounds = proxy.staticModel->GetWorldBoundingSphere(proxy.worldMatrix);
        }
        else
        {
            proxy.worldBounds = DirectX::BoundingSphere(proxy.worldMatrix.Translation(), 1.0f);
        }

        proxy.canCull = (
            !proxy.isGhost
            && !actor->HasWorldSpaceDynamicDraw()
            && proxy.terrain == nullptr
            && actor->IsFrustumCullingEnabled()
            && (!proxy.shapeProviders.empty()
                || proxy.light != nullptr
                || proxy.staticModel != nullptr
                || proxy.skinnedModel != nullptr));

        m_renderProxies.push_back(std::move(proxy));
    }
}
void HEIN::ActorManager::RefreshLightingCache(const DirectX::BoundingFrustum* cameraFrustum)
{
    m_cachedLighting.useDirectOverride = false;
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

void HEIN::ActorManager::DispatchSkinningAll(GameContext& gameContext)
{
    if (m_renderProxiesDirty)
    {
        BuildRenderProxies();
    }

    for (const RenderProxy& proxy : m_renderProxies)
    {
        if (proxy.skinnedModel != nullptr)
        {
            proxy.skinnedModel->DispatchSkinning(gameContext);
        }
    }
}

void HEIN::ActorManager::Draw3D(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& view,
    const DirectX::SimpleMath::Matrix& proj
)
{
    DrawOpaque3D(gameContext, view, proj);
    DrawTransparent3D(gameContext, view, proj);
}

void HEIN::ActorManager::DrawOpaque3D(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& view,
    const DirectX::SimpleMath::Matrix& proj
)
{
    if (m_renderProxiesDirty)
    {
        BuildRenderProxies();
    }
    DispatchSkinningAll(gameContext);

    // Build camera frustum for culling active point lights and render proxies
    DirectX::SimpleMath::Matrix cullingView;
    DirectX::SimpleMath::Matrix cullingProj;
    ComputeCullingViewProj(gameContext, view, proj, cullingView, cullingProj);

    DirectX::BoundingFrustum worldFrustum = ComputeWorldFrustum(cullingView, cullingProj);

    // Cache active lighting environment once for all 3D mesh and terrain components
    RefreshLightingCache(gameContext.enableFrustumCulling ? &worldFrustum : nullptr);

    const SIMDFrustumPlanes cameraFrustum = SIMDFrustumPlanes::FromViewProj(cullingView * cullingProj);
    const DirectX::SimpleMath::Vector3 camPos = ExtractCameraPosition(view);
    const bool cullCamera = gameContext.enableFrustumCulling;

    m_opaqueIndices.clear();
    m_ghostIndices.clear();
    m_transparentIndices.clear();

    for (uint32_t i = 0; i < static_cast<uint32_t>(m_renderProxies.size()); ++i)
    {
        RenderProxy& proxy = m_renderProxies[i];
        proxy.sqDistToCam = (proxy.worldBounds.Center - camPos).LengthSquared();

        if (proxy.particle != nullptr)
        {
            m_transparentIndices.push_back(i);
        }

        if (proxy.isGhost)
        {
            m_ghostIndices.push_back(i);
            continue;
        }

        if (cullCamera && proxy.canCull && !IsProxyVisibleInCameraFrustum(proxy, worldFrustum, cameraFrustum))
        {
            continue;
        }

        m_opaqueIndices.push_back(i);
    }

    // Draw opaque geometry Front-to-Back (terrain after foreground opaque meshes)
    std::sort(m_opaqueIndices.begin(), m_opaqueIndices.end(),
        [this](uint32_t a, uint32_t b)
        {
            const RenderProxy& pa = m_renderProxies[a];
            const RenderProxy& pb = m_renderProxies[b];
            const bool aTerrain = (pa.terrain != nullptr);
            const bool bTerrain = (pb.terrain != nullptr);
            if (aTerrain != bTerrain) return !aTerrain;
            return pa.sqDistToCam < pb.sqDistToCam;
        });

    for (uint32_t idx : m_opaqueIndices)
    {
        const RenderProxy& proxy = m_renderProxies[idx];
        proxy.actor->DrawComponents3D(gameContext, proxy.worldMatrix, view, proj);
    }
}

void HEIN::ActorManager::DrawTransparent3D(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& view, 
    const DirectX::SimpleMath::Matrix& proj
)
{
    // Draw transparent/ghost actors Back-to-Front after opaque world geometry
    std::sort(m_ghostIndices.begin(), m_ghostIndices.end(),
        [this](uint32_t a, uint32_t b)
        {
            return m_renderProxies[a].sqDistToCam > m_renderProxies[b].sqDistToCam;
        });

    for (uint32_t idx : m_ghostIndices)
    {
        const RenderProxy& proxy = m_renderProxies[idx];
        proxy.actor->DrawComponents3D(gameContext, proxy.worldMatrix, view, proj);
    }

    // Draw transparent 3D VFX Back-to-Front after all opaque geometry and ghosts
    std::sort(m_transparentIndices.begin(), m_transparentIndices.end(),
        [this](uint32_t a, uint32_t b)
        {
            return m_renderProxies[a].sqDistToCam > m_renderProxies[b].sqDistToCam;
        });

    for (uint32_t idx : m_transparentIndices)
    {
        const RenderProxy& proxy = m_renderProxies[idx];
        if (!proxy.particle->Is2D())
        {
            proxy.particle->DrawTransparent(gameContext, proxy.worldMatrix, view, proj);
        }
    }

    if (!m_ghostIndices.empty() || !m_transparentIndices.empty())
    {
        if (ID3D11DeviceContext* context = gameContext.deviceResources.GetD3DDeviceContext())
        {
            context->OMSetBlendState(gameContext.commonStates.Opaque(), nullptr, 0xFFFFFFFF);
            context->OMSetDepthStencilState(gameContext.commonStates.DepthDefault(), 0);
            context->RSSetState(gameContext.commonStates.CullCounterClockwise());
        }
    }
}

void HEIN::ActorManager::DrawDepthPrePass(
    GameContext& gameContext,
    const DirectX::SimpleMath::Matrix& view,
    const DirectX::SimpleMath::Matrix& proj)
{
    if (m_renderProxiesDirty)
    {
        BuildRenderProxies();
    }
    DispatchSkinningAll(gameContext);

    DirectX::SimpleMath::Matrix cullingView;
    DirectX::SimpleMath::Matrix cullingProj;
    ComputeCullingViewProj(gameContext, view, proj, cullingView, cullingProj);

    const DirectX::BoundingFrustum worldFrustum = ComputeWorldFrustum(cullingView, cullingProj);
    const SIMDFrustumPlanes cameraFrustum = SIMDFrustumPlanes::FromViewProj(cullingView * cullingProj);
    const DirectX::SimpleMath::Vector3 camPos = ExtractCameraPosition(view);
    const bool cullCamera = gameContext.enableFrustumCulling;

    m_opaqueIndices.clear();
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_renderProxies.size()); ++i)
    {
        RenderProxy& proxy = m_renderProxies[i];
        if (proxy.isGhost) continue;
        if (proxy.staticModel == nullptr && proxy.terrain == nullptr && proxy.skinnedModel == nullptr) continue;

        if (cullCamera && proxy.canCull && !IsProxyVisibleInCameraFrustum(proxy, worldFrustum, cameraFrustum))
        {
            continue;
        }

        proxy.sqDistToCam = (proxy.worldBounds.Center - camPos).LengthSquared();
        m_opaqueIndices.push_back(i);
    }

    std::sort(m_opaqueIndices.begin(), m_opaqueIndices.end(),
        [this](uint32_t a, uint32_t b)
        {
            const RenderProxy& pa = m_renderProxies[a];
            const RenderProxy& pb = m_renderProxies[b];
            const bool aTerrain = (pa.terrain != nullptr);
            const bool bTerrain = (pb.terrain != nullptr);
            if (aTerrain != bTerrain) return !aTerrain;
            return pa.sqDistToCam < pb.sqDistToCam;
        });

    for (uint32_t idx : m_opaqueIndices)
    {
        const RenderProxy& proxy = m_renderProxies[idx];
        if (proxy.staticModel != nullptr && !proxy.staticModel->Is2D())
        {
            proxy.staticModel->DrawDepthOnly(gameContext, proxy.worldMatrix, view, proj);
        }
        if (proxy.skinnedModel != nullptr && !proxy.skinnedModel->Is2D())
        {
            proxy.skinnedModel->DrawDepthOnly(gameContext, proxy.worldMatrix, view, proj);
        }
        if (proxy.terrain != nullptr && !proxy.terrain->Is2D())
        {
            proxy.terrain->DrawDepthOnly(gameContext, proxy.worldMatrix, view, proj);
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
    if (m_renderProxiesDirty)
    {
        BuildRenderProxies();
    }
    DispatchSkinningAll(gameContext);

    const SIMDFrustumPlanes lightFrustum = SIMDFrustumPlanes::FromViewProj(lightViewProj);
    const bool cullShadows = gameContext.enableFrustumCulling;

    for (const RenderProxy& proxy : m_renderProxies)
    {
        if (proxy.isGhost) continue; // Ghosts don't cast opaque shadows
        if (cullShadows && proxy.canCull && !lightFrustum.IntersectsSphere(proxy.worldBounds))
        {
            continue;
        }

        if (proxy.terrain != nullptr)
        {
            proxy.terrain->DrawShadow(gameContext, lightViewProj);
        }
        if (proxy.staticModel != nullptr)
        {
            proxy.staticModel->DrawShadow(gameContext, lightViewProj);
        }
        if (proxy.skinnedModel != nullptr)
        {
            proxy.skinnedModel->DrawShadow(gameContext, lightViewProj);
        }
    }
}

void HEIN::ActorManager::DeleteActor(ActorID id)
{
    DestroyID(id);
    CleanUpDestroyedActors();
    m_componentCacheDirty = true;
    m_renderProxies.clear();
    m_renderProxiesDirty = true;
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
    m_componentCacheDirty = true;
    m_renderProxies.clear();
    m_renderProxiesDirty = true;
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
    m_componentCacheDirty = true;
    m_renderProxiesDirty = true;
}

void HEIN::ActorManager::InitializeAfterDeserialize(GameContext& gameContext)
{
    for (auto& pair : m_actors)
    {
        pair.second->InitializeAfterDeserialize(gameContext);
    }
    m_renderProxiesDirty = true;
}

HEIN::Actor* HEIN::ActorManager::DuplicateActorHierarchyPass(
    Actor* sourceActor,
    ActorID newParentID,
    ActorRemapTable& remap,
    std::vector<Actor*>& outClonedActors
)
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

    // Record old-to-new ID and tag mappings so Pass B can rewire all internal references
    remap.idMap[sourceActor->GetID()] = newActor->GetID();
    remap.tagMap[sourceActor->GetTag()] = copyName;

    // Serialize source actor excluding children from JSON payload (children are cloned recursively)
    nlohmann::json actorJson = sourceActor->Serialize(nullptr);
    actorJson["Name"] = std::string(copyName.begin(), copyName.end());
    newActor->Deserialize(actorJson, this);

    ActorID parentToSet = (newParentID != INVALID_ACTOR_ID) ? newParentID : sourceActor->GetParentID();
    if (parentToSet != INVALID_ACTOR_ID)
    {
        Actor* parent = GetActor(parentToSet);
        if (parent)
        {
            newActor->SetParent(parent->GetID());
            parent->AddChild(newActor->GetID());
        }
    }

    // Offset the top-level duplicated actor slightly so it does not overlap the source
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

    outClonedActors.push_back(newActor);

    // Recursively duplicate any children of sourceActor
    for (ActorID childID : sourceActor->GetChildren())
    {
        Actor* child = GetActor(childID);
        if (child)
        {
            DuplicateActorHierarchyPass(child, newActor->GetID(), remap, outClonedActors);
        }
    }

    return newActor;
}

HEIN::Actor* HEIN::ActorManager::DuplicateActor(Actor* sourceActor, GameContext& gameContext, ActorID newParentID)
{
    if (sourceActor == nullptr) return nullptr;

    ActorRemapTable remap;
    std::vector<Actor*> clonedActors;
    Actor* rootCopy = DuplicateActorHierarchyPass(sourceActor, newParentID, remap, clonedActors);
    if (!rootCopy) return nullptr;

    // Remap OwnerID and every component's stored actor references before initializing or starting
    for (Actor* cloned : clonedActors)
    {
        const ActorID curOwner = cloned->GetOwnerID();
        if (remap.HasID(curOwner))
        {
            cloned->SetOwnerID(remap.RemapID(curOwner));
        }
        else if (cloned->GetParentID() != INVALID_ACTOR_ID)
        {
            cloned->SetOwnerID(cloned->GetParentID());
        }
        else
        {
            cloned->SetOwnerID(INVALID_ACTOR_ID);
        }
        cloned->RemapComponentActorReferences(remap);
    }

    for (Actor* cloned : clonedActors)
    {
        cloned->InitializeAfterDeserialize(gameContext);
        cloned->Start();
    }

    m_componentCacheDirty = true;
    m_renderProxiesDirty = true;
    return rootCopy;
}

static HEIN::Actor* InstantiatePrefabNodeRecursive(
    HEIN::ActorManager& manager,
    const nlohmann::json& nodeData,
    HEIN::ActorID parentID,
    HEIN::ActorRemapTable& remap,
    std::vector<HEIN::Actor*>& outSpawnedActors
)
{
    if (!nodeData.is_object()) return nullptr;

    std::wstring baseTag = L"PrefabActor";
    if (nodeData.contains("Name") && nodeData["Name"].is_string())
    {
        baseTag = HEIN::StringUtils::ToWString(nodeData["Name"].get<std::string>());
    }
    std::wstring uniqueTag = baseTag;
    int suffix = 1;
    while (manager.GetActorByName(uniqueTag) != nullptr)
    {
        uniqueTag = baseTag + L"_" + std::to_wstring(suffix++);
    }

    HEIN::Actor* newActor = manager.CreateActor(uniqueTag);
    if (!newActor) return nullptr;

    // Record original serialized ID/tag mappings so internal weapon/child references rewire cleanly.
    if (nodeData.contains("ID") && nodeData["ID"].is_number_unsigned())
    {
        remap.idMap[nodeData["ID"].get<HEIN::ActorID>()] = newActor->GetID();
    }
    remap.tagMap[baseTag] = uniqueTag;

    nlohmann::json singleNodeJson = nodeData;
    singleNodeJson.erase("Children");
    singleNodeJson["Name"] = HEIN::StringUtils::ToString(uniqueTag);
    newActor->Deserialize(singleNodeJson, &manager);

    if (parentID != HEIN::INVALID_ACTOR_ID)
    {
        if (HEIN::Actor* parent = manager.GetActor(parentID))
        {
            newActor->SetParent(parent->GetID());
            parent->AddChild(newActor->GetID());
        }
    }

    outSpawnedActors.push_back(newActor);

    if (nodeData.contains("Children") && nodeData["Children"].is_array())
    {
        for (const auto& childJson : nodeData["Children"])
        {
            InstantiatePrefabNodeRecursive(manager, childJson, newActor->GetID(), remap, outSpawnedActors);
        }
    }

    return newActor;
}

HEIN::Actor* HEIN::ActorManager::InstantiatePrefab(
    const AssetRef& prefabRef,
    GameContext& gameContext,
    const DirectX::SimpleMath::Vector3* worldSpawnPos,
    ActorID parentID
)
{
    AssetRegistry* registry = gameContext.assetRegistry ? gameContext.assetRegistry : AssetRegistry::GetActiveInstance();
    if (!registry) return nullptr;

    nlohmann::json prefabJson;
    if (!PrefabAsset::LoadPrefabJson(prefabRef, *registry, prefabJson))
    {
        return nullptr;
    }

    ActorRemapTable remap;
    std::vector<Actor*> spawnedActors;
    Actor* rootActor = InstantiatePrefabNodeRecursive(*this, prefabJson["RootActor"], parentID, remap, spawnedActors);
    if (!rootActor) return nullptr;

    // Record canonical prefab lineage on the root actor so the Editor can apply overrides back to disk.
    std::string resolvedVirtualPath = prefabRef.cachedPath;
    if (prefabRef.id != INVALID_ASSET_ID)
    {
        if (const AssetMetadata* meta = registry->FindByID(prefabRef.id))
        {
            resolvedVirtualPath = meta->virtualPath;
        }
    }
    else if (!resolvedVirtualPath.empty())
    {
        if (const AssetMetadata* meta = registry->FindByPath(resolvedVirtualPath))
        {
            resolvedVirtualPath = meta->virtualPath;
        }
    }
    std::wstring originalRootTag = rootActor->GetTag();
    if (prefabJson["RootActor"].contains("Name") && prefabJson["RootActor"]["Name"].is_string())
    {
        originalRootTag = StringUtils::ToWString(prefabJson["RootActor"]["Name"].get<std::string>());
    }
    rootActor->SetSourcePrefab(resolvedVirtualPath, originalRootTag);

    if (worldSpawnPos != nullptr)
    {
        if (auto* tr = rootActor->GetComponent<TransformComponent>())
        {
            tr->SetPosition(*worldSpawnPos);
        }
    }

    // Rewire internal OwnerID and component actor references across the newly spawned hierarchy.
    for (Actor* spawned : spawnedActors)
    {
        const ActorID curOwner = spawned->GetOwnerID();
        if (remap.HasID(curOwner))
        {
            spawned->SetOwnerID(remap.RemapID(curOwner));
        }
        else if (spawned->GetParentID() != INVALID_ACTOR_ID)
        {
            spawned->SetOwnerID(spawned->GetParentID());
        }
        else
        {
            spawned->SetOwnerID(INVALID_ACTOR_ID);
        }
        spawned->RemapComponentActorReferences(remap);
    }

    for (Actor* spawned : spawnedActors)
    {
        spawned->InitializeAfterDeserialize(gameContext);
        spawned->Start();
    }

    UpdateAllHierarchies();
    m_componentCacheDirty = true;
    m_renderProxiesDirty = true;
    return rootActor;
}

bool HEIN::ActorManager::SaveActorAsPrefab(
    Actor* rootActor,
    GameContext& gameContext,
    const std::string& virtualPath,
    AssetID* outAssetID,
    std::string* outError
)
{
    AssetRegistry* registry = gameContext.assetRegistry ? gameContext.assetRegistry : AssetRegistry::GetActiveInstance();
    if (!registry)
    {
        if (outError) *outError = "AssetRegistry is not initialized.";
        return false;
    }
    return PrefabAsset::SaveActorTreeToPrefab(rootActor, *this, *registry, virtualPath, outAssetID, outError);
}

HEIN::Actor* HEIN::ActorManager::FindPrefabRoot(Actor* actor) const
{
    Actor* cur = actor;
    int guard = 0;
    while (cur != nullptr && guard++ < 64)
    {
        if (cur->HasSourcePrefab())
        {
            return cur;
        }
        const ActorID parentID = cur->GetParentID();
        if (parentID == INVALID_ACTOR_ID) break;
        auto it = m_actors.find(parentID);
        cur = (it != m_actors.end()) ? it->second.get() : nullptr;
    }
    return nullptr;
}

static void RestorePrefabSocketTagsRecursive(
    HEIN::ActorManager& manager,
    HEIN::Actor* node,
    const std::wstring& fromTag,
    const std::wstring& toTag,
    std::vector<std::pair<HEIN::SocketAttachmentComponent*, std::wstring>>& savedTags
)
{
    if (!node) return;
    if (auto* sock = node->GetComponent<HEIN::SocketAttachmentComponent>())
    {
        if (sock->GetOwnerTag() == fromTag)
        {
            savedTags.emplace_back(sock, sock->GetOwnerTag());
            sock->SetOwnerTag(toTag);
        }
    }
    for (HEIN::ActorID childID : node->GetChildren())
    {
        RestorePrefabSocketTagsRecursive(manager, manager.GetActor(childID), fromTag, toTag, savedTags);
    }
}

bool HEIN::ActorManager::ApplyActorToSourcePrefab(
    Actor* anyActorInPrefab,
    GameContext& gameContext,
    std::string* outError
)
{
    Actor* prefabRoot = FindPrefabRoot(anyActorInPrefab);
    if (!prefabRoot)
    {
        if (outError) *outError = "Selected actor is not linked to a source prefab.";
        return false;
    }

    // Temporarily strip runtime deduplication suffixes (e.g. Paragon_Minion_1 -> Paragon_Minion) while serializing.
    const std::wstring runtimeTag = prefabRoot->GetTag();
    const std::wstring cleanTag = prefabRoot->GetSourcePrefabRootTag().empty()
        ? runtimeTag
        : prefabRoot->GetSourcePrefabRootTag();
    std::vector<std::pair<SocketAttachmentComponent*, std::wstring>> savedSocketTags;

    if (cleanTag != runtimeTag)
    {
        prefabRoot->SetTag(cleanTag);
        RestorePrefabSocketTagsRecursive(*this, prefabRoot, runtimeTag, cleanTag, savedSocketTags);
    }

    const bool ok = SaveActorAsPrefab(prefabRoot, gameContext, prefabRoot->GetSourcePrefabPath(), nullptr, outError);

    if (cleanTag != runtimeTag)
    {
        prefabRoot->SetTag(runtimeTag);
        for (auto& [sock, prevTag] : savedSocketTags)
        {
            if (sock) sock->SetOwnerTag(prevTag);
        }
    }
    return ok;
}

void HEIN::ActorManager::ClearAllActors()
{
    m_pendingDestorys.clear();
    m_componentCache.clear();
    m_componentCacheDirty = true;
    m_renderProxies.clear();
    m_opaqueIndices.clear();
    m_ghostIndices.clear();
    m_transparentIndices.clear();
    m_renderProxiesDirty = true;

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
