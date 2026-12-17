#include "pch.h"
#include "Actor.h"
#include "ActorManager.h"
#include "Camera/CameraController.h"
#include "Components/AnimatorComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Components/LightComponent.h"
#include "Components/IComponent.h"
#include "Components/SkinnedModelComponent.h"
#include "Components/TransformComponent.h"
#include "Factory/ComponentFactory.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "ImGui/imgui.h"
#endif


namespace HEIN
{
HEIN::Actor::Actor(ActorID id, const std::wstring& tag)
	: m_id(id)
	, m_tag(tag)
	, m_type(ActorType::Default)
{
}

HEIN::Actor::~Actor()
{
	// Mark actor as destroying and reset components in reverse order so no destructor sees a dangling unique_ptr
	m_isDestroying = true;
	for (size_t i = m_components.size(); i > 0; --i)
	{
		m_components[i - 1].reset();
	}
	m_components.clear();
}

GameContext* HEIN::Actor::GetGameContext() const noexcept
{
	return m_manager ? m_manager->GetGameContext() : nullptr;
}

GameContext* HEIN::IComponent::GetGameContext() const noexcept
{
	return m_owner ? m_owner->GetGameContext() : nullptr;
}

void HEIN::Actor::SetActive(bool active)
{
	if (m_isActive == active) return;
	m_isActive = active;
	// Notify ActorManager immediately so cached active-component queries (e.g. PostProcessSystem) stay accurate on this frame.
	if (m_manager != nullptr)
	{
		m_manager->InvalidateComponentCache();
	}
}

void HEIN::Actor::BeginFrameTick(float deltaTime)
{
	if (!m_isActive) return;

	m_unscaledDeltaTime = deltaTime;
	if (m_hitstopTimer > 0.0f)
	{
		m_hitstopTimer -= deltaTime;
		if (m_hitstopTimer < 0.0f)
		{
			m_hitstopTimer = 0.0f;
		}
	}
	m_effectiveDeltaTime = deltaTime * GetEffectiveTimeScale();
}

void HEIN::Actor::UpdatePhase(TickPhase phase)
{
	if (!m_isActive) return;

	for (auto& comp : m_components)
	{
		if (comp && comp->GetTickPhase() == phase)
		{
			comp->Update(m_effectiveDeltaTime);
		}
	}
}

void HEIN::Actor::EvaluateAnimationPhase()
{
	if (!m_isActive) return;

	if (auto* animator = GetComponent<AnimatorComponent>())
	{
		animator->EvaluateAnimation(m_effectiveDeltaTime);
	}
}

void HEIN::Actor::LateUpdatePhase(TickPhase phase, float deltaTime)
{
	if (!m_isActive) return;

	for (auto& comp : m_components)
	{
		if (comp && comp->GetTickPhase() == phase)
		{
			comp->LateUpdate(deltaTime);
		}
	}
}

void HEIN::Actor::Update(float deltaTime)
{
	if (!m_isActive) return;

	// Run deterministic phases on single-actor ticks as well so behavior matches ActorManager::UpdateAll.
	BeginFrameTick(deltaTime);
	UpdatePhase(TickPhase::Intent);
	UpdatePhase(TickPhase::StateAndLoadout);
	UpdatePhase(TickPhase::Locomotion);
	EvaluateAnimationPhase();
	UpdatePhase(TickPhase::Default);
	UpdatePhase(TickPhase::PostPhysicsIK);
	UpdatePhase(TickPhase::Attachments);
}

void HEIN::Actor::UpdatePaused(float rawDeltaTime)
{
	if (!m_isActive) return;
	for (auto& comp : m_components)
	{
		if (comp && comp->TickWhilePaused())
		{
			comp->Update(rawDeltaTime);
		}
	}
}

void HEIN::Actor::LateUpdate(float deltaTime)
{
	if (!m_isActive) return;

	LateUpdatePhase(TickPhase::PostPhysicsIK, deltaTime);
	LateUpdatePhase(TickPhase::Animation, deltaTime);
	LateUpdatePhase(TickPhase::Attachments, deltaTime);
	LateUpdatePhase(TickPhase::Intent, deltaTime);
	LateUpdatePhase(TickPhase::StateAndLoadout, deltaTime);
	LateUpdatePhase(TickPhase::Locomotion, deltaTime);
	LateUpdatePhase(TickPhase::Default, deltaTime);
}



static DirectX::BoundingFrustum BuildCullingFrustum(
	const GameContext& gameContext,
	const DirectX::SimpleMath::Matrix& view,
	const DirectX::SimpleMath::Matrix& proj)
{
	DirectX::SimpleMath::Matrix cullingView = view;
	DirectX::SimpleMath::Matrix cullingProj = proj;

	// Use Main Game Camera's View and Proj for culling so debug/editor camera can observe Main Camera culling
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

	// DirectXTK SimpleMath produces Right-Handed matrices (rhcoords = true)
	DirectX::BoundingFrustum worldFrustum(cullingProj, true);
	const DirectX::SimpleMath::Matrix camWorld = (std::abs(cullingView.Determinant()) < 1e-6f)
		? DirectX::SimpleMath::Matrix::Identity
		: cullingView.Invert();

	worldFrustum.Transform(worldFrustum, camWorld);
	DirectX::XMVECTOR q = DirectX::XMLoadFloat4(&worldFrustum.Orientation);
	q = DirectX::XMQuaternionNormalize(q);
	DirectX::XMStoreFloat4(&worldFrustum.Orientation, q);
	return worldFrustum;
}

void HEIN::Actor::Draw(GameContext& gameContext, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj)
{
	if (!m_isVisible || !m_isActive) return;

	TransformComponent* transform = GetComponent<TransformComponent>();
	if (!transform) return;

	// Frustum Culling (Collision Shape Providers, or LightComponent if none attached)
	if (!HasWorldSpaceDynamicDraw() && gameContext.enableFrustumCulling && m_enableFrustumCulling)
	{
		ICollisionShapeProvider* firstProvider = GetComponent<ICollisionShapeProvider>();
		LightComponent* lightComp = GetComponent<LightComponent>();

		if (firstProvider != nullptr || lightComp != nullptr)
		{
			const DirectX::BoundingFrustum worldFrustum = BuildCullingFrustum(gameContext, view, proj);

			bool isVisible = false;
			if (firstProvider != nullptr)
			{
				ForEachComponent<ICollisionShapeProvider>([&](ICollisionShapeProvider* provider)
				{
					if (!isVisible && provider && provider->IntersectsAnyFrustum(worldFrustum))
					{
						isVisible = true;
					}
				});
			}
			else if (lightComp != nullptr)
			{
				isVisible = lightComp->IntersectsFrustum(worldFrustum);
			}

			// If actor bounds are outside the frustum, skip drawing all components of this actor
			if (!isVisible)
			{
				return;
			}
		}
	}

	DirectX::SimpleMath::Matrix world = transform->GetWorldMatrix();

	DrawComponents3D(gameContext, world, view, proj);
}

void Actor::DrawComponents3D(
	GameContext& gameContext,
	const DirectX::SimpleMath::Matrix& world,
	const DirectX::SimpleMath::Matrix& view,
	const DirectX::SimpleMath::Matrix& proj)
{
	for (auto& component : m_components)
	{
		if (!component->Is2D())
		{
			component->Draw(gameContext, world, view, proj);
		}
	}
}

void HEIN::Actor::DrawDepthOnly(GameContext& gameContext, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj)
{
	if (!m_isVisible || !m_isActive) return;

	TransformComponent* transform = GetComponent<TransformComponent>();
	if (!transform) return;

	// Frustum Culling
	if (gameContext.enableFrustumCulling && m_enableFrustumCulling)
	{
		if (GetComponent<ICollisionShapeProvider>() != nullptr)
		{
			const DirectX::BoundingFrustum worldFrustum = BuildCullingFrustum(gameContext, view, proj);

			bool isVisible = false;
			ForEachComponent<ICollisionShapeProvider>([&](ICollisionShapeProvider* provider)
			{
				if (!isVisible && provider && provider->IntersectsAnyFrustum(worldFrustum))
				{
					isVisible = true;
				}
			});
			if (!isVisible) return;
		}
	}

	DirectX::SimpleMath::Matrix world = transform->GetWorldMatrix();
	for (auto& component : m_components)
	{
		if (!component->Is2D())
		{
			component->DrawDepthOnly(gameContext, world, view, proj);
		}
	}
}

void HEIN::Actor::DrawTransparent(GameContext& gameContext, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj)
{
	if (!m_isVisible || !m_isActive) return;

	TransformComponent* transform = GetComponent<TransformComponent>();
	DirectX::SimpleMath::Matrix world = transform ? transform->GetWorldMatrix() : DirectX::SimpleMath::Matrix::Identity;

	for (auto& component : m_components)
	{
		if (!component->Is2D())
		{
			component->DrawTransparent(gameContext, world, view, proj);
		}
	}
}

void HEIN::Actor::Draw2D(GameContext& gameContext)
{
	if (!m_isVisible || !m_isActive || !gameContext.showUI) return;

	for (auto& component : m_components)
	{
		if (component->Is2D())
		{
			component->Draw2D(gameContext);
		}
	}
}

void HEIN::Actor::Start()
{
	// Initialize all attached components (index loop tolerates companion AddComponent calls)
	for (size_t i = 0; i < m_components.size(); ++i)
	{
		m_components[i]->Start();
	}
}

#if HEIN_WITH_EDITOR
void HEIN::Actor::DrawInspector(GameContext& gameContext)
{
	HEIN::IComponent* compToRemove = nullptr;

	ImGui::Checkbox("Frustum Culling", &m_enableFrustumCulling);
	ImGui::Separator();

	std::vector<HEIN::SkinnedModelComponent*> skinnedModels = GetComponents<HEIN::SkinnedModelComponent>();
	if (skinnedModels.size() > 1)
	{
		ImGui::Separator();
		ImGui::Text("Skinned Model Switcher (Key: M)");
		ImGui::Text("Active Model: [%d / %d]", m_activeSkinnedModelIndex + 1, static_cast<int>(skinnedModels.size()));
		if (ImGui::Button("Toggle Active Model"))
		{
			ToggleSkinnedModel();
		}
		ImGui::Separator();
	}

	for (auto& comp : m_components)
	{
		ImGui::PushID(comp.get());
		comp->OnInspectorGUI(gameContext);
		
		// it is important to prevent removing TransformComponent since the engine relies heavily on it being present.
		if (comp->GetComponentName() != "TransformComponent")
		{
			std::string removeBtn = "Remove " + comp->GetComponentName();
			if (ImGui::Button(removeBtn.c_str(), ImVec2(ImGui::GetContentRegionAvail().x, 0)))
			{
				compToRemove = comp.get();
			}
		}

		ImGui::Separator();
		ImGui::PopID();
	}

	if (compToRemove)
	{
		RemoveComponent(compToRemove);
	}
}
#endif

nlohmann::json HEIN::Actor::Serialize(ActorManager* manager)
{
	nlohmann::json actorData;

	actorData["Name"] = StringUtils::ToString(m_tag);
	actorData["ActorType"] = static_cast<int>(m_type);
	actorData["OwnerID"] = m_ownerID;
	actorData["IsVisible"] = m_isVisible;
	actorData["IsActive"] = m_isActive;
	actorData["EnableFrustumCulling"] = m_enableFrustumCulling;

	nlohmann::json componentArray = nlohmann::json::array();
	for (auto& compPtr : m_components)
	{
		HEIN::IComponent* comp = compPtr.get();
		std::string compName = comp->GetComponentName();

		if (compName != "Unknown")
		{
			nlohmann::json compData;
			compData["Type"] = compName;
			compData["Data"] = comp->Serialize();

			componentArray.push_back(compData);
		}
	}

	actorData["Components"] = componentArray;

	nlohmann::json childrenArray = nlohmann::json::array();
	if (manager != nullptr)
	{
		for (ActorID childID : m_childrensID)
		{
			Actor* child = manager->GetActor(childID);
			if (child != nullptr)
			{
				childrenArray.push_back(child->Serialize(manager));
			}
		}
	}
	actorData["Children"] = childrenArray;

	return actorData;
}

void HEIN::Actor::Deserialize(const nlohmann::json& actorData, ActorManager* manager)
{
	if (manager != nullptr)
	{
		m_manager = manager;
	}

	if (actorData.contains("Name"))
	{
		m_tag = StringUtils::ToWString(actorData["Name"].get<std::string>());
	}

	if (actorData.contains("ActorType"))
	{
		m_type = static_cast<ActorType>(actorData["ActorType"].get<int>());
	}

	if (actorData.contains("OwnerID"))
	{
		m_ownerID = actorData["OwnerID"].get<ActorID>();
	}

	if (actorData.contains("IsVisible"))
	{
		m_isVisible = actorData["IsVisible"].get<bool>();
	}

	if (actorData.contains("IsActive"))
	{
		m_isActive = actorData["IsActive"].get<bool>();
	}

	if (actorData.contains("EnableFrustumCulling"))
	{
		m_enableFrustumCulling = actorData["EnableFrustumCulling"].get<bool>();
	}

	if (actorData.contains("Components"))
	{
		std::vector<bool> matched(m_components.size(), false);
		for (const auto& compData : actorData["Components"])
		{
			std::string compType = compData["Type"];
			const std::string canonicalType = ComponentFactory::ResolveCanonicalName(compType);

			HEIN::IComponent* targetComp = nullptr;

			// Find first unmatched component of matching canonical type
			for (size_t i = 0; i < m_components.size(); ++i)
			{
				if (!matched[i] && m_components[i]->GetComponentName() == canonicalType)
				{
					targetComp = m_components[i].get();
					matched[i] = true;
					break;
				}
			}

			// Merge legacy aliased component blocks onto an already-attached canonical component without duplicating it
			if (targetComp == nullptr && canonicalType != compType)
			{
				for (size_t i = 0; i < m_components.size(); ++i)
				{
					if (m_components[i]->GetComponentName() == canonicalType)
					{
						targetComp = m_components[i].get();
						break;
					}
				}
			}

			if (targetComp != nullptr)
			{
				if (compData.contains("Data") && !compData["Data"].is_null())
				{
					targetComp->Deserialize(compData["Data"]);
				}
				else
				{
					targetComp->Deserialize(compData);
				}
			}
			else
			{
				HEIN::IComponent* newComp = ComponentFactory::CreateComponent(compType, this, manager);

				if (newComp != nullptr)
				{
					matched.push_back(true);
					if (compData.contains("Data") && !compData["Data"].is_null())
					{
						newComp->Deserialize(compData["Data"]);
					}
					else
					{
						newComp->Deserialize(compData);
					}
				}
			}
		}
	}

	if (manager != nullptr && actorData.contains("Children"))
	{
		for (const auto& childData : actorData["Children"])
		{
			std::wstring childTag = L"Unknown";
			if (childData.contains("Name"))
			{
				childTag = StringUtils::ToWString(childData["Name"].get<std::string>());
			}

			// Try to find the child if it already exists
			HEIN::Actor* childActor = manager->GetActorByName(childTag);
			if (childActor == nullptr)
			{
				childActor = manager->CreateActor(childTag);
				childActor->SetParent(GetID());
				AddChild(childActor->GetID());
			}
			
			childActor->Deserialize(childData, manager);
		}
	}
}

void HEIN::Actor::InitializeAfterDeserialize(GameContext& gameContext)
{
	for (auto& comp : m_components)
	{
		comp->InitializeAfterDeserialize(gameContext);
	}
}

void HEIN::Actor::RemapComponentActorReferences(const ActorRemapTable& remap)
{
	for (auto& comp : m_components)
	{
		if (comp)
		{
			comp->RemapActorReferences(remap);
		}
	}
}


HEIN::SkinnedModelComponent* HEIN::Actor::GetActiveSkinnedModel()
{
	std::vector<HEIN::SkinnedModelComponent*> models = GetComponents<HEIN::SkinnedModelComponent>();
	if (models.empty()) return nullptr;

	// Check if any model is explicitly marked visible
	for (size_t i = 0; i < models.size(); ++i)
	{
		if (models[i] && models[i]->IsVisible())
		{
			m_activeSkinnedModelIndex = static_cast<int>(i);
			return models[i];
		}
	}

	if (m_activeSkinnedModelIndex >= 0 && m_activeSkinnedModelIndex < static_cast<int>(models.size()))
	{
		return models[m_activeSkinnedModelIndex];
	}
	return models[0];
}

void HEIN::Actor::SetActiveSkinnedModelIndex(int index)
{
	std::vector<HEIN::SkinnedModelComponent*> models = GetComponents<HEIN::SkinnedModelComponent>();
	if (models.empty() || index < 0 || index >= static_cast<int>(models.size())) return;

	m_activeSkinnedModelIndex = index;
	for (int i = 0; i < static_cast<int>(models.size()); ++i)
	{
		if (models[i])
		{
			models[i]->SetVisible(i == index);
		}
	}
}

void HEIN::Actor::ToggleSkinnedModel()
{
	std::vector<HEIN::SkinnedModelComponent*> models = GetComponents<HEIN::SkinnedModelComponent>();
	if (models.empty()) return;

	if (models.size() == 1)
	{
		if (auto* animator = GetComponent<HEIN::AnimatorComponent>())
		{
			const bool current = animator->IsRootMotionEnabled();
			animator->SetEnableRootMotion(!current);
			char buf[128];
			sprintf_s(buf, "[ModelToggle] Single model: Root Motion toggled to %s\n", !current ? "ENABLED" : "DISABLED");
			OutputDebugStringA(buf);
		}
		return;
	}

	// Multiple models: toggle active model index and rebind AnimatorComponent to the visible rig.
	m_activeSkinnedModelIndex = (m_activeSkinnedModelIndex + 1) % static_cast<int>(models.size());
	for (int i = 0; i < static_cast<int>(models.size()); ++i)
	{
		if (models[i])
		{
			models[i]->SetVisible(i == m_activeSkinnedModelIndex);
		}
	}

	bool rootMotionEnabled = false;
	if (auto* animator = GetComponent<HEIN::AnimatorComponent>())
	{
		animator->NotifyModelChanged();
		rootMotionEnabled = animator->IsRootMotionEnabled();
	}

	char buf[128];
	sprintf_s(buf, "[ModelToggle] Switched to SkinnedModel [%d] (Root Motion: %s)\n",
		m_activeSkinnedModelIndex,
		rootMotionEnabled ? "ENABLED" : "DISABLED");
	OutputDebugStringA(buf);
}

bool HEIN::Actor::HasWorldSpaceDynamicDraw() const
{
	if (!m_isActive || !m_isVisible) return false;
	for (const auto& comp : m_components)
	{
		if (comp && comp->HasWorldSpaceDynamicDraw())
		{
			return true;
		}
	}
	return false;
}

template <>
HEIN::SkinnedModelComponent* HEIN::Actor::GetComponent<HEIN::SkinnedModelComponent>()
{
	return GetActiveSkinnedModel();
}


} // namespace HEIN
