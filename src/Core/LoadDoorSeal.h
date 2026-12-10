#pragma once

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace SuitProtocol
{
    // Synchronous state tracker for animated load doors leading to confirmed
    // exposed (unbreathable) exteriors. Driven by native ReferenceState::GetOpenState
    // on the frame drain (open=1, opening=2, closed=3, closing=4).
    //
    // After the player activates an eligible load door, the tracker either
    // begins sealing immediately (if the door is already in state 2: Opening)
    // or waits briefly (up to kConfirmWindowSeconds) for the door's animation
    // graph to enter state 2 before fading. Instant/non-animated load doors
    // (openState 0 or immediate fade) and blocked/locked doors (staying Closed)
    // never enter Sealing.
    class LoadDoorSeal
    {
    public:
        // Bounded window for a newly activated door's anim graph to transition
        // 3 (Closed) -> 2 (Opening) on the following frame before fading.
        static constexpr double kConfirmWindowSeconds = 0.25;
        // Grace period after a door leaves Opening (2 -> 1) for FaderMenu to
        // start before releasing a door that opened without teleporting.
        static constexpr double kPostOpenGraceSeconds = 1.5;
        // Hard upper bound so a stuck/script-cancelled door cannot hold sealing forever.
        static constexpr double kMaxSealingSeconds = 20.0;

        enum class State : std::uint8_t
        {
            Inactive,
            Confirming,
            Sealing
        };

        void Reset() noexcept
        {
            m_state = State::Inactive;
            m_cell = 0;
            m_door = 0;
            m_companions.clear();
            m_startedAt = 0.0;
            m_openFinishedAt = -1.0;
        }

        // Attempts to arm or start sealing on player activation of an accessible,
        // unlocked load door whose destination is confirmed exposed.
        bool TryArm(std::uint32_t cell,
                    std::uint32_t door,
                    std::vector<std::uint32_t> companions,
                    std::int32_t openState,
                    bool fading,
                    double now)
        {
            if (!std::isfinite(now) || !cell || !door || fading) return false;
            if (m_state != State::Inactive && m_cell == cell && m_door == door) {
                if (m_state == State::Sealing && now >= m_startedAt && now < m_startedAt + kMaxSealingSeconds) {
                    return false;
                }
                if (m_state == State::Confirming && openState == 3 &&
                    now >= m_startedAt && now < m_startedAt + kConfirmWindowSeconds) {
                    return false;
                }
            }
            if (openState != 2 && openState != 3) return false;

            m_cell = cell;
            m_door = door;
            m_companions = std::move(companions);
            m_startedAt = now;
            m_openFinishedAt = -1.0;
            m_state = (openState == 2) ? State::Sealing : State::Confirming;
            return true;
        }

        // Per-frame observation while PendingOrActive(). Pass present=false if
        // the door reference unloaded, disabled, or disappeared.
        void Observe(std::uint32_t cell,
                     bool enabled,
                     bool present,
                     std::int32_t openState,
                     bool fading,
                     double now)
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
                if (openState == 2) {
                    m_state = State::Sealing;
                    m_startedAt = now;
                    m_openFinishedAt = -1.0;
                    return;
                }
                if (openState != 3 || now - m_startedAt >= kConfirmWindowSeconds) {
                    Reset();
                }
                return;
            }

            // State::Sealing
            if (now >= m_startedAt + kMaxSealingSeconds) {
                Reset();
                return;
            }
            if (fading) {
                // FaderMenu is actively fading out to the teleport destination;
                // hold sealing until LoadingMenu or cell change resets us.
                m_openFinishedAt = -1.0;
                return;
            }
            if (present && openState == 2) {
                m_openFinishedAt = -1.0;
                return;
            }
            // Door left Opening (or vanished) without fading yet: allow a short
            // grace window for HandleOpenFinish -> FaderMenu, then release if
            // the door did not trigger travel.
            if (m_openFinishedAt < 0.0) {
                m_openFinishedAt = now;
            } else if (now - m_openFinishedAt >= kPostOpenGraceSeconds) {
                Reset();
            }
        }

        bool PendingOrActive() const noexcept { return m_state != State::Inactive; }
        bool Confirming() const noexcept { return m_state == State::Confirming; }
        bool Active(double now) const noexcept
        {
            return m_state == State::Sealing && std::isfinite(now) &&
                now >= m_startedAt && now < m_startedAt + kMaxSealingSeconds;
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
        double m_openFinishedAt{ -1.0 };
    };
}
