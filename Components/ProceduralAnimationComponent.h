#pragma once
#include "SimpleMath.h"
#include "Components/IComponent.h"
#include <string>
#include <vector>

namespace HEIN
{
    class ActorManager;
    class SkinnedModelComponent;
    class TerrainColliderComponent;
    class MeshColliderComponent;
    class AABBColliderComponent;

    struct IKChain
    {
        std::wstring effectorBoneName;
        std::wstring midBoneName;
        std::wstring rootBoneName;
        std::wstring toeBoneName;
        float weight = 1.0f;
        float heightOffset = 0.0f;
        bool isFoot = false;
        int cachedEffectorIdx = -1;
        int cachedMidIdx = -1;
        int cachedRootIdx = -1;
        int cachedToeIdx = -1;
        // Temporal smoothing variables
        float currentOffset = 0.0f;
        DirectX::SimpleMath::Vector3 currentNormal = DirectX::SimpleMath::Vector3::Up;
        DirectX::SimpleMath::Vector3 lastHingeAxis = DirectX::SimpleMath::Vector3::Zero;
    };

    class ProceduralAnimationComponent : public IComponent
    {
    private:
        ActorManager* m_actorManager = nullptr;
        SkinnedModelComponent* m_skinnedModel = nullptr;
        TerrainColliderComponent* m_terrain = nullptr;
        std::vector<MeshColliderComponent*> m_meshColliders;
        std::vector<AABBColliderComponent*> m_environmentAABBs;

        bool m_enabled = true;
        float m_globalIKWeight = 1.0f;
        float m_pelvisOffset = 0.0f;
        uint32_t m_cachedModelVersion = 0;
        bool m_boneCacheDirty = true;
        int m_cachedHipsIdx = -1;
        int m_cachedSpineIdx = -1;

        std::vector<IKChain> m_ikChains;
        std::vector<DirectX::SimpleMath::Matrix> m_modifiedBones;

    public:
        ProceduralAnimationComponent(Actor* owner, ActorManager* manager = nullptr);
        ~ProceduralAnimationComponent() = default;

        std::string GetComponentName() const override { return "ProceduralAnimationComponent"; }

        nlohmann::json Serialize() override;
        void Deserialize(const nlohmann::json& data) override;
        void OnInspectorGUI(GameContext& gameContext) override;

        void Start() override;
        void Update(float deltaTime) override;
        void LateUpdate(float deltaTime) override;
        void Draw(GameContext& gameContext, const DirectX::SimpleMath::Matrix& world, const DirectX::SimpleMath::Matrix& view, const DirectX::SimpleMath::Matrix& proj) override;

        void SetEnabled(bool enabled) { m_enabled = enabled; }
        bool IsEnabled() const { return m_enabled; }

    private:
        struct DebugLine
        {
            DirectX::SimpleMath::Vector3 start;
            DirectX::SimpleMath::Vector3 end;
            DirectX::SimpleMath::Color color;
        };
        std::vector<DebugLine> m_debugLines;

        bool QueryGroundHeight(const DirectX::SimpleMath::Vector3& pos, float& outHeight, DirectX::SimpleMath::Vector3* outNormal = nullptr) const;
        void RefreshBoneIndexCache();
        void SolveWholeBodyIK(float deltaTime);
        void SolveTwoBoneIK(
            DirectX::SimpleMath::Matrix* localBones,
            int rootIdx, int midIdx, int effectorIdx, int toeIdx,
            const DirectX::SimpleMath::Matrix& worldMatrix,
            bool hasActorGround, float actorGroundHeight,
            float weight, float heightOffset, bool alignToTerrain,
            float deltaTime, float& currentOffset, DirectX::SimpleMath::Vector3& currentNormal, DirectX::SimpleMath::Vector3& lastHingeAxis);
    };
}
