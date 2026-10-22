#pragma once

#include "Core/MotionDeferralTracker.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/Types.h"

namespace SuitProtocol
{
    // Body reads stay lazy: blockers and tracked activity take precedence and
    // avoid touching the engine when it is unavailable. Player-only transit
    // and fitted-profile checks remain with the caller.
    template <class Runtime>
    DeferralReason AutomaticDeferral(std::optional<InterruptReason> blocker,
        const PlayerActivityTracker& activity, const MotionDeferralTracker& motion,
        Runtime& runtime, double now)
    {
        if (blocker) return DeferralFromInterrupt(*blocker);
        if (activity.AutomaticUnsealHeld(now)) return DeferralReason::Combat;
        if (const auto reason = motion.Deferral(now); reason != DeferralReason::None) return reason;
        return runtime.ReadBodyDeferral();
    }
}
