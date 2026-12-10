#include "Core/PlayerActivityTracker.h"

#include <algorithm>

namespace SuitProtocol
{
    PlayerActivityTracker::CombatEdge PlayerActivityTracker::Update(bool playerPresent, bool inCombat) noexcept
    {
        if (!playerPresent) {
            Reset();
            return CombatEdge::None;
        }
        if (inCombat == m_inCombat) return CombatEdge::None;
        m_inCombat = inCombat;
        if (!inCombat) return CombatEdge::Exited;
        m_holdUntil = -1.0;
        m_lastCombatExitAt = -1.0;
        return CombatEdge::Entered;
    }

    bool PlayerActivityTracker::StartPostCombatHold(double nowSeconds, double holdSeconds) noexcept
    {
        if (!m_holdArmed) return false;
        m_holdArmed = false;
        m_lastCombatExitAt = nowSeconds;
        m_holdUntil = nowSeconds + std::max(holdSeconds, 0.0);
        return true;
    }

    bool PlayerActivityTracker::UpdateAutomatic(bool present, bool inCombat, bool automatic, double now, double holdSeconds) noexcept
    {
        switch (Update(present, inCombat)) {
        case CombatEdge::Entered:
            if (automatic) ArmPostCombatHold();
            break;
        case CombatEdge::Exited: return StartPostCombatHold(now, holdSeconds);
        case CombatEdge::None: break;
        }
        return false;
    }

    void PlayerActivityTracker::CancelPostCombatHold() noexcept
    {
        m_holdArmed = false;
        m_holdUntil = -1.0;
        m_lastCombatExitAt = -1.0;
    }

    void PlayerActivityTracker::Reset() noexcept
    {
        m_inCombat = false;
        CancelPostCombatHold();
    }
}
