#pragma once

#include <cstdint>

namespace SuitProtocol
{
	// The native RampDownEvent has no ship payload. This tracker only accepts an
	// event after the player has been observed aboard the same ship in space.
	// Entering an already-landed ship therefore cannot arm anticipation, and a
	// second global ramp event during the same landing is ignored.
	class RampDownAnticipation
	{
	public:
		void ObservePlayerShip(std::uint32_t a_shipForm, bool a_inSpace) noexcept;
		[[nodiscard]] bool OnRampDown(
			std::uint32_t a_shipForm, bool a_inSpace) noexcept;
		void Reset() noexcept;

	private:
		std::uint32_t _shipForm{ 0 };
		bool          _armed{ false };
		bool          _consumed{ false };
	};
}
