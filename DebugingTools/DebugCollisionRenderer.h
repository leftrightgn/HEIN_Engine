#pragma once
#include <vector>
#include "SimpleMath.h"
#include "CommonStates.h"
#include "Effects.h"
#include "GeometricPrimitive.h"
#include "PrimitiveBatch.h"
#include "VertexTypes.h"
namespace HEIN
{
	// Semantic runtime state for collider debug wireframes (purely component-driven, zero actor/state hardcoding).
	enum class ColliderDebugVisualState
	{
		Active = 0,
		Disabled = 1,
		Invincible = 2,
		Trigger = 3,
		Colliding = 4
	};

	// Configurable color palette for Editor collider visualization across all collider shapes.
	struct ColliderDebugPalette
	{
		DirectX::SimpleMath::Color activeColor = DirectX::SimpleMath::Color(1.0f, 0.15f, 0.15f, 1.0f);
		DirectX::SimpleMath::Color disabledColor = DirectX::SimpleMath::Color(0.22f, 0.48f, 0.96f, 1.0f);
		DirectX::SimpleMath::Color invincibleColor = DirectX::SimpleMath::Color(0.15f, 0.92f, 1.0f, 1.0f);
		DirectX::SimpleMath::Color triggerColor = DirectX::SimpleMath::Color(1.0f, 0.62f, 0.12f, 1.0f);
		DirectX::SimpleMath::Color collidingColor = DirectX::SimpleMath::Color(1.0f, 0.94f, 0.15f, 1.0f);
		DirectX::SimpleMath::Color selectedColor = DirectX::SimpleMath::Color(0.15f, 0.96f, 0.52f, 1.0f);
	};

	class DebugCollisionRenderer
	{
	private:
		static const uint32_t DISPLAY_COLLISION_MAX = 200;

		bool m_modelActive;
		bool m_lineActive;
		uint32_t m_collisionMax;

		struct SphereData
		{
			DirectX::SimpleMath::Vector3 center;

			float radius;
			DirectX::SimpleMath::Color lineColor;

			constexpr SphereData(
				const DirectX::SimpleMath::Vector3& center,
				float radius,
				DirectX::SimpleMath::Color lineColor) noexcept
				: center(center), radius(radius), lineColor(lineColor) {
			}
		};

		struct AABBData
		{
			DirectX::SimpleMath::Vector3 center;

			DirectX::SimpleMath::Vector3 extents;
			DirectX::SimpleMath::Color lineColor;

			constexpr AABBData(
				const DirectX::SimpleMath::Vector3& center,
				const DirectX::SimpleMath::Vector3& extents,
				DirectX::SimpleMath::Color lineColor)noexcept
				: center(center), extents(extents), lineColor(lineColor) {
			}
		};
		struct OBBData
		{
			DirectX::SimpleMath::Vector3 center;

			DirectX::SimpleMath::Vector3 extents;
			DirectX::SimpleMath::Quaternion rotate;
			DirectX::SimpleMath::Color lineColor;

			constexpr OBBData(
				const DirectX::SimpleMath::Vector3& center,
				const DirectX::SimpleMath::Vector3& extents,
				const DirectX::SimpleMath::Quaternion& rotate,
				DirectX::SimpleMath::Color lineColor)noexcept
				: center(center), extents(extents), rotate(rotate), lineColor(lineColor) {}
		};

		struct MeshData
		{
			ID3D11Buffer* vertexBuffer;
			ID3D11Buffer* indexBuffer;
			UINT indexCount;
			DirectX::SimpleMath::Matrix world;
			DirectX::SimpleMath::Color lineColor;

			constexpr MeshData(
				ID3D11Buffer* vb,
				ID3D11Buffer* ib,
				UINT indexCount,
				const DirectX::SimpleMath::Matrix& world,
				DirectX::SimpleMath::Color lineColor) noexcept
				: vertexBuffer(vb), indexBuffer(ib), indexCount(indexCount), world(world), lineColor(lineColor) {}
		};

		struct LineSegmentData
		{
			DirectX::SimpleMath::Vector3 a;
			DirectX::SimpleMath::Vector3 b;
			DirectX::SimpleMath::Color lineColor;

			constexpr LineSegmentData(
				const DirectX::SimpleMath::Vector3& a,
				const DirectX::SimpleMath::Vector3& b,
				DirectX::SimpleMath::Color lineColor) noexcept
				: a(a), b(b), lineColor(lineColor) {}
		};

		std::vector<SphereData> m_spheres;
		std::vector<AABBData> m_aabb;
		std::vector<OBBData> m_obb;
		std::vector<MeshData> m_meshes;
		std::vector<LineSegmentData> m_lineSegments;
	    std::unique_ptr<DirectX::GeometricPrimitive> m_modelSphere;
		std::unique_ptr<DirectX::GeometricPrimitive> m_modelBox;
		std::unique_ptr<DirectX::NormalMapEffect> m_modelEffect;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> m_modelInputLayout;
		std::unique_ptr<DirectX::BasicEffect> m_meshEffect;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> m_meshInputLayout;
		std::unique_ptr<DirectX::PrimitiveBatch<DirectX::VertexPosition>> m_meshBatch;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_instancedVB;
		std::unique_ptr<DirectX::PrimitiveBatch<DirectX::VertexPositionColor>> m_primitiveBatch;
		std::unique_ptr<DirectX::BasicEffect> m_lineEffect;
		Microsoft::WRL::ComPtr<ID3D11InputLayout> m_lineInputLayout;

		ID3D11Device* m_device = nullptr;
		ID3D11DeviceContext* m_context = nullptr;
		bool m_gpuInitialized = false;
		ColliderDebugPalette m_debugPalette;

