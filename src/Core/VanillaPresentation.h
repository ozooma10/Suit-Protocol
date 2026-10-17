#pragma once

#include "Core/Protocol.h"

#include <optional>

namespace SuitProtocol
{
	enum class VanillaEdge : std::uint8_t
	{
		kNone,
		// Vanilla changed its mind; the mod performs the change as motion.
		kDecision,
		// Vanilla rewrote a decision it had already made.
		kReasserted
	};

	// Observe vanilla's preference + environment decision independently of our
	// cosmetic overrides. Hold the committed state until the animation cue, or
	// yield to the instant swap when the clean-window timeout expires.
	//
	// A manual toggle may still disagree. It holds while vanilla only reasserts
	// the decision the player overrode, and yields to the next new decision.
	// Forget() releases that intent on area changes, loading and reconciliation.
	class VanillaPresentationObserver
	{
	public:
		// Once per non-loading Automatic-mode frame, using the caller's sample.
		VanillaEdge Observe(Protocol& a_protocol, IRuntime& a_runtime,
			AnimationStyle a_style, TargetState a_observed);

		void Forget() noexcept { _intent.reset(); }

		// Vanilla's last known decision, if it can still be trusted.
		[[nodiscard]] std::optional<TargetState> Intent() const noexcept
		{
			return _intent;
		}

	private:
		std::optional<TargetState> _intent;
	};
}
