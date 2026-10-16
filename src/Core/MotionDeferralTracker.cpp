#include "Core/MotionDeferralTracker.h"

#include <cmath>

namespace SuitProtocol
{
	void MotionDeferralTracker::Observe(double a_nowSeconds,
		const std::array<float, 3>& a_position, std::uint32_t a_cellFormID)
	{
		const auto reanchor = [&]() {
			_haveAnchor = true;
			_anchorTime = a_nowSeconds;
			_anchor = a_position;
			_anchorCell = a_cellFormID;
		};

		if (!_haveAnchor || a_cellFormID != _anchorCell) {
			_horizontalSpeed = 0.0;
			_verticalSpeed = 0.0;
			reanchor();
			return;
		}

		const double elapsed = a_nowSeconds - _anchorTime;
		if (elapsed <= 0.0 || elapsed > _thresholds.maxSampleGapSeconds) {
			// A pause or stalled frame drain says nothing about movement.
			_horizontalSpeed = 0.0;
			_verticalSpeed = 0.0;
			reanchor();
			return;
		}
		if (elapsed < _thresholds.sampleIntervalSeconds) {
			return;
		}

		const double dx = static_cast<double>(a_position[0]) - _anchor[0];
		const double dy = static_cast<double>(a_position[1]) - _anchor[1];
		const double dz = static_cast<double>(a_position[2]) - _anchor[2];
		const double horizontal = std::sqrt(dx * dx + dy * dy) / elapsed;
		const double vertical = dz / elapsed;
		reanchor();

		if (horizontal > _thresholds.teleportSpeed ||
			std::fabs(vertical) > _thresholds.teleportSpeed) {
			_horizontalSpeed = 0.0;
			_verticalSpeed = 0.0;
			return;
		}

		_horizontalSpeed = horizontal;
		_verticalSpeed = vertical;
		if (horizontal >= _thresholds.sprintSpeed) {
			_lastSprintAt = a_nowSeconds;
		}
		if (std::fabs(vertical) >= _thresholds.airborneSpeed) {
			_lastAirborneAt = a_nowSeconds;
		}
	}

	void MotionDeferralTracker::Reset() noexcept
	{
		_haveAnchor = false;
		_horizontalSpeed = 0.0;
		_verticalSpeed = 0.0;
		_lastSprintAt = -1.0e9;
		_lastAirborneAt = -1.0e9;
	}

	DeferralReason MotionDeferralTracker::Deferral(double a_nowSeconds) const noexcept
	{
		if (a_nowSeconds - _lastAirborneAt < _thresholds.airborneLatchSeconds) {
			return DeferralReason::kAirborne;
		}
		if (a_nowSeconds - _lastSprintAt < _thresholds.sprintLatchSeconds) {
			return DeferralReason::kSprinting;
		}
		return DeferralReason::kNone;
	}
}
