#include "Core/ShipBoundaryTracker.h"

namespace SuitProtocol
{
	ShipBoundaryTransition ShipBoundaryTracker::Observe(
		std::uint32_t a_shipForm) noexcept
	{
		if (!_initialized) {
			Adopt(a_shipForm);
			return {};
		}

		const auto previous = _shipForm;
		_shipForm = a_shipForm;
		if (previous == a_shipForm) {
			return {};
		}
		if (previous == 0) {
			return {
				.edge = ShipBoundaryEdge::kEntered,
				.currentShipForm = a_shipForm
			};
		}
		if (a_shipForm == 0) {
			return {
				.edge = ShipBoundaryEdge::kExited,
				.previousShipForm = previous
			};
		}
		return {
			.edge = ShipBoundaryEdge::kChanged,
			.previousShipForm = previous,
			.currentShipForm = a_shipForm
		};
	}

	void ShipBoundaryTracker::Adopt(std::uint32_t a_shipForm) noexcept
	{
		_shipForm = a_shipForm;
		_initialized = true;
	}

	void ShipBoundaryTracker::Reset() noexcept
	{
		_shipForm = 0;
		_initialized = false;
	}
}
