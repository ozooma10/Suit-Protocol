#pragma once

#include "Core/Protocol.h"

#include <optional>

namespace SuitProtocol
{
    enum class VanillaEdge : std::uint8_t
    {
        None,
        // Vanilla changed its mind; the mod performs the change as motion.
        Decision,
        // Vanilla rewrote a decision it had already made.
        Reasserted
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
        VanillaEdge Observe(Protocol& protocol, IRuntime& runtime, AnimationStyle style, TargetState observed);

        void Forget() noexcept { m_intent.reset(); }

        // Vanilla's last known decision, if it can still be trusted.
        std::optional<TargetState> Intent() const noexcept { return m_intent; }

    private:
        std::optional<TargetState> m_intent;
    };
}
