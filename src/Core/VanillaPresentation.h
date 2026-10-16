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

	// Automatic mode's trigger. The hide-helmet actor value is both vanilla's
	// decision and the final actuator: when it diverges from the committed
	// presentation, the committed state is written back (so nothing changes
	// before the motion), and the decision is submitted as an automatic request.
	// The protocol then performs it as motion, defers it, or yields to the
	// instant swap, so the final state always ends up where vanilla put it.
	//
	// A manual toggle may still disagree. It holds while vanilla only reasserts
	// the decision the player overrode, and yields to the next new decision.
	// Writing the committed state back masks a vanilla write of that same
	// value, so Forget() must be called wherever vanilla may decide afresh
	// unseen: area/identity changes, loading, reconciliation, and world reset.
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
