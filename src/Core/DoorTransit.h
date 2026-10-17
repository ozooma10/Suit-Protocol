#pragma once

#include <cstdint>

namespace SuitProtocol
{
	// Keep a pending removal from expiring against the departure cell while a
	// load-door activation is still travelling. Abandoned activations are bounded;
	// repeated events cannot extend the same departure indefinitely.
	class DoorTransit
	{
	public:
		void Begin(std::uint32_t a_cell, double a_nowSeconds)
		{
			if (a_cell != 0 && !Waiting(a_cell, a_nowSeconds)) {
				_cell = a_cell;
				_until = a_nowSeconds + 30.0;
			}
		}

		[[nodiscard]] bool Waiting(std::uint32_t a_cell, double a_nowSeconds)
		{
			if (_cell == 0) return false;
			if (_cell != a_cell || a_nowSeconds >= _until) {
				Reset();
				return false;
			}
			return true;
		}

		void Reset() noexcept { _cell = 0; }

	private:
		std::uint32_t _cell{};
		double _until{};
	};
}
