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

	bool PlayerActivityTracker::EndTacticalSeal(
		double a_nowSeconds, double a_holdSeconds) noexcept
	{
		if (!_tacticalSealActive) {
			return false;
		}
		_tacticalSealActive = false;
		_holdUntil = a_nowSeconds + (a_holdSeconds > 0.0 ? a_holdSeconds : 0.0);
		return true;
	}

	void PlayerActivityTracker::CancelTacticalHold() noexcept
	{
		_tacticalSealActive = false;
		_holdUntil = -1.0;
	}

	void PlayerActivityTracker::Reset() noexcept
	{
		_inCombat = false;
		_tacticalSealActive = false;
		_holdUntil = -1.0;
	}
}
