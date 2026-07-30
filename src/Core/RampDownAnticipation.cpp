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
			_consumed = !a_inSpace;
			return;
		}

		if (a_inSpace) {
			_armed = true;
			_consumed = false;
		}
	}

	bool RampDownAnticipation::OnRampDown(
		std::uint32_t a_shipForm, bool a_inSpace) noexcept
	{
		ObservePlayerShip(a_shipForm, a_inSpace);
		if (a_shipForm == 0 || a_inSpace || !_armed || _consumed) {
			return false;
		}

		_armed = false;
		_consumed = true;
		return true;
	}

	void RampDownAnticipation::Reset() noexcept
	{
		_shipForm = 0;
		_armed = false;
		_consumed = false;
	}
}
