#include "Core/RampDownAnticipation.h"

namespace SuitProtocol
{
	void RampDownAnticipation::ObservePlayerShip(
		std::uint32_t a_shipForm, bool a_inSpace) noexcept
	{
		if (a_shipForm == 0) {
			return;
		}

		if (a_shipForm != _shipForm) {
			_shipForm = a_shipForm;
			_armed = a_inSpace;
			return;
		}

		if (a_inSpace) {
			_armed = true;
		}
	}

	bool RampDownAnticipation::OnRampDown(
		std::uint32_t a_shipForm, bool a_inSpace) noexcept
	{
		ObservePlayerShip(a_shipForm, a_inSpace);
		if (a_shipForm == 0 || a_inSpace || !_armed) {
			return false;
		}

		_armed = false;
		return true;
	}

	void RampDownAnticipation::Reset() noexcept
	{
		_shipForm = 0;
		_armed = false;
	}
}
