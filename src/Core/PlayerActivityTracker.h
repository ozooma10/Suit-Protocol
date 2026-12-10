#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    // Combat edge detection and the post-combat hold window, extracted from
    // RuntimeService so the timing logic is offline-testable. The tracker
    // reports edges; deciding whether a combat should hold automatic motion
    // afterwards (mode, settings) stays with the caller, which arms the hold.
    class PlayerActivityTracker
    {
    public:
        enum class CombatEdge { None, Entered, Exited };

        // Folds one frame's observation in. Entering combat clears any
        // leftover post-combat hold before the edge is reported.
        CombatEdge Update(bool playerPresent, bool inCombat) noexcept;

        // Shared automatic-mode policy. Returns true when a post-combat hold
        // starts, so callers can log it without duplicating edge handling.
        bool UpdateAutomatic(bool present, bool inCombat, bool automatic, double now, double holdSeconds) noexcept;

        // The caller decided this combat should hold automatic motion after it.
        void ArmPostCombatHold() noexcept { m_holdArmed = true; }

        // Combat ended. Returns true (and starts the hold window) only when the
        // hold was armed; an unarmed combat must not delay automatic motion.
        bool StartPostCombatHold(double nowSeconds, double holdSeconds) noexcept;

        // Automatic mode was turned off; drop the armed hold and any running
        // window immediately.
        void CancelPostCombatHold() noexcept;

        void Reset() noexcept;

        bool InCombat() const noexcept { return m_inCombat; }
        double HoldUntil() const noexcept { return m_holdUntil; }
        bool AutomaticUnsealHeld(double nowSeconds) const noexcept { return m_inCombat || nowSeconds < m_holdUntil; }
        bool InPostCombatTempoWindow(double nowSeconds, double windowSeconds = kPostCombatTempoWindowSeconds) const noexcept
        {
            return !m_inCombat && m_lastCombatExitAt >= 0.0 && nowSeconds >= m_lastCombatExitAt &&
                (nowSeconds - m_lastCombatExitAt) <= windowSeconds;
        }

    private:
        bool m_inCombat{};
        bool m_holdArmed{};
        double m_holdUntil{ -1.0 };
        double m_lastCombatExitAt{ -1.0 };
    };
}
