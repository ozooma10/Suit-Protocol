#pragma once

#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    enum class FollowerState : std::uint8_t { None, Following, Waiting, Unavailable };

    // Read-only Papyrus queries finish asynchronously. Tokens survive Reset so
    // reports from a previous world cannot enroll an actor in the new world.
    class FollowerDiscovery
    {
    public:
        std::optional<std::int32_t> Poll(double now)
        {
            if (now < m_nextPoll || (m_pending && now < m_deadline)) return {};
            m_sequence = m_sequence == 0x7FFFFFFF ? 1 : m_sequence + 1;
            m_pending = m_sequence;
            m_deadline = now + 5.0;
            m_nextPoll = now + 1.0;
            return m_pending;
        }
        bool Complete(std::int32_t token, std::uint32_t actor, FollowerState state, double now)
        {
            if (!m_pending || token != m_pending || now >= m_deadline) return false;
            m_pending = 0;
            if (actor == 0x14 || (state != FollowerState::None && state != FollowerState::Unavailable && !actor))
                state = FollowerState::Unavailable;
            m_actor = (state == FollowerState::Following || state == FollowerState::Waiting) ? actor : 0;
            m_state = state;
            m_observedAt = now;
            return true;
        }
        void Reset()
        {
            m_pending = 0;
            m_nextPoll = 0;
            m_actor = 0;
            m_state = FollowerState::Unavailable;
            m_observedAt = -1.0e9;
            m_recovering = false;
        }
        // The engine frame drain may stop for an entire door load: no loading
        // tick is guaranteed. On its return, give the asynchronous query one
        // bounded chance to refresh before withdrawing an existing selection.
        // Repeated unavailable reports never extend this deadline; a confirmed
        // wait, dismissal or replacement takes effect immediately.
        bool AwaitingRoster(double now, bool enabled, bool loading)
        {
            if (!enabled || (!loading && State(now) != FollowerState::Unavailable)) {
                m_recovering = false;
                return false;
            }
            if (loading || !m_recovering) {
                m_recovering = true;
                m_recoveryUntil = now + 5.0;
            }
            return now < m_recoveryUntil;
        }
        FollowerState State(double now) const { return now - m_observedAt <= 3.0 ? m_state : FollowerState::Unavailable; }
        FollowerState StateFor(std::uint32_t actor, double now) const
        {
            const auto state = State(now);
            if (state == FollowerState::Unavailable) return state;
            return actor && actor == m_actor ? state : FollowerState::None;
        }
        std::uint32_t Target(double now) const { return State(now) == FollowerState::Following ? m_actor : 0; }
        std::uint32_t Actor(double now) const { return State(now) == FollowerState::Unavailable ? 0 : m_actor; }

    private:
        std::int32_t m_sequence{};
        std::int32_t m_pending{};
        double m_nextPoll{};
        double m_deadline{};
        double m_observedAt{ -1.0e9 };
        std::uint32_t m_actor{};
        FollowerState m_state{ FollowerState::Unavailable };
        bool m_recovering{};
        double m_recoveryUntil{};
    };
}
