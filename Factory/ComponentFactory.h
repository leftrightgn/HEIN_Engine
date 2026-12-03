#pragma once
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Camera/CameraController.h"
#include "Components/AnimatorComponent.h"
#include "Components/ColliderComponent/AABBColliderComponent.h"
#include "Components/ColliderComponent/CapsuleColliderComponent.h"
#include "Components/ColliderComponent/MeshColliderComponent.h"
#include "Components/ColliderComponent/OBBColliderComponent.h"
#include "Components/ColliderComponent/SphereColliderComponent.h"
#include "Components/ColliderComponent/TerrainColliderComponent.h"
#include "Components/DamageDealerComponent.h"
#include "Components/FogComponent.h"
#include "Components/FoliageComponent.h"
#include "Components/GaugeComponent.h"
#include "Components/HealthComponent.h"
#include "Components/LightComponent.h"
#include "Components/ProceduralAnimationComponent.h"
#include "Components/RigidBodyComponent.h"
#include "Components/SkeletalColliderComponent.h"
#include "Components/SkinnedModelComponent.h"
#include "Components/SlidingDoorComponent.h"
#include "Components/SocketAttachmentComponent.h"
#include "Components/SocketComponent.h"
#include "Components/StaticModelComponent.h"
#include "Components/TerrainComponent.h"
#include "Components/TransformComponent.h"
#include "Components/UIButtonComponent.h"
#include "Components/UIComponent.h"
#include "Components/ParticleComponent.h"
#include "Components/SoundComponent.h"
#include "Components/PostProcessVolumeComponent.h"
#include "Components/FactionComponent.h"
#include <algorithm>
#include <functional>
#include <string>
#include <unordered_map>

namespace HEIN
{
	/**
	 * @class ComponentFactory
	 * @brief Reflection and dynamic loading registry for the component system.
	 * 
	 * The ComponentFactory enables data-driven architecture by providing a string-to-component 
	 * mapping mechanism. Since C++ lacks native reflection, this factory acts as a central registry 
	 * where each component type registers a lambda creator function (CreatorFunc).
	 * 
	 * This design is the backbone of the Serialization and Level Editor Pipeline. When a scene graph
	 * is saved to AutoSave.json via nlohmann::json, component types are serialized as string identifiers.
	 * During deserialization, CreateComponent() evaluates the JSON string and dynamically instantiates 
	 * the corresponding IComponent derived class. This allows levels, actors, and their behaviours 
	 * to be completely data-defined and hot-loaded at runtime.
	 */
	class ComponentFactory
	{
	private:

		// Maps component string identifiers (e.g., "TransformComponent") to instantiation lambdas.
		// Ensures components can be dynamically attached to an Actor during JSON deserialization.
		using CreatorFunc = std::function<HEIN::IComponent*(HEIN::Actor*, HEIN::ActorManager*)>;
		
		inline static std::unordered_map<std::string, CreatorFunc> m_creators;
		inline static std::unordered_map<std::string, CreatorFunc> m_legacyCreators;
		inline static std::unordered_map<std::string, std::string> m_aliases;

	public:

		static void RegisterAlias(const std::string& oldName, const std::string& targetName)
		{
			if (!oldName.empty() && !targetName.empty())
			{
				m_aliases[oldName] = targetName;
			}
		}

		// Registers a backwards-compatible loader for retired component names without listing them in the Editor menu.
		static void RegisterLegacyCreator(const std::string& oldName, CreatorFunc creator)
		{
			if (!oldName.empty() && creator)
			{
				m_legacyCreators[oldName] = std::move(creator);
			}
		}

		template <typename T>
		static void RegisterComponent(const std::string& name)
		{
			m_creators[name] = [](HEIN::Actor* owner, [[maybe_unused]] HEIN::ActorManager* manager) -> HEIN::IComponent* {
				if constexpr (std::is_constructible_v<T, HEIN::Actor*, HEIN::ActorManager*>)
				{
					return owner->AddComponent<T>(manager);
				}
				else
				{
					return owner->AddComponent<T>();
				}
			};
		}

		static std::string ResolveCanonicalName(const std::string& name)
		{
			if (m_creators.empty()) Initialize();
			auto aliasIt = m_aliases.find(name);
			return (aliasIt != m_aliases.end()) ? aliasIt->second : name;
		}

		static HEIN::IComponent* CreateComponent(const std::string& name, HEIN::Actor* owner, HEIN::ActorManager* manager = nullptr)
		{
			if (m_creators.empty()) Initialize();
			auto legacyIt = m_legacyCreators.find(name);
			if (legacyIt != m_legacyCreators.end())
			{
				return legacyIt->second(owner, manager);
			}
			const std::string resolvedName = ResolveCanonicalName(name);
			auto it = m_creators.find(resolvedName);
			if (it != m_creators.end())
			{
				return it->second(owner, manager);
			}
			return nullptr;
		}

		static std::vector<std::string> GetRegisteredComponentNames()
		{
			if (m_creators.empty()) Initialize();
			std::vector<std::string> names;
			names.reserve(m_creators.size());
			for (const auto& pair : m_creators)
			{
				names.push_back(pair.first);
			}
			std::sort(names.begin(), names.end());
			return names;
		}

		static void Initialize()
		{
			RegisterComponent<TransformComponent>("TransformComponent");
			RegisterComponent<DamageDealerComponent>("DamageDealerComponent");
			RegisterComponent<HealthComponent>("HealthComponent");
			RegisterComponent<RigidBodyComponent>("RigidBodyComponent");
			RegisterComponent<SkeletalColliderComponent>("SkeletalColliderComponent");
			RegisterComponent<SkinnedModelComponent>("SkinnedModelComponent");
			RegisterComponent<AnimatorComponent>("AnimatorComponent");
			RegisterComponent<StaticModelComponent>("StaticModelComponent");
			RegisterComponent<SocketComponent>("SocketComponent");
			RegisterComponent<SocketAttachmentComponent>("SocketAttachmentComponent");
			RegisterComponent<CameraController>("CameraController");
			RegisterComponent<AABBColliderComponent>("AABBColliderComponent");
			RegisterComponent<CapsuleColliderComponent>("CapsuleColliderComponent");
			RegisterComponent<MeshColliderComponent>("MeshColliderComponent");
			RegisterComponent<OBBColliderComponent>("OBBColliderComponent");
			RegisterComponent<SphereColliderComponent>("SphereColliderComponent");
			RegisterComponent<UIButtonComponent>("UIButtonComponent");
			RegisterComponent<UIComponent>("UIComponent");
			RegisterComponent<TerrainComponent>("TerrainComponent");
			RegisterComponent<TerrainColliderComponent>("TerrainColliderComponent");
			RegisterComponent<LightComponent>("LightComponent");
			RegisterComponent<SlidingDoorComponent>("SlidingDoorComponent");
			RegisterComponent<ProceduralAnimationComponent>("ProceduralAnimationComponent");
			RegisterComponent<FogComponent>("FogComponent");
			RegisterComponent<FoliageComponent>("FoliageComponent");
			RegisterComponent<GaugeComponent>("GaugeComponent");
			RegisterComponent<ParticleComponent>("ParticleComponent");
			RegisterComponent<SoundComponent>("SoundComponent");
			RegisterComponent<PostProcessVolumeComponent>("PostProcessVolumeComponent");
			RegisterComponent<FactionComponent>("FactionComponent");
			RegisterAlias("TargetTrackingComponent", "FactionComponent");
		}
	};
}
