#include "Core/VanillaPresentation.h"

#include <utility>

namespace SuitProtocol
{
    VanillaEdge VanillaPresentationObserver::Observe(Protocol& protocol, IRuntime& runtime, TargetState observed)
    {
        if (runtime.HelmetPresentationExcluded()) {
            Forget();
            return VanillaEdge::None;
        }
        const auto status = protocol.GetStatus();
        // Let the current transaction finish before submitting its successor.
        if (status.active) return VanillaEdge::None;

        const Request request{ .target = observed, .kind = RequestKind::Automatic };
        const auto previous = std::exchange(m_intent, observed);
        if (observed == status.stable) {
            if (previous && *previous != observed) protocol.ClearManualOverride();
            // Turning back through a door while deferred must cancel the old
            // automatic request, even though the new decision equals stable.
            // A seal that confirmed exposure still demands is not withdrawn,
            // and asking again every frame would decide nothing.
            if (!status.pending || !IsAutomaticRequest(*status.pending) || status.manualOverride ||
                protocol.KeepsPendingSeal(request)) return VanillaEdge::None;
            protocol.Submit(request);
            return VanillaEdge::Decision;
        }

        // Nothing changes on screen until the motion performs the decision.
        runtime.SetVisualSealed(IsSealed(status.stable));
        const bool decision = previous != observed;
        if (!decision && status.manualOverride == status.stable) return VanillaEdge::Reasserted;
        if (decision) protocol.ClearManualOverride();
        protocol.Submit(request);
        return decision ? VanillaEdge::Decision : VanillaEdge::Reasserted;
    }
}
