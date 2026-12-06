#pragma once

namespace HEIN
{
	class Message
	{
	public:
		// Extensible integer ID space: engine core uses 0..999, game modules define IDs >= USER_MESSAGE_START.
		using MessageID = int;

		static constexpr MessageID NONE = 0;
		static constexpr MessageID HITBOX_ACTIVATE = 1;
		static constexpr MessageID HITBOX_DEACTIVATE = 2;
		static constexpr MessageID HITBOX_RESET = 3;
		static constexpr MessageID DAMAGE_DEALT = 4;
		static constexpr MessageID DAMAGE_RECEIVED = 5;

		static constexpr MessageID USER_MESSAGE_START = 1000;
	};
}
