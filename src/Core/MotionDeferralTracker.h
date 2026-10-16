#pragma once

#include "Core/Types.h"

#include <array>
#include <cstdint>

namespace SuitProtocol
{
	// World positions are meters (OSF Animation's world-transform contract).
	// The thresholds are first estimates; DebugDumpProtocol prints the measured
	// speeds so they can be calibrated in game.
	struct MotionThresholds
	{
		double sprintSpeed{ 6.5 };          // horizontal m/s
		double airborneSpeed{ 2.5 };        // vertical m/s; above ramp/stair walking
		double sprintLatchSeconds{ 0.5 };
		double airborneLatchSeconds{ 0.75 };
		double sampleIntervalSeconds{ 0.1 };
		double maxSampleGapSeconds{ 0.5 };
		double teleportSpeed{ 60.0 };       // faster than any movement: a warp
	};

	// Sprinting, jumping, falling, and jetpack use from position deltas alone.
	// CommonLibSF's IsJumping is unmapped on 1.16.244 (fatal to resolve) and
	// the graph-variable vslot is unproven, while data.location is a verified
	// plain read. Jetpack boosts register as airborne (vertical) or sprinting
	// (horizontal); either one defers automatic motion.
	class MotionDeferralTracker
	{
	public:
		explicit MotionDeferralTracker(MotionThresholds a_thresholds = {}) :
			_thresholds(a_thresholds)
		{}

		void Observe(double a_nowSeconds,
			const std::array<float, 3>& a_position, std::uint32_t a_cellFormID);
		void Reset() noexcept;

		[[nodiscard]] DeferralReason Deferral(double a_nowSeconds) const noexcept;
		[[nodiscard]] double HorizontalSpeed() const noexcept { return _horizontalSpeed; }
		[[nodiscard]] double VerticalSpeed() const noexcept { return _verticalSpeed; }

	private:
		MotionThresholds     _thresholds;
		bool                 _haveAnchor{ false };
		double               _anchorTime{ 0.0 };
		std::array<float, 3> _anchor{};
		std::uint32_t        _anchorCell{ 0 };
		double               _horizontalSpeed{ 0.0 };
		double               _verticalSpeed{ 0.0 };
		double               _lastSprintAt{ -1.0e9 };
		double               _lastAirborneAt{ -1.0e9 };
	};
}
