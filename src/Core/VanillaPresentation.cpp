#include "Core/VanillaPresentation.h"

namespace SuitProtocol
{
	VanillaEdge VanillaPresentationObserver::Observe(
		Protocol& a_protocol, IRuntime& a_runtime, AnimationStyle a_style,
		TargetState a_observed)
	{
		const auto status = a_protocol.GetStatus();
		if (status.active) {
			// Let the current transaction finish before submitting its successor.
			return VanillaEdge::kNone;
		}

		if (a_observed == status.stable) {
			const bool changed = _intent && *_intent != a_observed;
			_intent = a_observed;
			if (changed) a_protocol.ClearManualOverride();
			// Turning back through a door while deferred must cancel the old
			// automatic request, even though the new decision equals stable.
			if (status.pending && IsAutomaticRequest(*status.pending) &&
				!status.manualOverride) {
				a_protocol.Submit(Request{ .target = a_observed,
					.reason = RequestReason::kExternalPolicy,
					.priority = Priority::kMedium, .style = a_style });
				return VanillaEdge::kDecision;
			}
			return VanillaEdge::kNone;
		}

		const bool decision = !_intent || *_intent != a_observed;
		_intent = a_observed;
		// Nothing changes on screen until the motion performs the decision.
		a_runtime.SetVisualSealed(IsSealed(status.stable));

		if (!decision && status.manualOverride == status.stable) {
			return VanillaEdge::kReasserted;
		}
		if (decision) {
			a_protocol.ClearManualOverride();
		}
		a_protocol.Submit(Request{
			.target = a_observed,
			.reason = RequestReason::kExternalPolicy,
			.priority = Priority::kMedium,
			.style = a_style
		});
		return decision ? VanillaEdge::kDecision : VanillaEdge::kReasserted;
	}
}
