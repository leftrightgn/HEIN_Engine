#include "pch.h"
#include "Components/SkeletalColliderComponent.h"
#include "Components/ColliderComponent/ColliderComponent.h"
#include "Common/IBonePoseProvider.h"
#include "Common/StringUtils.h"
#include "Assets/AssetRegistry.h"
#include "DebugingTools/DebugCollisionRenderer.h"
#include "DebugingTools/DebugUIManager.h"
#include "Entities/Actor.h"
#include "Entities/ActorManager.h"
#include "Framework/GameContext.h"
#if HEIN_WITH_EDITOR
#include "DebugingTools/EditorUtils.h"
#include "ImGui/imgui.h"
#include "ImGui/ImGuizmo.h"
#endif
#include <DirectXColors.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace HEIN
{
static const char* BoneBindModeToString(BoneBindMode mode) noexcept
{
	return (mode == BoneBindMode::SingleBone) ? "SingleBone" : "TwoBoneSpan";
}

static BoneBindMode StringToBoneBindMode(const std::string& str) noexcept
{
	return (str == "SingleBone") ? BoneBindMode::SingleBone : BoneBindMode::TwoBoneSpan;
}

static const char* BoneReferenceModeToString(BoneReferenceMode mode) noexcept
{
	return (mode == BoneReferenceMode::RawBoneName) ? "RawBoneName" : "Humanoid";
}

static BoneReferenceMode StringToBoneReferenceMode(const std::string& str) noexcept
{
	return (str == "RawBoneName") ? BoneReferenceMode::RawBoneName : BoneReferenceMode::Humanoid;
}

static const char* EntryShapeToString(ColliderShape shape) noexcept
{
	switch (shape)
	{
	case ColliderShape::Sphere: return "Sphere";
	case ColliderShape::OBB:    return "OBB";
	case ColliderShape::Capsule:
	default:                    return "Capsule";
	}
}

static ColliderShape StringToEntryShape(const std::string& str) noexcept
{
	if (str == "Sphere") return ColliderShape::Sphere;
	if (str == "OBB") return ColliderShape::OBB;
	return ColliderShape::Capsule;
}

static bool ResolveExistingPresetPath(const std::string& path, std::string& outResolved)
{
	if (path.empty()) return false;
	std::error_code ec;
	const std::string resolved = AssetRegistry::ResolvePath(path);
	if (!resolved.empty() && std::filesystem::exists(resolved, ec))
	{
		outResolved = resolved;
		return true;
	}
	if (std::filesystem::exists(path, ec))
	{
		outResolved = path;
		return true;
	}
	return false;
}

static std::string ResolveWritePresetPath(const std::string& path)
{
	return AssetRegistry::ResolveWritePath(path);
}

static void DrawCapsuleWireframe(
	DebugCollisionRenderer& renderer,
	const BoneColliderEntry& entry,
	const DirectX::SimpleMath::Color& color
)
{
	const DirectX::SimpleMath::Vector3& top = entry.worldCapsule.top;
	const DirectX::SimpleMath::Vector3& bottom = entry.worldCapsule.bottom;
	const DirectX::SimpleMath::Vector3& right = entry.worldRight;
	const DirectX::SimpleMath::Vector3& up = entry.worldUp;
	const DirectX::SimpleMath::Vector3& forward = entry.worldForward;
	const float radius = entry.effectiveRadius;
	const float height = entry.effectiveHeight;

	renderer.QueueLine(top + (right * radius), bottom + (right * radius), color);
	renderer.QueueLine(top - (right * radius), bottom - (right * radius), color);
	renderer.QueueLine(top + (forward * radius), bottom + (forward * radius), color);
	renderer.QueueLine(top - (forward * radius), bottom - (forward * radius), color);

	const int segments = 12;
	DirectX::SimpleMath::Vector3 prevTopRight = top + (right * radius);
	DirectX::SimpleMath::Vector3 prevTopForward = top + (forward * radius);
	DirectX::SimpleMath::Vector3 prevBottomRight = bottom + (right * radius);
	DirectX::SimpleMath::Vector3 prevBottomForward = bottom + (forward * radius);
	DirectX::SimpleMath::Vector3 prevTopRing = top + (right * radius);
	DirectX::SimpleMath::Vector3 prevBottomRing = bottom + (right * radius);

	for (int i = 1; i <= segments; ++i)
	{
		const float arcAngle = DirectX::XM_PI * (static_cast<float>(i) / segments);
		const float ringAngle = DirectX::XM_2PI * (static_cast<float>(i) / segments);
		const float cosArc = std::cos(arcAngle);
		const float sinArc = std::sin(arcAngle);
		const float cosRing = std::cos(ringAngle);
		const float sinRing = std::sin(ringAngle);

		const DirectX::SimpleMath::Vector3 nextTopRight =
			top + (right * cosArc * radius) + (up * sinArc * radius);
		renderer.QueueLine(prevTopRight, nextTopRight, color);
		prevTopRight = nextTopRight;

		const DirectX::SimpleMath::Vector3 nextTopForward =
			top + (forward * cosArc * radius) + (up * sinArc * radius);
		renderer.QueueLine(prevTopForward, nextTopForward, color);
		prevTopForward = nextTopForward;

		const DirectX::SimpleMath::Vector3 nextBottomRight =
			bottom + (right * cosArc * radius) - (up * sinArc * radius);
		renderer.QueueLine(prevBottomRight, nextBottomRight, color);
		prevBottomRight = nextBottomRight;

		const DirectX::SimpleMath::Vector3 nextBottomForward =
			bottom + (forward * cosArc * radius) - (up * sinArc * radius);
		renderer.QueueLine(prevBottomForward, nextBottomForward, color);
		prevBottomForward = nextBottomForward;

		const DirectX::SimpleMath::Vector3 nextTopRing =
			top + (right * cosRing * radius) + (forward * sinRing * radius);
		renderer.QueueLine(prevTopRing, nextTopRing, color);
		prevTopRing = nextTopRing;

		const DirectX::SimpleMath::Vector3 nextBottomRing =
			bottom + (right * cosRing * radius) + (forward * sinRing * radius);
		renderer.QueueLine(prevBottomRing, nextBottomRing, color);
		prevBottomRing = nextBottomRing;
	}

	const float ringSpacing = 2.0f;
	const int numExtraRings = static_cast<int>(height / ringSpacing);
	if (numExtraRings > 0)
	{
		const float stepSize = height / (numExtraRings + 1);
		for (int r = 1; r <= numExtraRings; ++r)
		{
			const DirectX::SimpleMath::Vector3 ringCenter = bottom + (up * (stepSize * r));
			DirectX::SimpleMath::Vector3 prevPoint = ringCenter + (right * radius);
			for (int seg = 1; seg <= segments; ++seg)
			{
				const float ringAngle = DirectX::XM_2PI * (static_cast<float>(seg) / segments);
				const DirectX::SimpleMath::Vector3 nextPoint =
					ringCenter + (right * std::cos(ringAngle) * radius) + (forward * std::sin(ringAngle) * radius);
				renderer.QueueLine(prevPoint, nextPoint, color);
				prevPoint = nextPoint;
			}
		}
	}
}

static nlohmann::json SerializeEntryJson(const BoneColliderEntry& entry)
{
	nlohmann::json item;
	item["Tag"] = StringUtils::ToString(entry.tag);
	item["BindMode"] = BoneBindModeToString(entry.bindMode);
	item["RefMode"] = BoneReferenceModeToString(entry.refMode);
	item["HumanoidBoneA"] = SkeletonProfile::BoneToString(entry.humanoidBoneA);
	item["HumanoidBoneB"] = SkeletonProfile::BoneToString(entry.humanoidBoneB);
	item["BoneAName"] = StringUtils::ToString(entry.boneAName);
	item["BoneBName"] = StringUtils::ToString(entry.boneBName);
	item["Shape"] = EntryShapeToString(entry.shape);
	item["Radius"] = entry.radius;
	item["Height"] = entry.height;
	item["SpanHeightScale"] = entry.spanHeightScale;
	item["Extents"] = { entry.extents.x, entry.extents.y, entry.extents.z };
	item["LocalOffset"] = { entry.localOffset.x, entry.localOffset.y, entry.localOffset.z };
	item["LocalRotationEuler"] = { entry.localRotationEuler.x, entry.localRotationEuler.y, entry.localRotationEuler.z };
	item["Enabled"] = entry.enabled;
	item["IsTrigger"] = entry.isTrigger;
	item["Layer"] = entry.layer;
	item["Mask"] = entry.mask;
	if (!entry.contactAudio.cue.empty())
	{
		item["ContactSoundCue"] = entry.contactAudio.cue;
		item["ContactSoundLayerMask"] = entry.contactAudio.layerMask;
		item["ContactSoundCooldown"] = entry.contactAudio.cooldown;
		item["RequireMovementForContactSound"] = entry.contactAudio.requireOwnerMovement;
	}
	return item;
}

static BoneColliderEntry DeserializeEntryJson(const nlohmann::json& item)
{
	BoneColliderEntry entry;
	if (item.contains("Tag") && item["Tag"].is_string())
	{
		entry.tag = StringUtils::ToWString(item["Tag"].get<std::string>());
	}
	if (item.contains("BindMode") && item["BindMode"].is_string())
	{
		entry.bindMode = StringToBoneBindMode(item["BindMode"].get<std::string>());
	}
	if (item.contains("RefMode") && item["RefMode"].is_string())
	{
		entry.refMode = StringToBoneReferenceMode(item["RefMode"].get<std::string>());
	}
	if (item.contains("HumanoidBoneA") && item["HumanoidBoneA"].is_string())
	{
		SkeletonProfile::TryParseBoneName(item["HumanoidBoneA"].get<std::string>(), entry.humanoidBoneA);
	}
	if (item.contains("HumanoidBoneB") && item["HumanoidBoneB"].is_string())
	{
		SkeletonProfile::TryParseBoneName(item["HumanoidBoneB"].get<std::string>(), entry.humanoidBoneB);
	}
	if (item.contains("BoneAName") && item["BoneAName"].is_string())
	{
		entry.boneAName = StringUtils::ToWString(item["BoneAName"].get<std::string>());
	}
	if (item.contains("BoneBName") && item["BoneBName"].is_string())
	{
		entry.boneBName = StringUtils::ToWString(item["BoneBName"].get<std::string>());
	}
	if (item.contains("Shape") && item["Shape"].is_string())
	{
		entry.shape = StringToEntryShape(item["Shape"].get<std::string>());
	}
	entry.radius = item.value("Radius", 1.0f);
	entry.height = item.value("Height", 1.0f);
	entry.spanHeightScale = item.value("SpanHeightScale", 1.0f);
	if (item.contains("Extents") && item["Extents"].is_array() && item["Extents"].size() == 3)
	{
		entry.extents = DirectX::SimpleMath::Vector3(
			item["Extents"][0].get<float>(),
			item["Extents"][1].get<float>(),
			item["Extents"][2].get<float>()
		);
	}
	if (item.contains("LocalOffset") && item["LocalOffset"].is_array() && item["LocalOffset"].size() == 3)
	{
		entry.localOffset = DirectX::SimpleMath::Vector3(
			item["LocalOffset"][0].get<float>(),
			item["LocalOffset"][1].get<float>(),
			item["LocalOffset"][2].get<float>()
		);
	}
	if (item.contains("LocalRotationEuler") && item["LocalRotationEuler"].is_array() && item["LocalRotationEuler"].size() == 3)
	{
		entry.localRotationEuler = DirectX::SimpleMath::Vector3(
			item["LocalRotationEuler"][0].get<float>(),
			item["LocalRotationEuler"][1].get<float>(),
			item["LocalRotationEuler"][2].get<float>()
		);
	}
	entry.localRotation = DirectX::SimpleMath::Quaternion::CreateFromYawPitchRoll(
		entry.localRotationEuler.y,
		entry.localRotationEuler.x,
		entry.localRotationEuler.z
	);
	entry.localRotation.Normalize();
	entry.enabled = item.value("Enabled", true);
	entry.isTrigger = item.value("IsTrigger", true);
	entry.layer = item.value("Layer", CollisionLayer::Layer_Default);
	entry.mask = item.value("Mask", CollisionLayer::Layer_All);
	if (item.contains("ContactSoundCue") && item["ContactSoundCue"].is_string())
	{
		entry.contactAudio.cue = item["ContactSoundCue"].get<std::string>();
	}
	if (item.contains("ContactSoundLayerMask") && item["ContactSoundLayerMask"].is_number_unsigned())
	{
		entry.contactAudio.layerMask = item["ContactSoundLayerMask"].get<uint32_t>();
	}
	if (item.contains("ContactSoundCooldown") && item["ContactSoundCooldown"].is_number())
	{
		entry.contactAudio.cooldown = item["ContactSoundCooldown"].get<float>();
	}
	if (item.contains("RequireMovementForContactSound") && item["RequireMovementForContactSound"].is_boolean())
	{
		entry.contactAudio.requireOwnerMovement = item["RequireMovementForContactSound"].get<bool>();
	}
	return entry;
}

SkeletalColliderComponent::SkeletalColliderComponent(Actor* owner)
	: IComponent(owner)
{
}

const IBonePoseProvider* SkeletalColliderComponent::FindOwnerPoseProvider() const
{
	if (!m_owner) return nullptr;
	const IBonePoseProvider* fallback = nullptr;
	const IBonePoseProvider* active = nullptr;
	m_owner->ForEachComponent<IBonePoseProvider>([&](IBonePoseProvider* provider)
	{
		if (!provider) return;
		if (!fallback) fallback = provider;
		if (!active && provider->IsPoseProviderActive())
		{
			active = provider;
		}
	});
	return active ? active : fallback;
}

void SkeletalColliderComponent::SyncEntryEulerToQuaternion(BoneColliderEntry& entry)
{
	entry.localRotation = DirectX::SimpleMath::Quaternion::CreateFromYawPitchRoll(
		entry.localRotationEuler.y,
		entry.localRotationEuler.x,
		entry.localRotationEuler.z
	);
	entry.localRotation.Normalize();
}

void SkeletalColliderComponent::Draw(
	GameContext& gameContext,
	const DirectX::SimpleMath::Matrix& /*world*/,
	const DirectX::SimpleMath::Matrix& /*view*/,
	const DirectX::SimpleMath::Matrix& /*proj*/
)
{
	if (!gameContext.showColliders || gameContext.debugCollisionRenderer == nullptr) return;

	ColliderDebugVisualState ownerOverride = ColliderDebugVisualState::Active;
	const bool hasOwnerOverride = ColliderComponent::ResolveOwnerDebugVisualState(GetOwner(), ownerOverride);

	for (size_t i = 0; i < m_entries.size(); ++i)
	{
		const BoneColliderEntry& entry = m_entries[i];
		if (!entry.worldValid) continue;

		const bool effectiveEnabled = entry.enabled && (!entry.runtimeModifier.hasOverride || entry.runtimeModifier.enabled);
		ColliderDebugVisualState state = ColliderDebugVisualState::Active;
		if (!effectiveEnabled || (hasOwnerOverride && ownerOverride == ColliderDebugVisualState::Disabled))
		{
			state = ColliderDebugVisualState::Disabled;
		}
		else if (hasOwnerOverride && ownerOverride == ColliderDebugVisualState::Invincible)
		{
			state = ColliderDebugVisualState::Invincible;
		}
		else if (entry.isCollidingThisFrame)
		{
			state = ColliderDebugVisualState::Colliding;
		}
		else if (entry.isTrigger)
		{
			state = ColliderDebugVisualState::Trigger;
		}

		bool isSelected = false;
#if HEIN_WITH_EDITOR
		isSelected = (HEIN::g_ActiveGizmoTarget == this && static_cast<int>(i) == m_selectedEntryIndex);
#endif
		const DirectX::SimpleMath::Color debugColor = gameContext.debugCollisionRenderer->ResolveColliderColor(state, isSelected);

		if (entry.shape == ColliderShape::Sphere)
		{
			gameContext.debugCollisionRenderer->QueueSphere(
				DirectX::BoundingSphere(entry.worldSphere.center, entry.worldSphere.radius),
				debugColor
			);
		}
		else if (entry.shape == ColliderShape::OBB)
		{
			gameContext.debugCollisionRenderer->QueueOBB(entry.worldOBB.box, debugColor);
		}
		else
		{
			DrawCapsuleWireframe(*gameContext.debugCollisionRenderer, entry, debugColor);
		}
	}
}

void SkeletalColliderComponent::ResetFrameCollisionFlags()
{
	for (BoneColliderEntry& entry : m_entries)
	{
		entry.isCollidingThisFrame = false;
	}
}

void SkeletalColliderComponent::CollectCollisionShapes(
	bool isStaticActorBase,
	float deltaTime,
	std::vector<CollisionShapeView>& outShapes
)
{
	Actor* owner = GetOwner();
	if (!owner) return;

	for (BoneColliderEntry& entry : m_entries)
	{
		const bool effectiveEnabled = entry.enabled && (!entry.runtimeModifier.hasOverride || entry.runtimeModifier.enabled);
		if (!effectiveEnabled || !entry.worldValid) continue;

		entry.contactAudio.Tick(deltaTime);

		CollisionShapeView view;
		view.owner = owner;
		view.sourceComponent = nullptr;
		view.contactAudio = &entry.contactAudio;
		view.colliderTag = &entry.tag;
		view.shape = entry.shape;
		view.layer = entry.layer;
		view.mask = entry.mask;
		view.isTrigger = entry.isTrigger;
		view.isStaticNonTrigger = !entry.isTrigger && isStaticActorBase;
		view.hasFiniteBounds = true;
		view.worldBounds = entry.worldBounds;
		view.minX = entry.worldBounds.Center.x - entry.worldBounds.Extents.x;
		view.maxX = entry.worldBounds.Center.x + entry.worldBounds.Extents.x;
		view.collidingFlag = &entry.isCollidingThisFrame;
		if (entry.shape == ColliderShape::Sphere)
		{
			view.sphere = entry.worldSphere;
		}
		else if (entry.shape == ColliderShape::OBB)
		{
			view.obb = entry.worldOBB;
		}
		else
		{
			view.capsule = entry.worldCapsule;
		}
		outShapes.push_back(view);
	}
}

bool SkeletalColliderComponent::IntersectsAnyFrustum(const DirectX::BoundingFrustum& frustum) const
{
	if (m_entries.empty()) return true;
	bool anyValid = false;
	for (const BoneColliderEntry& entry : m_entries)
	{
		if (!entry.worldValid) continue;
		anyValid = true;
		DirectX::BoundingBox padded = entry.worldBounds;
		padded.Extents.x *= 1.3f;
		padded.Extents.y *= 1.3f;
		padded.Extents.z *= 1.3f;
		if (frustum.Intersects(padded))
		{
			return true;
		}
	}
	return !anyValid;
}

void SkeletalColliderComponent::CollectColliderTags(std::vector<std::string>& outTags) const
{
	for (const BoneColliderEntry& entry : m_entries)
	{
		if (!entry.tag.empty())
		{
			outTags.push_back(StringUtils::ToString(entry.tag));
		}
	}
}

bool SkeletalColliderComponent::TryGetBaseCapsuleMetrics(
	const std::wstring& tag,
	float& outHeight,
	float& outRadius
) const
{
	if (tag.empty()) return false;
	for (const BoneColliderEntry& entry : m_entries)
	{
		if (entry.tag == tag && entry.shape == ColliderShape::Capsule)
		{
			outHeight = entry.height;
			outRadius = entry.radius;
			return true;
		}
	}
	return false;
}

bool SkeletalColliderComponent::ApplyRuntimeModifierByTag(const std::wstring& tag, const ColliderRuntimeModifier& mod)
{
	if (tag.empty()) return false;
	bool matchedAny = false;
	for (BoneColliderEntry& entry : m_entries)
	{
		if (entry.tag == tag)
		{
			entry.runtimeModifier = mod;
			entry.runtimeModifier.hasOverride = true;
			matchedAny = true;
		}
	}
	return matchedAny;
}

void SkeletalColliderComponent::ClearRuntimeModifiers()
{
	for (BoneColliderEntry& entry : m_entries)
	{
		entry.runtimeModifier = {};
	}
}

void SkeletalColliderComponent::PopulateHumanoidPreset(
	uint32_t layer,
	uint32_t mask,
	bool isTrigger,
	bool upperBodyOnly
)
{
	m_entries.clear();
	m_defaultLayer = layer;
	m_defaultMask = mask;
	m_defaultIsTrigger = isTrigger;

	auto addSingle = [&](const wchar_t* tag, HumanoidBone bone, float radius, float height)
	{
		BoneColliderEntry e;
		e.tag = tag;
		e.bindMode = BoneBindMode::SingleBone;
		e.refMode = BoneReferenceMode::Humanoid;
		e.humanoidBoneA = bone;
		e.shape = ColliderShape::Capsule;
		e.radius = radius;
		e.height = height;
		e.layer = layer;
		e.mask = mask;
		e.isTrigger = isTrigger;
		m_entries.push_back(e);
	};

	auto addSpan = [&](const wchar_t* tag, HumanoidBone boneA, HumanoidBone boneB, float radius)
	{
		BoneColliderEntry e;
		e.tag = tag;
		e.bindMode = BoneBindMode::TwoBoneSpan;
		e.refMode = BoneReferenceMode::Humanoid;
		e.humanoidBoneA = boneA;
		e.humanoidBoneB = boneB;
		e.shape = ColliderShape::Capsule;
		e.radius = radius;
		e.layer = layer;
		e.mask = mask;
		e.isTrigger = isTrigger;
		m_entries.push_back(e);
	};

	addSingle(L"HeadCollider", HumanoidBone::Head, 1.5f, 1.0f);
	addSpan(L"BodyCollider", HumanoidBone::Spine2, HumanoidBone::Hips, 2.0f);
	addSpan(L"RarmCollider", HumanoidBone::RightArm, HumanoidBone::RightForeArm, 1.0f);
	addSpan(L"RforearmCollider", HumanoidBone::RightForeArm, HumanoidBone::RightHand, 0.6f);
	addSpan(L"LarmCollider", HumanoidBone::LeftArm, HumanoidBone::LeftForeArm, 1.0f);
	addSpan(L"LforearmCollider", HumanoidBone::LeftForeArm, HumanoidBone::LeftHand, 0.6f);

	if (!upperBodyOnly)
	{
		addSpan(L"RupLegCollider", HumanoidBone::RightUpLeg, HumanoidBone::RightLeg, 1.0f);
		addSpan(L"RLegCollider", HumanoidBone::RightLeg, HumanoidBone::RightFoot, 0.7f);
		addSpan(L"LupLegCollider", HumanoidBone::LeftUpLeg, HumanoidBone::LeftLeg, 1.0f);
		addSpan(L"LLegCollider", HumanoidBone::LeftLeg, HumanoidBone::LeftFoot, 0.7f);
	}

	m_selectedEntryIndex = 0;
	m_boneCacheDirty = true;
}

bool SkeletalColliderComponent::SaveRigPresetToFile(const std::string& path) const
{
	if (path.empty()) return false;
	const std::string resolvedPath = ResolveWritePresetPath(path);
	std::error_code ec;
	const std::filesystem::path fsPath(resolvedPath);
	if (fsPath.has_parent_path())
	{
		std::filesystem::create_directories(fsPath.parent_path(), ec);
	}

	nlohmann::json root;
	root["DefaultLayer"] = m_defaultLayer;
	root["DefaultMask"] = m_defaultMask;
	root["DefaultIsTrigger"] = m_defaultIsTrigger;
	nlohmann::json entriesJson = nlohmann::json::array();
	for (const BoneColliderEntry& entry : m_entries)
	{
		entriesJson.push_back(SerializeEntryJson(entry));
	}
	root["Entries"] = entriesJson;

	std::ofstream outFile(resolvedPath);
	if (!outFile.is_open()) return false;
	outFile << root.dump(2);
	return true;
}

bool SkeletalColliderComponent::LoadRigPresetFromFile(const std::string& path)
{
	std::string resolvedPath;
	if (!ResolveExistingPresetPath(path, resolvedPath)) return false;

	std::ifstream inFile(resolvedPath);
	if (!inFile.is_open()) return false;

	try
	{
		nlohmann::json root;
		inFile >> root;
		if (root.contains("DefaultLayer")) m_defaultLayer = root["DefaultLayer"].get<uint32_t>();
		if (root.contains("DefaultMask")) m_defaultMask = root["DefaultMask"].get<uint32_t>();
		if (root.contains("DefaultIsTrigger")) m_defaultIsTrigger = root["DefaultIsTrigger"].get<bool>();
		if (root.contains("Entries") && root["Entries"].is_array())
		{
			m_entries.clear();
			for (const auto& item : root["Entries"])
			{
				m_entries.push_back(DeserializeEntryJson(item));
			}
		}
		m_selectedEntryIndex = 0;
		m_boneCacheDirty = true;
		return true;
	}
	catch (...)
	{
		return false;
	}
}

nlohmann::json SkeletalColliderComponent::Serialize()
{
	nlohmann::json data = IComponent::Serialize();
	data["RigPresetPath"] = m_rigPresetPath;
	data["DefaultLayer"] = m_defaultLayer;
	data["DefaultMask"] = m_defaultMask;
	data["DefaultIsTrigger"] = m_defaultIsTrigger;

	nlohmann::json entriesJson = nlohmann::json::array();
	for (const BoneColliderEntry& entry : m_entries)
	{
		entriesJson.push_back(SerializeEntryJson(entry));
	}
	data["Entries"] = entriesJson;
	return data;
}

void SkeletalColliderComponent::Deserialize(const nlohmann::json& data)
{
	IComponent::Deserialize(data);
	if (data.contains("RigPresetPath") && data["RigPresetPath"].is_string())
	{
		m_rigPresetPath = data["RigPresetPath"].get<std::string>();
	}
	if (data.contains("DefaultLayer")) m_defaultLayer = data["DefaultLayer"].get<uint32_t>();
	if (data.contains("DefaultMask")) m_defaultMask = data["DefaultMask"].get<uint32_t>();
	if (data.contains("DefaultIsTrigger")) m_defaultIsTrigger = data["DefaultIsTrigger"].get<bool>();

	if (data.contains("Entries") && data["Entries"].is_array())
	{
		m_entries.clear();
		for (const auto& item : data["Entries"])
		{
			m_entries.push_back(DeserializeEntryJson(item));
		}
	}
	else if (!m_rigPresetPath.empty())
	{
		LoadRigPresetFromFile(m_rigPresetPath);
	}

	m_selectedEntryIndex = 0;
	m_boneCacheDirty = true;
}

#if HEIN_WITH_EDITOR
static void DrawLayerCombo(const char* label, uint32_t& inOutLayer)
{
	static constexpr const char* kLayerNames[] = {
		"Default (1)",
		"Environment (2)",
		"Player (4)",
		"Enemy (8)",
		"PlayerWeapon (16)",
		"EnemyWeapon (32)",
		"Ground (64)",
		"Wall (128)"
	};
	static constexpr uint32_t kLayerValues[] = {
		CollisionLayer::Layer_Default,
		CollisionLayer::Layer_Environment,
		CollisionLayer::Layer_Player,
		CollisionLayer::Layer_Enemy,
		CollisionLayer::Layer_PlayerWeapon,
		CollisionLayer::Layer_EnemyWeapon,
		CollisionLayer::Layer_Ground,
		CollisionLayer::Layer_Wall
	};
	int currentIdx = 0;
	for (int i = 0; i < 8; ++i)
	{
		if (inOutLayer == kLayerValues[i])
		{
			currentIdx = i;
			break;
		}
	}
	if (ImGui::Combo(label, &currentIdx, kLayerNames, 8))
	{
		inOutLayer = kLayerValues[currentIdx];
	}
}

static void DrawMaskSettings(const char* treeLabel, uint32_t& inOutMask)
{
	if (!ImGui::TreeNode(treeLabel)) return;

	auto drawMaskBit = [&](const char* name, uint32_t bit)
	{
		bool enabled = (inOutMask & bit) != 0;
		if (ImGui::Checkbox(name, &enabled))
		{
			if (enabled) inOutMask |= bit;
			else inOutMask &= ~bit;
		}
	};
	drawMaskBit("Collide with Default", CollisionLayer::Layer_Default);
	drawMaskBit("Collide with Environment", CollisionLayer::Layer_Environment);
	drawMaskBit("Collide with Player", CollisionLayer::Layer_Player);
	drawMaskBit("Collide with Enemy", CollisionLayer::Layer_Enemy);
	drawMaskBit("Collide with PlayerWeapon", CollisionLayer::Layer_PlayerWeapon);
	drawMaskBit("Collide with EnemyWeapon", CollisionLayer::Layer_EnemyWeapon);
	drawMaskBit("Collide with Ground", CollisionLayer::Layer_Ground);
	drawMaskBit("Collide with Wall", CollisionLayer::Layer_Wall);

	if (ImGui::Button("Collide With All")) inOutMask = CollisionLayer::Layer_All;
	ImGui::TreePop();
}

static bool DrawBoneSelector(
	const char* label,
	BoneReferenceMode refMode,
	HumanoidBone& inOutHumanoid,
	std::wstring& inOutRawName,
	const IBonePoseProvider* poseProvider
)
{
	bool changed = false;
	if (refMode == BoneReferenceMode::Humanoid)
	{
		size_t count = 0;
		const SkeletonProfile::BoneNameEntry* table = SkeletonProfile::GetBoneTable(count);
		const char* preview = SkeletonProfile::BoneToString(inOutHumanoid);
		if (ImGui::BeginCombo(label, preview))
		{
			for (size_t i = 0; i < count; ++i)
			{
				const bool isSelected = (table[i].bone == inOutHumanoid);
				if (ImGui::Selectable(table[i].name, isSelected))
				{
					inOutHumanoid = table[i].bone;
					changed = true;
				}
				if (isSelected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		return changed;
	}

	const std::string currentStr = StringUtils::ToString(inOutRawName);
	if (poseProvider != nullptr && poseProvider->GetPoseBoneCount() > 0)
	{
		const size_t boneCount = poseProvider->GetPoseBoneCount();
		if (ImGui::BeginCombo(label, currentStr.empty() ? "<Select Bone>" : currentStr.c_str()))
		{
			for (size_t i = 0; i < boneCount; ++i)
			{
				const std::string boneName = poseProvider->GetPoseBoneName(static_cast<int>(i));
				const bool isSelected = (boneName == currentStr);
				ImGui::PushID(static_cast<int>(i));
				if (ImGui::Selectable(boneName.c_str(), isSelected))
				{
					inOutRawName = StringUtils::ToWString(boneName);
					changed = true;
				}
				if (isSelected) ImGui::SetItemDefaultFocus();
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		return changed;
	}

	char rawBuf[256] = {};
	strncpy_s(rawBuf, currentStr.c_str(), sizeof(rawBuf) - 1);
	if (ImGui::InputText(label, rawBuf, sizeof(rawBuf)))
	{
		inOutRawName = StringUtils::ToWString(rawBuf);
		changed = true;
	}
	return changed;
}

void SkeletalColliderComponent::OnInspectorGUI(GameContext& gameContext)
{
	ImGui::PushID(this);

	int activeCount = 0;
	for (const BoneColliderEntry& entry : m_entries)
	{
		if (entry.enabled) ++activeCount;
	}

	char headerLabel[96];
	sprintf_s(headerLabel, "Skeletal Collider Rig [%d / %d Active]###SkeletalColliderRig",
		activeCount, static_cast<int>(m_entries.size()));

	if (ImGui::CollapsingHeader(headerLabel))
	{
		const IBonePoseProvider* poseProvider = FindOwnerPoseProvider();

		// Preset generation and entry creation bar
		static int s_presetType = 0;
		const char* presetItems[] = { "Humanoid Full Body (10 Bones)", "Humanoid Upper Body (6 Bones)" };
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.62f);
		ImGui::Combo("##RigPresetCombo", &s_presetType, presetItems, 2);
		ImGui::SameLine();
		if (ImGui::Button("Generate"))
		{
			PopulateHumanoidPreset(m_defaultLayer, m_defaultMask, m_defaultIsTrigger, s_presetType == 1);
		}

		if (ImGui::Button("+ Add Entry"))
		{
			BoneColliderEntry newEntry;
			char defaultTag[64];
			sprintf_s(defaultTag, "BoneCollider_%d", static_cast<int>(m_entries.size()));
			newEntry.tag = StringUtils::ToWString(defaultTag);
			newEntry.layer = m_defaultLayer;
			newEntry.mask = m_defaultMask;
			newEntry.isTrigger = m_defaultIsTrigger;
			m_entries.push_back(newEntry);
			m_selectedEntryIndex = static_cast<int>(m_entries.size()) - 1;
			m_boneCacheDirty = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Clear") && !m_entries.empty())
		{
			m_entries.clear();
			m_selectedEntryIndex = 0;
			m_boneCacheDirty = true;
		}

		// Shared defaults and preset file controls
		if (ImGui::TreeNode("Rig Defaults & Preset File"))
		{
			char pathBuf[260] = {};
			strncpy_s(pathBuf, m_rigPresetPath.c_str(), sizeof(pathBuf) - 1);
			if (ImGui::InputText("Rig JSON Path", pathBuf, sizeof(pathBuf)))
			{
				m_rigPresetPath = pathBuf;
			}
			if (ImGui::Button("Browse##RigFile"))
			{
				HWND hwnd = gameContext.deviceResources.GetWindow();
				const std::wstring chosen = EditorUtils::OpenFileDialog(L"JSON Files (*.json)\0*.json\0All Files\0*.*\0", hwnd);
				if (!chosen.empty())
				{
					m_rigPresetPath = StringUtils::ToString(EditorUtils::MakeRelativePath(chosen));
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Load Rig") && !m_rigPresetPath.empty())
			{
				LoadRigPresetFromFile(m_rigPresetPath);
			}
			ImGui::SameLine();
			if (ImGui::Button("Save Rig") && !m_rigPresetPath.empty())
			{
				SaveRigPresetToFile(m_rigPresetPath);
			}

			DrawLayerCombo("Default Layer", m_defaultLayer);
			ImGui::Checkbox("Default Is Trigger", &m_defaultIsTrigger);
			DrawMaskSettings("Default Collision Mask", m_defaultMask);
			if (ImGui::Button("Apply Defaults to All Entries"))
			{
				for (BoneColliderEntry& entry : m_entries)
				{
					entry.layer = m_defaultLayer;
					entry.mask = m_defaultMask;
					entry.isTrigger = m_defaultIsTrigger;
				}
			}
			ImGui::TreePop();
		}

		if (!m_entries.empty())
		{
			m_selectedEntryIndex = std::clamp(m_selectedEntryIndex, 0, static_cast<int>(m_entries.size()) - 1);

			// Compact scrollable master list so other actor components never scroll off-screen
			if (ImGui::BeginChild("BoneColliderList", ImVec2(0.0f, 140.0f), true))
			{
				int removeIdx = -1;
				for (int i = 0; i < static_cast<int>(m_entries.size()); ++i)
				{
					BoneColliderEntry& entry = m_entries[i];
					ImGui::PushID(i);

					ImGui::Checkbox("##Enabled", &entry.enabled);
					ImGui::SameLine();

					std::string boneSummary;
					if (entry.refMode == BoneReferenceMode::Humanoid)
					{
						boneSummary = SkeletonProfile::BoneToString(entry.humanoidBoneA);
						if (entry.bindMode == BoneBindMode::TwoBoneSpan)
						{
							boneSummary += " -> ";
							boneSummary += SkeletonProfile::BoneToString(entry.humanoidBoneB);
						}
					}
					else
					{
						boneSummary = StringUtils::ToString(entry.boneAName);
						if (entry.bindMode == BoneBindMode::TwoBoneSpan)
						{
							boneSummary += " -> ";
							boneSummary += StringUtils::ToString(entry.boneBName);
						}
					}

					const std::string tagStr = entry.tag.empty() ? "<Unnamed>" : StringUtils::ToString(entry.tag);
					char rowLabel[192];
					sprintf_s(rowLabel, "%s [%s]%s##Row",
						tagStr.c_str(),
						boneSummary.c_str(),
						entry.worldValid ? "" : " (Unresolved)");

					const bool isSelected = (i == m_selectedEntryIndex);
					const float rowWidth = std::max(40.0f, ImGui::GetContentRegionAvail().x - 28.0f);
					if (ImGui::Selectable(rowLabel, isSelected, 0, ImVec2(rowWidth, 0.0f)))
					{
						m_selectedEntryIndex = i;
					}
					ImGui::SameLine();
					if (ImGui::SmallButton("X"))
					{
						removeIdx = i;
					}

					ImGui::PopID();
				}

				if (removeIdx >= 0 && removeIdx < static_cast<int>(m_entries.size()))
				{
					m_entries.erase(m_entries.begin() + removeIdx);
					if (m_entries.empty())
					{
						m_selectedEntryIndex = 0;
					}
					else
					{
						m_selectedEntryIndex = std::clamp(m_selectedEntryIndex, 0, static_cast<int>(m_entries.size()) - 1);
					}
				}
			}
			ImGui::EndChild();

			// Render a single detail panel for the currently selected bone entry
			if (!m_entries.empty())
			{
				m_selectedEntryIndex = std::clamp(m_selectedEntryIndex, 0, static_cast<int>(m_entries.size()) - 1);
				BoneColliderEntry& sel = m_entries[m_selectedEntryIndex];
				ImGui::PushID(m_selectedEntryIndex);

				const bool gizmoActive = (HEIN::g_ActiveGizmoTarget == this);
				if (ImGui::RadioButton("Edit Selected Entry with Gizmo", gizmoActive))
				{
					HEIN::g_ActiveGizmoTarget = this;
				}

				char tagBuf[128] = {};
				const std::string tagStr = StringUtils::ToString(sel.tag);
				strncpy_s(tagBuf, tagStr.c_str(), sizeof(tagBuf) - 1);
				if (ImGui::InputText("Collider Tag", tagBuf, sizeof(tagBuf)))
				{
					sel.tag = StringUtils::ToWString(tagBuf);
				}

				int bindIdx = static_cast<int>(sel.bindMode);
				const char* bindItems[] = { "Single Bone", "Two-Bone Span" };
				if (ImGui::Combo("Bind Mode", &bindIdx, bindItems, 2))
				{
					sel.bindMode = static_cast<BoneBindMode>(bindIdx);
					m_boneCacheDirty = true;
				}

				int refIdx = static_cast<int>(sel.refMode);
				const char* refItems[] = { "Humanoid Profile", "Raw Bone Name" };
				if (ImGui::Combo("Bone Reference", &refIdx, refItems, 2))
				{
					sel.refMode = static_cast<BoneReferenceMode>(refIdx);
					m_boneCacheDirty = true;
				}

				const char* boneALabel = (sel.bindMode == BoneBindMode::SingleBone) ? "Target Bone" : "Bone A";
				if (DrawBoneSelector(boneALabel, sel.refMode, sel.humanoidBoneA, sel.boneAName, poseProvider))
				{
					m_boneCacheDirty = true;
				}
				if (sel.bindMode == BoneBindMode::TwoBoneSpan)
				{
					if (DrawBoneSelector("Bone B", sel.refMode, sel.humanoidBoneB, sel.boneBName, poseProvider))
					{
						m_boneCacheDirty = true;
					}
				}

				int shapeIdx = 0;
				if (sel.shape == ColliderShape::Sphere) shapeIdx = 1;
				else if (sel.shape == ColliderShape::OBB) shapeIdx = 2;
				const char* shapeItems[] = { "Capsule", "Sphere", "OBB" };
				if (ImGui::Combo("Shape", &shapeIdx, shapeItems, 3))
				{
					if (shapeIdx == 1) sel.shape = ColliderShape::Sphere;
					else if (shapeIdx == 2) sel.shape = ColliderShape::OBB;
					else sel.shape = ColliderShape::Capsule;
				}

				if (sel.shape == ColliderShape::Capsule)
				{
					ImGui::DragFloat("Radius", &sel.radius, 0.05f, 0.05f, 50.0f);
					if (sel.bindMode == BoneBindMode::SingleBone)
					{
						ImGui::DragFloat("Height", &sel.height, 0.05f, 0.05f, 50.0f);
					}
					else
					{
						ImGui::DragFloat("Span Height Scale", &sel.spanHeightScale, 0.02f, 0.1f, 3.0f);
					}
				}
				else if (sel.shape == ColliderShape::Sphere)
				{
					ImGui::DragFloat("Radius", &sel.radius, 0.05f, 0.05f, 50.0f);
				}
				else
				{
					ImGui::DragFloat3("Extents", &sel.extents.x, 0.05f, 0.05f, 50.0f);
				}

				ImGui::DragFloat3("Local Offset", &sel.localOffset.x, 0.05f);
				DirectX::SimpleMath::Vector3 degRot(
					DirectX::XMConvertToDegrees(sel.localRotationEuler.x),
					DirectX::XMConvertToDegrees(sel.localRotationEuler.y),
					DirectX::XMConvertToDegrees(sel.localRotationEuler.z)
				);
				if (ImGui::DragFloat3("Local Rotation", &degRot.x, 0.5f))
				{
					sel.localRotationEuler.x = DirectX::XMConvertToRadians(degRot.x);
					sel.localRotationEuler.y = DirectX::XMConvertToRadians(degRot.y);
					sel.localRotationEuler.z = DirectX::XMConvertToRadians(degRot.z);
					SyncEntryEulerToQuaternion(sel);
				}

				ImGui::Checkbox("Enabled", &sel.enabled);
				ImGui::SameLine();
				ImGui::Checkbox("Is Trigger", &sel.isTrigger);
				DrawLayerCombo("Collision Layer", sel.layer);
				DrawMaskSettings("Collision Mask", sel.mask);

				if (ImGui::TreeNode("Contact Audio Settings"))
				{
					char cueBuf[256] = {};
					strncpy_s(cueBuf, sel.contactAudio.cue.c_str(), sizeof(cueBuf) - 1);
					if (ImGui::InputText("Contact Sound Cue", cueBuf, sizeof(cueBuf)))
					{
						sel.contactAudio.cue = cueBuf;
					}
					ImGui::DragFloat("Contact Cooldown (s)", &sel.contactAudio.cooldown, 0.01f, 0.0f, 5.0f);
					ImGui::Checkbox("Require Owner Movement", &sel.contactAudio.requireOwnerMovement);

					auto drawContactMaskBit = [&](const char* name, uint32_t bit)
					{
						bool enabled = (sel.contactAudio.layerMask & bit) != 0;
						if (ImGui::Checkbox(name, &enabled))
						{
							if (enabled) sel.contactAudio.layerMask |= bit;
							else sel.contactAudio.layerMask &= ~bit;
						}
					};
					drawContactMaskBit("Sound on Default", CollisionLayer::Layer_Default);
					drawContactMaskBit("Sound on Environment", CollisionLayer::Layer_Environment);
					drawContactMaskBit("Sound on Ground", CollisionLayer::Layer_Ground);
					drawContactMaskBit("Sound on Wall", CollisionLayer::Layer_Wall);
					drawContactMaskBit("Sound on Player", CollisionLayer::Layer_Player);
					drawContactMaskBit("Sound on Enemy", CollisionLayer::Layer_Enemy);
					ImGui::TreePop();
				}

				ImGui::PopID();
			}
		}
		else
		{
			ImGui::TextDisabled("No bone colliders configured. Use Generate or + Add Entry.");
		}
	}

	ImGui::PopID();
}

void SkeletalColliderComponent::DrawGizmo(
	const DirectX::SimpleMath::Matrix& view,
	const DirectX::SimpleMath::Matrix& proj,
	int operation,
	int mode
)
{
	if (m_selectedEntryIndex < 0 || m_selectedEntryIndex >= static_cast<int>(m_entries.size())) return;
	BoneColliderEntry& entry = m_entries[m_selectedEntryIndex];
	if (!entry.worldValid) return;

	ImGuizmo::SetOrthographic(false);
	float vpX = 0.0f, vpY = 0.0f, vpW = 1280.0f, vpH = 720.0f;
	HEIN::DebugUIManager::GetActiveViewportRect(vpX, vpY, vpW, vpH);
	ImGuizmo::SetRect(vpX, vpY, vpW, vpH);
	ImGuizmo::SetGizmoSizeClipSpace(0.2f);

	DirectX::SimpleMath::Matrix worldMat = entry.worldMatrix;
	const bool isPerspective = (std::abs(proj.m[3][3]) < 1e-4f);
	if (isPerspective)
	{
		const DirectX::SimpleMath::Vector3 worldPos = worldMat.Translation();
		const DirectX::SimpleMath::Vector4 clipPos = DirectX::SimpleMath::Vector4::Transform(
			DirectX::SimpleMath::Vector4(worldPos.x, worldPos.y, worldPos.z, 1.0f),
			view * proj
		);
		if (clipPos.w <= 0.1f && !ImGuizmo::IsUsing()) return;
	}

	ImGuizmo::Manipulate(
		reinterpret_cast<const float*>(&view.m[0][0]),
		reinterpret_cast<const float*>(&proj.m[0][0]),
		static_cast<ImGuizmo::OPERATION>(operation),
		static_cast<ImGuizmo::MODE>(mode),
		reinterpret_cast<float*>(&worldMat.m[0][0])
	);

	if (ImGuizmo::IsUsing())
	{
		DirectX::SimpleMath::Matrix localOffset = worldMat * entry.boneBasisMatrix.Invert();
		DirectX::SimpleMath::Vector3 scale, localPos;
		DirectX::SimpleMath::Quaternion localRot;
		if (localOffset.Decompose(scale, localRot, localPos))
		{
			localRot.Normalize();
			entry.localOffset = localPos;

			DirectX::SimpleMath::Vector3 euler;
			const float sinp = std::clamp(2.0f * (localRot.w * localRot.x + localRot.y * localRot.z), -1.0f, 1.0f);
			euler.x = std::asin(sinp);
			const float siny = 2.0f * (localRot.w * localRot.y - localRot.z * localRot.x);
			const float cosy = 1.0f - 2.0f * (localRot.x * localRot.x + localRot.y * localRot.y);
			euler.y = std::atan2(siny, cosy);
			const float sinr = 2.0f * (localRot.w * localRot.z - localRot.x * localRot.y);
			const float cosr = 1.0f - 2.0f * (localRot.x * localRot.x + localRot.z * localRot.z);
			euler.z = std::atan2(sinr, cosr);

			entry.localRotationEuler = euler;
			SyncEntryEulerToQuaternion(entry);
		}
	}
}
#else
void SkeletalColliderComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
void SkeletalColliderComponent::DrawGizmo(
	const DirectX::SimpleMath::Matrix& /*view*/,
	const DirectX::SimpleMath::Matrix& /*proj*/,
	int /*operation*/,
	int /*mode*/
)
{
}
#endif
}
