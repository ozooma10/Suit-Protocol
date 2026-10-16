#include "Core/PlayerActivityTracker.h"

namespace SuitProtocol
{
	PlayerActivityTracker::CombatEdge PlayerActivityTracker::Update(
		bool a_playerPresent, bool a_inCombat) noexcept
	{
		if (!a_playerPresent) {
			Reset();
			return CombatEdge::kNone;
		}

		if (a_inCombat == _inCombat) {
			return CombatEdge::kNone;
		}
		_inCombat = a_inCombat;

		if (_inCombat) {
			_holdUntil = -1.0;
			return CombatEdge::kEntered;
		}
		return CombatEdge::kExited;
	}

	bool PlayerActivityTracker::StartPostCombatHold(
		double a_nowSeconds, double a_holdSeconds) noexcept
	{
		if (!_holdArmed) {
			return false;
		}
		_holdArmed = false;
		_holdUntil = a_nowSeconds + (a_holdSeconds > 0.0 ? a_holdSeconds : 0.0);
		return true;
	}

	void PlayerActivityTracker::CancelPostCombatHold() noexcept
	{
		_holdArmed = false;
		_holdUntil = -1.0;
	}

	void PlayerActivityTracker::Reset() noexcept
	{
		_inCombat = false;
		_holdArmed = false;
		_holdUntil = -1.0;
	}
}
