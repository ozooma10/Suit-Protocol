#pragma once

#include <cstdint>

namespace SuitProtocol
{
    enum class CompanionReleaseReason { SelectionChanged, RosterUnavailable, Explicit, PresentationConflict };

    // Cleanup may wait for the actor's 3D to return. Keep its enrollment policy
    // separate from the asynchronous follower reports arriving during that wait.
    class CompanionCleanup
    {
    public:
        void Request(CompanionReleaseReason reason)
        {
            m_requested = true;
            // An expired/missing query is not a new selection. Preserve any
            // explicit or presentation-conflict suppression until an actual
            // roster/settings change authorizes retrying the restored actor.
            if (reason != CompanionReleaseReason::RosterUnavailable)
                m_suppressRebind = reason == CompanionReleaseReason::Explicit || reason == CompanionReleaseReason::PresentationConflict;
        }
        bool Requested() const { return m_requested; }
        bool SuppressRebind() const { return m_suppressRebind; }
        // Carry the released session's identity out of cleanup. A missing
        // roster has no target and cannot identify the actor to suppress.
        std::uint32_t SuppressedActor(std::uint32_t releasedActor, bool automatic) const
        { return automatic && m_suppressRebind ? releasedActor : 0; }

    private:
        bool m_requested{};
        bool m_suppressRebind{};
    };
}
