#pragma once

#include "Core/PollToken.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>
#include "Core/Types.h"

namespace SuitProtocol
{
    enum class FollowerState : std::uint8_t { None, Following, Waiting, Unavailable };

    using FollowerMembers = std::map<std::uint32_t, FollowerState>;
    // An empty collection confirms dismissal. A missing snapshot permits bounded recovery.
    using FollowerSnapshot = std::optional<FollowerMembers>;

    // The VM may restore an older listener from a save or deliver a previous
    // setup call late. Only the current generation can acknowledge or notify.
    class FollowerWatch
    {
    public:
        FollowerWatch() = default;
        explicit FollowerWatch(std::int32_t previous) : m_setup(previous) {}
        std::optional<std::int32_t> Begin(double now)
        {
            if (m_ready) return {};
            const auto token = m_setup.Poll(now, 5.0, 5.0);
            if (token) m_token = *token;
            return token;
        }
        bool Acknowledge(std::int32_t token, std::vector<std::uint32_t> actors, double now)
        {
            if (!m_setup.Accept(token, now)) return false;
            m_ready = true;
            m_watchedActors = std::move(actors);
            return true;
        }
        bool AcceptEvent(std::int32_t token, std::vector<std::uint32_t> actors)
        {
            if (!m_ready || token != m_token) return false;
            m_watchedActors = std::move(actors);
            return true;
        }
        // The alias may have changed before the VM registered its event, or
        // a membership event may have been lost. Subscribe again if a current
        // member is missing from the listener.
        bool RepairActors(const FollowerMembers& actors, double now)
        {
            if (!m_ready || now < m_nextRepair || std::ranges::all_of(actors, [&](const auto& member) {
                return std::ranges::contains(m_watchedActors, member.first);
            })) return false;
            Reset();
            m_nextRepair = now + 2.0;
            return true;
        }
        // An acknowledged listener delivers changes immediately. The recovery
        // snapshot also covers missed notifications before roster freshness
        // expires at three seconds.
        double ReadInterval() const { return m_ready ? 2.0 : 0.25; }
        void Reset()
        {
            m_setup.Reset();
            m_token = 0;
            m_ready = false;
            m_watchedActors.clear();
            m_nextRepair = 0.0;
        }
    private:
        PollToken m_setup;
        std::int32_t m_token{};
        std::vector<std::uint32_t> m_watchedActors;
        double m_nextRepair{};
        bool m_ready{};
    };

    // Each enrolled actor gets its own grace period after travel or a stale query.
    class FollowerRecovery
    {
    public:
        bool Awaiting(double now, bool enabled, bool loading, FollowerState state)
        {
            if (!enabled || (!loading && state != FollowerState::Unavailable)) {
                m_deadline.reset();
                return false;
            }
            if (loading || !m_deadline) m_deadline = now + 5.0;
            return now < *m_deadline;
        }

    private:
        std::optional<double> m_deadline;
    };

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
            Observe(std::nullopt, now);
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
        bool Complete(std::int32_t token, FollowerSnapshot snapshot, double now)
        {
            if (!Accept(token, now)) return false;
            Observe(std::move(snapshot), now);
            return true;
        }
        // A detached or unresolved alias member can require a VM query without
        // invalidating actors the game thread positively identified this frame.
        void ObservePartial(FollowerMembers confirmed, double now)
        {
            m_confirmed = std::move(confirmed);
            m_confirmedAt = now;
        }
        const FollowerMembers& Confirmed(double now) const
        {
            static const FollowerMembers empty;
            return now - m_confirmedAt <= 3.0 ? m_confirmed : empty;
        }
        void Observe(FollowerSnapshot snapshot, double now)
        {
            if (snapshot && (snapshot->contains(0) || snapshot->contains(kPlayerFormID))) snapshot.reset();
            m_members = std::move(snapshot);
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
            m_members.reset();
            m_confirmed.clear();
            m_observedAt = -1.0e9;
        }
        const FollowerMembers* Members(double now) const
        {
            return m_members && now - m_observedAt <= 3.0 ? &*m_members : nullptr;
        }
        FollowerState StateFor(std::uint32_t actor, double now) const
        {
            const auto& confirmed = Confirmed(now);
            if (const auto it = confirmed.find(actor); it != confirmed.end()) return it->second;
            const auto* members = Members(now);
            if (!members) return FollowerState::Unavailable;
            const auto it = members->find(actor);
            return it == members->end() ? FollowerState::None : it->second;
        }

    private:
        void Unanswered()
        {
            if (m_silent < kSilentPolls) m_warnSilent = ++m_silent == kSilentPolls;
        }

        PollToken m_poll;
        double m_observedAt{ -1.0e9 };
        FollowerSnapshot m_members;
        FollowerMembers m_confirmed;
        double m_confirmedAt{ -1.0e9 };
        int m_silent{};
        bool m_warnSilent{};
    };
}
