#pragma once

#include "Core/PollToken.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace SuitProtocol
{
    enum class FollowerState : std::uint8_t { None, Following, Waiting, Unavailable };

    // Read-only Papyrus queries finish asynchronously. Tokens survive Reset so
    // reports from a previous world cannot enroll an actor in the new world.
    class FollowerDiscovery
    {
    public:
        // Consecutive unanswered or undeliverable queries before one warning.
        static constexpr int kSilentPolls{ 3 };

        std::optional<std::int32_t> Poll(double now)
        {
            const bool outstanding = m_poll.Pending();
            const auto token = m_poll.Poll(now, 5.0, 1.0);
            // Replacing an outstanding query means its reply never arrived in
            // time. Reset cancels the query, so loads do not count.
            if (token && outstanding) Unanswered();
            return token;
        }
        // The query could not be sent at all. It counts toward the same warning
        // as a missing reply; the caller decides whether the roster is now
        // unavailable or still known from another source.
        void Unsent(std::int32_t token, double now)
        {
            const int silent = m_silent;
            if (!Accept(token, now)) return;
            m_silent = silent;
            Unanswered();
        }
        void Undeliverable(std::int32_t token, double now)
        {
            Unsent(token, now);
            Observe(0, FollowerState::Unavailable, now);
        }
        // True once per streak: the script is missing, stale, or Papyrus is stalled.
        bool TakeSilentWarning() { return std::exchange(m_warnSilent, false); }
        // Consumes a current reply without applying it, for comparison only.
        bool Accept(std::int32_t token, double now)
        {
            if (!m_poll.Accept(token, now)) return false;
            m_silent = 0;
            m_warnSilent = false;
            return true;
        }
        bool Complete(std::int32_t token, std::uint32_t actor, FollowerState state, double now)
        {
            if (!Accept(token, now)) return false;
            Observe(actor, state, now);
            return true;
        }
        // A roster read that needs no token: synchronous native sampling.
        void Observe(std::uint32_t actor, FollowerState state, double now)
        {
            if (actor == 0x14 || (state != FollowerState::None && state != FollowerState::Unavailable && !actor))
                state = FollowerState::Unavailable;
            m_actor = (state == FollowerState::Following || state == FollowerState::Waiting) ? actor : 0;
            m_state = state;
            m_observedAt = now;
        }
        // A reply requested under the previous roster source cannot become
        // authoritative after a source change. Keep the most recent sample
        // and allow the new source to request its first poll immediately.
        void RestartPolling()
        {
            m_poll.Reset();
            m_silent = 0;
            m_warnSilent = false;
        }
        void Reset()
        {
            m_poll.Reset();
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
        void Unanswered()
        {
            if (m_silent < kSilentPolls) m_warnSilent = ++m_silent == kSilentPolls;
        }

        PollToken m_poll;
        double m_observedAt{ -1.0e9 };
        std::uint32_t m_actor{};
        FollowerState m_state{ FollowerState::Unavailable };
        bool m_recovering{};
        double m_recoveryUntil{};
        int m_silent{};
        bool m_warnSilent{};
    };
}
