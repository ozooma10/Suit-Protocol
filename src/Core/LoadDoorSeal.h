#pragma once

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace SuitProtocol
{
    // Synchronous state tracker for animated load doors with a multi-second
    // opening delay leading to confirmed exposed (unbreathable) exteriors.
    // Driven by native ReferenceState::GetOpenState on the frame drain
    // (open=1, opening=2, closed=3, closing=4).
    //
    // After the player activates an eligible load door, the tracker waits up to
    // kConfirmWindowSeconds for the door's animation graph to enter state 2
    // (Opening), then requires state 2 to sustain for kMinOpenDelaySeconds
    // without fading before entering Opening. Instant/non-animated load doors,
    // locked/script-blocked doors, and fast standard load doors (~0.45-0.70 s
    // such as ship hatches or industrial doors) therefore never trigger a
    // short aborted arm motion.
    //
    // Most doors fade and travel as soon as they are open. Seamless doors stay open
    // until the player walks through, so an open door holds the seal until it shuts
    // or the player leaves it.
    class LoadDoorSeal
    {
    public:
        // Bounded window for a newly activated door's anim graph to transition
        // 3 (Closed) -> 2 (Opening) on the following frame before fading.
        static constexpr double kConfirmWindowSeconds = 0.25;
        // Minimum sustained Opening duration (without FaderMenu) required to
        // classify a load door as having a meaningful animated delay.
        // Filters out fast vanilla load doors (0.46-0.67 s) while firing well
        // in time for delayed airlocks/temples/gates (1.7-5.5 s).
        static constexpr double kMinOpenDelaySeconds = 0.75;
        // Grace period for FaderMenu to start once the door is gone, or is open with
        // the player no longer near it.
        static constexpr double kReleaseGraceSeconds = 1.5;
        // Hard upper bound so a door stuck in Opening cannot hold sealing forever.
        static constexpr double kMaxOpeningSeconds = 20.0;

        enum class State : std::uint8_t
        {
            Inactive,
            Confirming,
            Opening,
            Open
        };

        void Reset() noexcept
        {
            m_state = State::Inactive;
            m_cell = 0;
            m_door = 0;
            m_companions.clear();
            m_startedAt = 0.0;
            m_openingSince = -1.0;
            m_releasingSince = -1.0;
        }

        // Attempts to arm tracking on player activation of an accessible,
        // unlocked load door whose destination is confirmed exposed.
        bool TryArm(std::uint32_t cell,
                    std::uint32_t door,
                    std::vector<std::uint32_t> companions,
                    std::int32_t openState,
                    bool fading,
                    double now)
        {
            if (!std::isfinite(now) || !cell || !door || fading || Active(now)) return false;
            if (openState != 2 && openState != 3) return false;
            if (m_state == State::Confirming && m_cell == cell && now >= m_startedAt) {
                // Never reset an already-opening door's delay timer (even on another
                // door activation) or extend an active closed-door confirmation window.
                if (m_openingSince >= 0.0 && now >= m_openingSince) return false;
                if (m_door == door && now < m_startedAt + kConfirmWindowSeconds) {
                    if (openState == 2) m_openingSince = now;
                    return false;
                }
            }

            m_cell = cell;
            m_door = door;
            m_companions = std::move(companions);
            m_startedAt = now;
            m_openingSince = (openState == 2) ? now : -1.0;
            m_releasingSince = -1.0;
            m_state = State::Confirming;
            return true;
        }

        // Per-frame observation while PendingOrActive(). Pass present=false if
        // the door reference unloaded, disabled, or disappeared. playerNear only
        // matters once the door is open.
        void Observe(std::uint32_t cell,
                     bool enabled,
                     bool present,
                     std::int32_t openState,
                     bool fading,
                     double now,
                     bool playerNear = true)
        {
            if (m_state == State::Inactive) return;
            if (!std::isfinite(now) || !enabled || !cell || cell != m_cell || now < m_startedAt) {
                Reset();
                return;
            }

            if (m_state == State::Confirming) {
                if (!present || fading) {
                    Reset();
                    return;
                }
                if (m_openingSince < 0.0) {
                    if (now - m_startedAt >= kConfirmWindowSeconds) {
                        Reset();
                        return;
                    }
                    if (openState == 2) {
                        m_openingSince = now;
                        return;
                    }
                    if (openState != 3) {
                        Reset();
                    }
                    return;
                }
                if (openState != 2 || now < m_openingSince) {
                    Reset();
                    return;
                }
                if (now - m_openingSince >= kMinOpenDelaySeconds) {
                    m_state = State::Opening;
                    m_startedAt = now;
                }
                return;
            }

            // State::Opening or State::Open
            if (!Active(now)) {
                Reset();
                return;
            }
            if (present && openState == 1) m_state = State::Open;
            const bool holding = present && (m_state == State::Open ? openState == 1 && playerNear : openState == 2);
            if (fading || holding) {
                // FaderMenu fades out to the teleport destination; LoadingMenu or
                // the cell change resets us.
                m_releasingSince = -1.0;
                return;
            }
            if (present && openState != 1) {
                // Door closed/closing (3/4) or non-animated (0) without traveling: release immediately.
                Reset();
                return;
            }
            // The door vanished, or the player left it open: HandleOpenFinish -> FaderMenu can
            // still follow, so release only if travel doesn't start.
            if (m_releasingSince < 0.0) {
                m_releasingSince = now;
            } else if (now < m_releasingSince || now - m_releasingSince >= kReleaseGraceSeconds) {
                Reset();
            }
        }

        // Shifts active timestamps forward across pausing-menu intervals so frozen
        // door animations do not accumulate wall-clock opening delay.
        void ShiftClock(double deltaSeconds) noexcept
        {
            if (m_state == State::Inactive || !std::isfinite(deltaSeconds) || deltaSeconds <= 0.0) return;
            m_startedAt += deltaSeconds;
            if (m_openingSince >= 0.0) m_openingSince += deltaSeconds;
            if (m_releasingSince >= 0.0) m_releasingSince += deltaSeconds;
        }

        bool PendingOrActive() const noexcept { return m_state != State::Inactive; }
        bool Confirming() const noexcept { return m_state == State::Confirming; }
        bool Active(double now) const noexcept
        {
            return std::isfinite(now) && now >= m_startedAt &&
                (m_state == State::Open || (m_state == State::Opening && now < m_startedAt + kMaxOpeningSeconds));
        }
        State CurrentState() const noexcept { return m_state; }
        std::uint32_t Cell() const noexcept { return m_cell; }
        std::uint32_t Door() const noexcept { return m_door; }
        const std::vector<std::uint32_t>& Companions() const noexcept { return m_companions; }

    private:
        State m_state{ State::Inactive };
        std::uint32_t m_cell{};
        std::uint32_t m_door{};
        std::vector<std::uint32_t> m_companions;
        double m_startedAt{};
        double m_openingSince{ -1.0 };
        double m_releasingSince{ -1.0 };
    };
}
