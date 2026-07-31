#include "Core/PlayerActivityTracker.h"

namespace SuitProtocol
{
	namespace
	{
		// Squared scene-graph units per frame. Matches the pre-extraction
		// threshold: half a unit of travel in one frame reads as movement.
		constexpr float kMovementThresholdSq = 0.25F;
	}

	PlayerActivityTracker::CombatEdge PlayerActivityTracker::Update(
		const Sample& a_sample) noexcept
	{
		if (!a_sample.playerPresent) {
			Reset();
			return CombatEdge::kNone;
		}

		if (_havePosition && !a_sample.resetMovement) {
			const float dx = a_sample.position[0] - _lastPosition[0];
			const float dy = a_sample.position[1] - _lastPosition[1];
			const float dz = a_sample.position[2] - _lastPosition[2];
			_moving = (dx * dx + dy * dy + dz * dz) > kMovementThresholdSq;
		} else {
			_moving = false;
		}
		_lastPosition = a_sample.position;
		_havePosition = true;

		_inCombat = a_sample.inCombat;
		if (_inCombat == _wasInCombat) {
			return CombatEdge::kNone;
		}
		_wasInCombat = _inCombat;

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
		_moving = false;
		_inCombat = false;
		_wasInCombat = false;
		_tacticalSealActive = false;
		_holdUntil = -1.0;
		_havePosition = false;
		_lastPosition = { 0.0F, 0.0F, 0.0F };
	}
}
