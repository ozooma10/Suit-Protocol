#pragma once

#include "Core/Types.h"

#include <limits>

namespace SuitProtocol
{
    // A same-cell weather, keyword or hazard change may have no notification.
    // Sampling deadlines use real time; a stalled frame samples on return.
    class HelmetPolicyCadence
    {
    public:
        static constexpr double kSealedSteadySeconds = 0.25;
        static constexpr double kUnsealedSteadySeconds = 0.10;
        static constexpr double kActiveUnsealSeconds = 0.05;
        static constexpr double kActiveSealSeconds = 0.20;

        [[nodiscard]] static double Interval(bool sealed, const Status& status) noexcept
        {
            if (status.phase == Phase::Reconciling) return 0.0;
            if (status.pending) return kActiveUnsealSeconds;
            if (status.active) {
                return IsSealed(status.active->target) ? kActiveSealSeconds : kActiveUnsealSeconds;
            }
            return sealed ? kSealedSteadySeconds : kUnsealedSteadySeconds;
        }

        [[nodiscard]] bool Due(double now, bool sealed) const noexcept
        {
            return now >= m_sampledAt + (sealed ? kSealedSteadySeconds : kUnsealedSteadySeconds);
        }

        [[nodiscard]] bool Due(double now, bool sealed, const Status& status) const noexcept
        {
            if (status.phase == Phase::Reconciling) return true;
            return now >= m_sampledAt + Interval(sealed, status);
        }

        void Sampled(double now) noexcept { m_sampledAt = now; }
        void Invalidate() noexcept { m_sampledAt = -std::numeric_limits<double>::infinity(); }

        [[nodiscard]] static bool NeedsFreshPolicy(const Status& status) noexcept
        {
            return status.phase == Phase::Reconciling;
        }

    private:
        double m_sampledAt{ -std::numeric_limits<double>::infinity() };
    };
}