    private:
		void EnsureResourcesCreated();

		void DrawSolidShapes(
			ID3D11DeviceContext* context,
			const DirectX::CommonStates& states,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			DirectX::FXMVECTOR color
		);

		void DrawWireFrames(
			ID3D11DeviceContext* context,
			const DirectX::CommonStates& states,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			DirectX::FXMVECTOR color
		);

    public:

		DebugCollisionRenderer(
			bool modelActive = false,
			bool lineActive = true,
			uint32_t collisionMax = DISPLAY_COLLISION_MAX
		);

		void Initialize(ID3D11Device* device,
			ID3D11DeviceContext* context);

		void RenderAndFlush(
			ID3D11DeviceContext* context,
			const DirectX::CommonStates& states,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj,
			DirectX::FXMVECTOR baseColor = DirectX::Colors::White,
			DirectX::FXMVECTOR lineColor = DirectX::XMVECTORF32{ 0.0f, 0.0f, 0.0f, 0.0f },
			float alpha = 0.5f
		);

		void Clear();
		void ReleaseDebugMemory();
		void ReleaseGPUResources();

		void QueueSphere(
			DirectX::BoundingSphere sphere,
			DirectX::FXMVECTOR lineColor = DirectX::XMVECTORF32{ 0.0f, 0.0f, 0.0f, 0.0f }
		)
		{
			DirectX::XMFLOAT3 center = sphere.Center;
			m_spheres.push_back(SphereData(center, sphere.Radius, lineColor));
		}

		void QueueAABB(
			DirectX::BoundingBox box,
			DirectX::FXMVECTOR lineColor = DirectX::XMVECTORF32{ 0.0f, 0.0f, 0.0f, 0.0f }
		)
		{
			m_aabb.push_back(AABBData(box.Center, box.Extents, lineColor));
		}

		void QueueOBB(
			DirectX::BoundingOrientedBox obb,
			DirectX::FXMVECTOR lineColor = DirectX::XMVECTORF32{ 0.0f, 0.0f, 0.0f, 0.0f }
		)
		{
			m_obb.push_back(OBBData(obb.Center, obb.Extents, DirectX::SimpleMath::Quaternion(obb.Orientation), lineColor));
		}

		void QueueMesh(
			ID3D11Buffer* vertexBuffer,
			ID3D11Buffer* indexBuffer,
			UINT indexCount,
			const DirectX::SimpleMath::Matrix& world,
			DirectX::FXMVECTOR lineColor = DirectX::XMVECTORF32{ 0.0f, 0.0f, 0.0f, 0.0f }
		)
		{
			if (!vertexBuffer || !indexBuffer || indexCount == 0) return;
			m_meshes.push_back(MeshData(vertexBuffer, indexBuffer, indexCount, world, lineColor));
		}

		void QueueMesh(
			ID3D11Buffer* vertexBuffer,
			ID3D11Buffer* indexBuffer,
			UINT indexCount,
			DirectX::SimpleMath::Vector3 scale,
			DirectX::SimpleMath::Vector3 position,
			DirectX::SimpleMath::Quaternion rotate,
			DirectX::FXMVECTOR lineColor = DirectX::XMVECTORF32{ 0.0f, 0.0f, 0.0f, 0.0f }
		)
		{
			if (!vertexBuffer || !indexBuffer || indexCount == 0) return;
			DirectX::SimpleMath::Matrix world =
				DirectX::SimpleMath::Matrix::CreateScale(scale) *
				DirectX::SimpleMath::Matrix::CreateFromQuaternion(rotate) *
				DirectX::SimpleMath::Matrix::CreateTranslation(position);
			m_meshes.push_back(MeshData(vertexBuffer, indexBuffer, indexCount, world, lineColor));
		}

		void QueueLine(
			DirectX::SimpleMath::Vector3 a,
			DirectX::SimpleMath::Vector3 b,
			DirectX::FXMVECTOR lineColor = DirectX::XMVECTORF32{ 0.0f, 0.0f, 0.0f, 0.0f }
		)
		{
			m_lineSegments.push_back(LineSegmentData(a, b, lineColor));
		}

		bool HasQueuedData() const { return !m_lineSegments.empty() || !m_spheres.empty() || !m_aabb.empty() || !m_obb.empty() || !m_meshes.empty(); }
		void SetSolidRenderingEnable(bool active) { m_modelActive = active; }

		void SetWireFrameRenderingEnable(bool active) { m_lineActive = active; }

		ColliderDebugPalette& GetDebugPalette() noexcept { return m_debugPalette; }
		const ColliderDebugPalette& GetDebugPalette() const noexcept { return m_debugPalette; }
		void ResetDebugPalette() noexcept { m_debugPalette = ColliderDebugPalette{}; }

		// Resolves the wireframe color from the live palette; Disabled and Colliding always take clear visual priority.
		DirectX::SimpleMath::Color ResolveColliderColor(ColliderDebugVisualState state, bool isSelected = false) const noexcept
		{
			if (state == ColliderDebugVisualState::Disabled)
			{
				return m_debugPalette.disabledColor;
			}
			if (state == ColliderDebugVisualState::Colliding)
			{
				return m_debugPalette.collidingColor;
			}
			if (state == ColliderDebugVisualState::Invincible)
			{
				return m_debugPalette.invincibleColor;
			}
			if (isSelected)
			{
				return m_debugPalette.selectedColor;
			}
			if (state == ColliderDebugVisualState::Trigger)
			{
				return m_debugPalette.triggerColor;
			}
			return m_debugPalette.activeColor;
		}
	};
}
