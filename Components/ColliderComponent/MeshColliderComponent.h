#pragma once
#include "ColliderComponent.h"
#include "VertexTypes.h"
#include "System/CollisionMath.h"
#include <d3d11.h>
#include <vector>
#include <wrl/client.h>

namespace HEIN
{
	class MeshColliderComponent : public ColliderComponent
	{
	private:

		std::vector<Triangle> m_localTriangles;
		std::vector<Triangle> m_worldTriangles;
		std::wstring m_objPath;
		DirectX::BoundingBox m_worldAABB;
		DirectX::SimpleMath::Matrix m_lastWorldMatrix = DirectX::SimpleMath::Matrix::Identity;
		bool m_hasSyncedTransform = false;

		std::vector<DirectX::VertexPosition> m_debugVertices;
		std::vector<uint32_t> m_debugIndices;

		Microsoft::WRL::ComPtr<ID3D11Buffer> m_vertexBuffer;
		Microsoft::WRL::ComPtr<ID3D11Buffer> m_indexBuffer;
		UINT m_indexCount = 0;

		void CreateGpuBuffers(ID3D11Device* device);

	public:
	
		MeshColliderComponent(Actor* owner);

		void LoadFromObj(const wchar_t* filePath, ID3D11Device* device = nullptr);

		void Start() override;
		void Update(float /*deltaTime*/) override {}

		void SyncColliderState() override;

		void Draw(
			GameContext& gameContext,
			const DirectX::SimpleMath::Matrix& world,
			const DirectX::SimpleMath::Matrix& view,
			const DirectX::SimpleMath::Matrix& proj
		) override;

		std::string GetComponentName() const override { return "MeshColliderComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;


		const std::vector<Triangle>& GetWorldTriangles() const{ return m_worldTriangles; }
		const DirectX::BoundingBox& GetWorldAABB() const noexcept { return m_worldAABB; }
		bool TryGetWorldBounds(DirectX::BoundingBox& outBox) const override
		{
			if (m_worldTriangles.empty()) return false;
			outBox = m_worldAABB;
			return true;
		}
		bool IntersectsFrustum(const DirectX::BoundingFrustum& frustum) const override;
		void ReleaseDebugResources() override;

	protected:
		void PopulateShapeView(CollisionShapeView& outView) const override
		{
			outView.meshCollider = const_cast<MeshColliderComponent*>(this);
		}
	};
}


