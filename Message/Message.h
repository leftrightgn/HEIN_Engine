#pragma once

namespace HEIN
{
	class Message
	{
	public:
		// Extensible integer ID space: engine core uses 0..999, game modules define IDs >= USER_MESSAGE_START.
		using MessageID = int;

		static constexpr MessageID NONE = 0;
		static constexpr MessageID SET_WEAPON_ACTIVE = 1;
		static constexpr MessageID SET_WEAPON_INACTIVE = 2;
		static constexpr MessageID RESET_WEAPON_SWING = 3;
		static constexpr MessageID ATTACK_HIT_CONFIRMED = 4;
		static constexpr MessageID HIT_STUN = 5;

		static constexpr MessageID USER_MESSAGE_START = 1000;
	};
}
