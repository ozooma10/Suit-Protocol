#pragma once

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

    private:
        bool m_requested{};
        bool m_suppressRebind{};
    };
}
