#pragma once

#include <cstdint>

namespace SuitProtocol
{
	enum class ShipBoundaryEdge : std::uint8_t
	{
		kNone,
		kEntered,
		kExited,
		kChanged
	};

	struct ShipBoundaryTransition
	{
		ShipBoundaryEdge edge{ ShipBoundaryEdge::kNone };
		std::uint32_t    previousShipForm{ 0 };
		std::uint32_t    currentShipForm{ 0 };
	};

	// Tracks the player's ship-interior identity across loading screens. The
	// first observation is adoption, not a transition, so loading a save aboard
	// a ship never fabricates an entry event.
	class ShipBoundaryTracker
	{
	public:
		[[nodiscard]] ShipBoundaryTransition Observe(
			std::uint32_t a_shipForm) noexcept;
		void Adopt(std::uint32_t a_shipForm) noexcept;
		void Reset() noexcept;

	private:
		std::uint32_t _shipForm{ 0 };
		bool          _initialized{ false };
	};
}
