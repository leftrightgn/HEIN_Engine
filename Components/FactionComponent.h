#pragma once
#include "Components/IComponent.h"
#include <SimpleMath.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace HEIN
{
	/**
	 * @brief Stores team/channel bits, target query bits, and runtime padlock locks for any actor.
	 */
	class FactionComponent : public IComponent
	{
	public:
		static constexpr size_t kMaxDisplayedChannels = 8;

	private:
		uint32_t m_factionMask = 1u;
		uint32_t m_hostileMask = 0u;

		// Designer's saved master switch (true = this actor can normally be targeted)
		bool m_isTargetable = true;
		DirectX::SimpleMath::Vector3 m_lockOnOffset = DirectX::SimpleMath::Vector3(0.0f, 8.0f, 0.0f);

		// Temporary padlocks placed by any system using its own "this" pointer.
		// Because locks are just caller addresses, the engine never hardcodes game state names.
		std::vector<const void*> m_targetLocks;

		// Human-readable channel labels configured by the game project (replaces "Faction 0..7").
		static std::array<std::string, kMaxDisplayedChannels> s_channelNames;

	public:
		explicit FactionComponent(Actor* owner);

		void Update(float /*deltaTime*/) override {}
		std::string GetComponentName() const override { return "FactionComponent"; }
		nlohmann::json Serialize() override;
		void Deserialize(const nlohmann::json& data) override;
		void OnInspectorGUI(GameContext& gameContext) override;

		uint32_t GetFactionMask() const noexcept { return m_factionMask; }
		void SetFactionMask(uint32_t mask) noexcept { m_factionMask = mask; }

		uint32_t GetHostileMask() const noexcept { return m_hostileMask; }
		void SetHostileMask(uint32_t mask) noexcept { m_hostileMask = mask; }

		bool IsAuthoredTargetable() const noexcept { return m_isTargetable; }
		bool IsTargetable() const noexcept;
		void SetTargetable(bool targetable) noexcept { m_isTargetable = targetable; }

		void AddTargetLock(const void* lockOwner);
		void RemoveTargetLock(const void* lockOwner);
		void ClearTargetLocks() noexcept { m_targetLocks.clear(); }
		size_t GetTargetLockCount() const noexcept { return m_targetLocks.size(); }

		DirectX::SimpleMath::Vector3 GetLockOnOffset() const noexcept { return m_lockOnOffset; }
		void SetLockOnOffset(const DirectX::SimpleMath::Vector3& offset) noexcept { m_lockOnOffset = offset; }

		bool IsHostileTo(const FactionComponent* other) const noexcept;

		static void SetChannelName(size_t bitIndex, const std::string& name);
		static const std::string& GetChannelName(size_t bitIndex);
	};
}
