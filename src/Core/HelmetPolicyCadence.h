#pragma once

#include "Core/Types.h"

#include <limits>

namespace SuitProtocol
{
    enum class EnvironmentSampling { Idle, Motion, Immediate };

    // A same-cell weather, keyword or hazard change may have no notification.
    // Sampling deadlines use real time; a stalled frame samples on return.
    class HelmetPolicyCadence
    {
    public:
        bool Due(double now, bool sealed) const { return now >= m_sampledAt + (sealed ? 0.20 : 0.05); }
        void Sampled(double now) { m_sampledAt = now; }
        void Invalidate() { m_sampledAt = -std::numeric_limits<double>::infinity(); }
        bool NeedsEnvironmentProbe(double now, bool sealed, bool identityChanged, EnvironmentSampling sampling) const
        {
            return sampling == EnvironmentSampling::Immediate || identityChanged || Due(now, sealed);
        }

        static bool NeedsFreshPolicy(const Status& status)
        {
            return status.phase == Phase::Reconciling || status.pending || status.active || status.helmetHoldSceneHandle;
        }

    private:
        double m_sampledAt{ -std::numeric_limits<double>::infinity() };
    };
}
