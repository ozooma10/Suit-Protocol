#pragma once

#include <algorithm>
#include <cmath>

namespace SuitProtocol
{
	// Cue intent only. Time is supplied by the frame owner, never by a morph worker.
	class HairCompressionState
	{
	public:
		void Set(float target, float seconds, double now)
		{
			if (!std::isfinite(target) || !std::isfinite(seconds)) return;
			target = std::clamp(target, 0.0F, 1.0F);
			// Repeated reconciliation must not restart an in-progress release.
			if (_active && target == _target && seconds > 0.0F) return;
			_from = Value(now);
			_target = target;
			_start = now;
			_seconds = std::max(0.0F, seconds);
			_active = true;
		}
		[[nodiscard]] float Value(double now) const
		{
			if (_seconds <= 0.0F) return _target;
			const auto t = static_cast<float>(std::clamp((now - _start) / _seconds, 0.0, 1.0));
			return std::lerp(_from, _target, t * t * (3.0F - 2.0F * t));
		}
		[[nodiscard]] bool Active() const { return _active; }
		void Reset() { *this = {}; }
	private:
		float _from{}, _target{}, _seconds{};
		double _start{};
		bool _active{};
	};

	// Native headgear remains the floor: never unhide ears under a worn helmet
	// or relax an equipped hat's authored shape. No equipment source bits are owned.
	[[nodiscard]] inline float CompressedHairWeight(float native, float amount)
	{
		return std::max(native, amount);
	}
}
