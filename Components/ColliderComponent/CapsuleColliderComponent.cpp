#include "pch.h"
#include "CapsuleColliderComponent.h"
#include "DebugingTools/DebugUIManager.h"
#include "Framework/GameContext.h"
#include <DirectXColors.h>


namespace HEIN
{
HEIN::CapsuleColliderComponent::CapsuleColliderComponent(Actor* owner)
	: ColliderComponent(owner, ColliderShape::Capsule)
	, m_radius(0.5f)
	, m_height(1.0f)
{
}

void HEIN::CapsuleColliderComponent::Initialize(float radius, float height)
{
	m_radius = radius;
	m_height = height;
}

void HEIN::CapsuleColliderComponent::Start()
{
	ColliderComponent::Start();
	SyncColliderState();
}

void HEIN::CapsuleColliderComponent::SyncColliderState()
{
	DirectX::SimpleMath::Matrix worldMatrix = CalculateWorldMatrix();

	DirectX::SimpleMath::Vector3 center = worldMatrix.Translation();

	m_worldupDir = DirectX::SimpleMath::Vector3(worldMatrix._21, worldMatrix._22, worldMatrix._23);
	float upLengthSq = m_worldupDir.LengthSquared();
	if (upLengthSq > 0.0001f)
	{
		float upLen = std::sqrt(upLengthSq);
		m_worldupDir /= upLen;
	}

	m_worldrightDir = DirectX::SimpleMath::Vector3(worldMatrix._11, worldMatrix._12, worldMatrix._13);
	float rightLengthSq = m_worldrightDir.LengthSquared();
	if (rightLengthSq > 0.0001f)
	{
		float rightLen = std::sqrt(rightLengthSq);
		m_worldrightDir /= rightLen;
	}

	m_worldforwardDir = DirectX::SimpleMath::Vector3(worldMatrix._31, worldMatrix._32, worldMatrix._33);
	float forwardLengthSq = m_worldforwardDir.LengthSquared();
	if (forwardLengthSq > 0.0001f)
	{
		float forwardLen = std::sqrt(forwardLengthSq);
		m_worldforwardDir /= forwardLen;
	}

	const float effectiveHeight = GetEffectiveHeight();
	m_worldTopCenter = center + (m_worldupDir * (effectiveHeight * 0.5f));

	m_worldBottomCenter = center - (m_worldupDir * (effectiveHeight * 0.5f));
}

void HEIN::CapsuleColliderComponent::Draw(
	GameContext& gameContext, 
	const DirectX::SimpleMath::Matrix& /*world*/,
	const DirectX::SimpleMath::Matrix& /*view*/,
	const DirectX::SimpleMath::Matrix& /*proj*/
)
{
	if (!gameContext.showColliders || gameContext.debugCollisionRenderer == nullptr) return;

	SyncColliderState();

	const float effectiveRadius = GetEffectiveRadius();
	const float effectiveHeight = GetEffectiveHeight();
	const bool effectiveEnabled = m_isEnabled && (!m_runtimeModifier.hasOverride || m_runtimeModifier.enabled);
	DirectX::SimpleMath::Color debugColor = effectiveEnabled
		? DirectX::SimpleMath::Color(DirectX::Colors::Red)
		: DirectX::SimpleMath::Color(DirectX::Colors::Gray);
	if (m_isCollidingThisFrame)
	{
		debugColor = DirectX::Colors::Yellow;
	}

	gameContext.debugCollisionRenderer->QueueLine(
		m_worldTopCenter + (m_worldrightDir * effectiveRadius),
		m_worldBottomCenter + (m_worldrightDir * effectiveRadius),
		debugColor
	);
	gameContext.debugCollisionRenderer->QueueLine(
		m_worldTopCenter - (m_worldrightDir * effectiveRadius),
		m_worldBottomCenter - (m_worldrightDir * effectiveRadius),
		debugColor
	);
	gameContext.debugCollisionRenderer->QueueLine(
		m_worldTopCenter + (m_worldforwardDir * effectiveRadius),
		m_worldBottomCenter + (m_worldforwardDir * effectiveRadius),
		debugColor
	);
	gameContext.debugCollisionRenderer->QueueLine(
		m_worldTopCenter - (m_worldforwardDir * effectiveRadius),
		m_worldBottomCenter - (m_worldforwardDir * effectiveRadius),
		debugColor
	);

	// DRAW THE DOMES AND RINGS USING SINE WAVES ---
	const int segments = 16;

	// Starting points for the arcs
	DirectX::SimpleMath::Vector3 prevTopRight = m_worldTopCenter + (m_worldrightDir * effectiveRadius);
	DirectX::SimpleMath::Vector3 prevTopForward = m_worldTopCenter + (m_worldforwardDir * effectiveRadius);

	DirectX::SimpleMath::Vector3 prevBottomRight = m_worldBottomCenter + (m_worldrightDir * effectiveRadius);
	DirectX::SimpleMath::Vector3 prevBottomForward = m_worldBottomCenter + (m_worldforwardDir * effectiveRadius);

	DirectX::SimpleMath::Vector3 prevTopRing = m_worldTopCenter + (m_worldrightDir * effectiveRadius);
	DirectX::SimpleMath::Vector3 prevBottomRing = m_worldBottomCenter + (m_worldrightDir * effectiveRadius);

	for (int i = 1; i <= segments; i++)
	{
		// Calculate the angles 
		float arcAngle = (DirectX::XM_PI) * ((float)i / segments); // 0 to 180 degrees (for the over-the-top arcs)
		float ringAngle = (DirectX::XM_2PI) * ((float)i / segments); // 0 to 360 degrees (for the flat rings)

		float cosArc = cos(arcAngle);
		float sinArc = sin(arcAngle);

		float cosRing = cos(ringAngle);
		float sinRing = sin(ringAngle);

		// TOP DOME (Uses +upDir)
		DirectX::SimpleMath::Vector3 nextTopRight =
			m_worldTopCenter + (m_worldrightDir * cosArc * effectiveRadius) + (m_worldupDir * sinArc * effectiveRadius);
		gameContext.debugCollisionRenderer->QueueLine(prevTopRight, nextTopRight, debugColor);
		prevTopRight = nextTopRight;

		DirectX::SimpleMath::Vector3 nextTopForward =
			m_worldTopCenter + (m_worldforwardDir * cosArc * effectiveRadius) + (m_worldupDir * sinArc * effectiveRadius);
		gameContext.debugCollisionRenderer->QueueLine(prevTopForward, nextTopForward, debugColor);
		prevTopForward = nextTopForward;

		// BOTTOM BOWL (Uses -upDir) 
		DirectX::SimpleMath::Vector3 nextBottomRight =
			m_worldBottomCenter + (m_worldrightDir * cosArc * effectiveRadius) - (m_worldupDir * sinArc * effectiveRadius);
		gameContext.debugCollisionRenderer->QueueLine(prevBottomRight, nextBottomRight, debugColor);
		prevBottomRight = nextBottomRight;

		DirectX::SimpleMath::Vector3 nextBottomForward =
			m_worldBottomCenter + (m_worldforwardDir * cosArc * effectiveRadius) - (m_worldupDir * sinArc * effectiveRadius);
		gameContext.debugCollisionRenderer->QueueLine(prevBottomForward, nextBottomForward, debugColor);
		prevBottomForward = nextBottomForward;

		// HORIZONTAL RINGS (The "Seams" connecting the domes to the cylinder)
		DirectX::SimpleMath::Vector3 nextTopRing =
			m_worldTopCenter + (m_worldrightDir * cosRing * effectiveRadius) + (m_worldforwardDir * sinRing * effectiveRadius);
		gameContext.debugCollisionRenderer->QueueLine(prevTopRing, nextTopRing, debugColor);
		prevTopRing = nextTopRing;

		DirectX::SimpleMath::Vector3 nextBottomRing =
			m_worldBottomCenter + (m_worldrightDir * cosRing * effectiveRadius) + (m_worldforwardDir * sinRing * effectiveRadius);
		gameContext.debugCollisionRenderer->QueueLine(prevBottomRing, nextBottomRing, debugColor);
		prevBottomRing = nextBottomRing;
	}

	float ringSpacing = 2.0f;

	int numExtraRings = static_cast<int>(effectiveHeight / ringSpacing);

	if (numExtraRings > 0)
	{
		// Calculate the exact distance between rings
		float stepSize = effectiveHeight / (numExtraRings + 1);

		for (int r = 1; r <= numExtraRings; r++)
		{
			DirectX::SimpleMath::Vector3 ringCenter =
				m_worldBottomCenter + (m_worldupDir * (stepSize * r));

			DirectX::SimpleMath::Vector3 prevRingPoint =
				ringCenter + (m_worldrightDir * effectiveRadius);

			for (int seg = 1; seg <= segments; seg++)
			{
				float ringAngle = (DirectX::XM_2PI) * ((float)seg / segments);

				float cosRing = cos(ringAngle);
				float sinRing = sin(ringAngle);

				DirectX::SimpleMath::Vector3 nextRingPoint = ringCenter +
					(m_worldrightDir * cosRing * effectiveRadius) +
					(m_worldforwardDir * sinRing * effectiveRadius);

				gameContext.debugCollisionRenderer->QueueLine(prevRingPoint, nextRingPoint, debugColor);
				prevRingPoint = nextRingPoint;
			}
		}
	}
}

nlohmann::json HEIN::CapsuleColliderComponent::Serialize()
{
    nlohmann::json data = ColliderComponent::Serialize();
    data["Radius"] = m_radius;
    data["Height"] = m_height;
    return data;
}

void HEIN::CapsuleColliderComponent::Deserialize(const nlohmann::json& data)
{
    ColliderComponent::Deserialize(data);
    if (data.contains("Radius")) m_radius = data["Radius"];
    if (data.contains("Height")) m_height = data["Height"];
}
#if HEIN_WITH_EDITOR

void HEIN::CapsuleColliderComponent::OnInspectorGUI(GameContext& gameContext)
{
    ColliderComponent::OnInspectorGUI(gameContext);
    if (ImGui::CollapsingHeader("Capsule Properties", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::DragFloat("Radius", &m_radius, 0.05f);
        ImGui::DragFloat("Height", &m_height, 0.05f);
    }
}
#else
void HEIN::CapsuleColliderComponent::OnInspectorGUI(GameContext& /*gameContext*/) {}
#endif

bool HEIN::CapsuleColliderComponent::IntersectsFrustum(const DirectX::BoundingFrustum& frustum) const
{
    const float effectiveRadius = GetEffectiveRadius();
    DirectX::SimpleMath::Vector3 minPt = DirectX::SimpleMath::Vector3::Min(m_worldTopCenter, m_worldBottomCenter) - DirectX::SimpleMath::Vector3(effectiveRadius, effectiveRadius, effectiveRadius);
    DirectX::SimpleMath::Vector3 maxPt = DirectX::SimpleMath::Vector3::Max(m_worldTopCenter, m_worldBottomCenter) + DirectX::SimpleMath::Vector3(effectiveRadius, effectiveRadius, effectiveRadius);
    DirectX::BoundingBox box;
    box.Center = (minPt + maxPt) * 0.5f;
    box.Extents = (maxPt - minPt) * 0.5f;
    // Add 30% padding so weapons and animation reaches are never culled
    box.Extents.x *= 1.3f;
    box.Extents.y *= 1.3f;
    box.Extents.z *= 1.3f;
    return frustum.Intersects(box);
}


} // namespace HEIN
