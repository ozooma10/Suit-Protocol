#include "Core/AutoPolicy.h"

namespace SuitProtocol
{
    AutoAction AutoPolicy::Update(const AutoPolicyInput& in)
    {
        if (in.mode == BehaviorMode::Manual && in.breathable) {
            Reset();
            return AutoAction::None;
        }
        // Area transitions, unsafe air, and outward airlock cycles supersede any
        // prior manual override.
        if (in.areaChanged || !in.breathable || in.airlockSealing) {
            m_manualOverride.reset();
        }

        const TargetState natural = NaturalTarget(in.breathable, in.airlockSealing);
        const auto effectiveOverride = (!in.breathable || in.airlockSealing)
            ? std::nullopt
            : (m_manualOverride ? m_manualOverride : in.mirroredOverride);
        const TargetState desired = effectiveOverride.value_or(natural);

        // Arriving behind a fade or load into unsafe air starts already sealed. A seamless
        // crossing is in plain view, so a running seal plays on and a missing one animates.
        if (in.areaChanged && in.mode == BehaviorMode::Automatic) {
            ResetTimers();
            if (in.behindFade && !in.breathable && (in.current != TargetState::Sealed || in.animating)) {
                return AutoAction::SnapSeal;
            }
        }

        if (desired == in.current && !in.animating) {
            ResetTimers();
            return AutoAction::None;
        }

        if (in.animating) {
            ResetTimers();
            return AutoAction::None;
        }

        // Non-carriable helmets or unavailable OSF animation cannot animate:
        // perform an instant swap immediately.
        if (!in.carriable || !in.animationAvailable) {
            ResetTimers();
            return IsSealed(desired) ? AutoAction::SnapSeal : AutoAction::SnapUnseal;
        }

        // While busy, removal simply waits for a clean moment. Sealing in actual
        // unsafe air snaps on after the timeout so actors aren't stuck bareheaded
        // in a firefight in vacuum.
        if (in.busy) {
            m_readySince = -1.0;
            if (IsSealed(desired) && !in.breathable) {
                if (m_busySealSince < 0.0) m_busySealSince = in.now;
                if (in.now - m_busySealSince + 1e-9 >= m_config.sealBusyTimeoutSeconds) {
                    ResetTimers();
                    return AutoAction::SnapSeal;
                }
            } else {
                m_busySealSince = -1.0;
            }
            return AutoAction::None;
        }

        // Companion stagger applies only in breathable air.
        if (in.breathable && in.now < in.startNotBefore) {
            ResetTimers();
            return AutoAction::None;
        }

        m_busySealSince = -1.0;
        if (m_readySince < 0.0) m_readySince = in.now;
        const double settle = IsSealed(desired) ? m_config.sealSettleSeconds : m_config.unsealSettleSeconds;
        if (in.now - m_readySince + 1e-9 < settle) return AutoAction::None;

        ResetTimers();
        return IsSealed(desired) ? AutoAction::AnimateSeal : AutoAction::AnimateUnseal;
    }
}
