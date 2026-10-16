#include "Core/VanillaPresentation.h"

namespace SuitProtocol
{
	VanillaEdge VanillaPresentationObserver::Observe(
		Protocol& a_protocol, IRuntime& a_runtime, AnimationStyle a_style)
	{
		const auto status = a_protocol.GetStatus();
		if (status.active) {
			// The scene's own cues write the actor value while it runs.
			return VanillaEdge::kNone;
		}

		const TargetState observed = a_runtime.VisualSealed() ?
			TargetState::kSealed : TargetState::kUnsealed;
		if (observed == status.stable) {
			if (!_intent) {
				_intent = observed;
			}
			return VanillaEdge::kNone;
		}

		const bool decision = !_intent || *_intent != observed;
		_intent = observed;
		// Nothing changes on screen until the motion performs the decision.
		a_runtime.SetVisualSealed(IsSealed(status.stable));

		if (!decision && status.manualOverride == status.stable) {
			return VanillaEdge::kReasserted;
		}
		if (decision) {
			a_protocol.ClearManualOverride();
		}
		a_protocol.Submit(Request{
			.target = observed,
			.reason = RequestReason::kExternalPolicy,
			.priority = Priority::kMedium,
			.style = a_style
		});
		return decision ? VanillaEdge::kDecision : VanillaEdge::kReasserted;
	}
}
