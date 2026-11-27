#pragma once

namespace HEIN
{
	class ActorManager;
	class IBonePoseProvider;
	class SkeletalColliderComponent;
	struct BoneColliderEntry;

	// Stateless engine pass that updates all active SkeletalColliderComponents once per frame
	class SkeletalColliderSystem
	{
	public:
		void SyncAll(ActorManager& actorManager);
		void SyncComponent(SkeletalColliderComponent& component);

	private:
		void ResolveBoneIndices(SkeletalColliderComponent& component, const IBonePoseProvider& poseProvider);
		void EvaluateEntryWorldGeometry(
			BoneColliderEntry& entry,
			const IBonePoseProvider& poseProvider,
			const DirectX::SimpleMath::Matrix& actorWorld
		);
	};
}
