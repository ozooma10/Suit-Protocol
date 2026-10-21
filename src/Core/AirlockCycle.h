#pragma once

#include "Core/Types.h"
#include <array>

namespace SuitProtocol
{
    // Read-only observations of the vanilla linked-door chamber. Door states
    // use Papyrus GetOpenState: open=1, opening=2, closed=3, closing=4.
    struct AirlockSnapshot
    {
        std::uint32_t volume{}, outsideDoor{}, companion{};
        std::int32_t insideState{}, outsideState{};
        bool inChamber{};
    };

    class AirlockCycle
    {
    public:
        struct Query { std::int32_t token; std::uint32_t cell, activation, volume; };

        void Reset()
        {
            m_cell = m_volume = m_outside = m_companion = 0;
            m_pending = 0;
            m_candidates = {};
            m_started = m_validUntil = m_nextPoll = 0;
            m_progress = false;
        }

        void Observe(std::uint32_t cell, bool enabled, double now)
        {
            if (!enabled || cell != m_cell || (m_volume && !Active(now))) Reset();
        }

        std::optional<Query> Activate(std::uint32_t cell, std::uint32_t reference, bool safeInside, double now)
        {
            // An unrelated activation cannot replace or extend an active cycle.
            if (!safeInside || !cell || !reference || Active(now)) return {};
            if (cell != m_cell) Reset();
            m_cell = cell;
            // Vanilla can emit both inner and outer activations in one frame.
            // Each gets its own bounded token; a rejected inner reply cannot
            // consume the outward reply, regardless of Papyrus return order.
            for (const auto& candidate : m_candidates)
                if (candidate.reference == reference && now < candidate.deadline) return {};
            for (auto& candidate : m_candidates) {
                if (candidate.token && now < candidate.deadline) continue;
                candidate = { NextToken(), reference, now + 2.0 };
                return Query{ candidate.token, cell, reference, 0 };
            }
            return {};
        }

        std::optional<Query> Poll(double now)
        {
            if (!Active(now) || now < m_nextPoll || (m_pending && now < m_deadline)) return {};
            return Issue(now);
        }

        bool Complete(std::int32_t token, std::uint32_t cell, const AirlockSnapshot& sample,
            EnvironmentClass outside, bool safeInside, bool canHideHelmet, double now)
        {
            if (cell != m_cell) return false;
            std::uint32_t activation{};
            if (m_volume) {
                if (!m_pending || token != m_pending || now >= m_deadline) return false;
                m_pending = 0;
            } else {
                for (auto& candidate : m_candidates) {
                    if (candidate.token != token || now >= candidate.deadline) continue;
                    activation = candidate.reference;
                    candidate = {};
                    break;
                }
                if (!activation) return false;
            }
            if (!sample.volume || !sample.outsideDoor || sample.insideState < 1 || sample.insideState > 4 ||
                sample.outsideState < 1 || sample.outsideState > 4) return true;
            if (!m_volume) {
                if (sample.outsideDoor != activation || !sample.inChamber || outside != EnvironmentClass::Exposed ||
                    sample.outsideState == 4) return true;
                m_volume = sample.volume;
                m_outside = sample.outsideDoor;
                m_started = now;
                m_candidates = {};
            } else if (sample.volume != m_volume || sample.outsideDoor != m_outside) return true;

            m_validUntil = now + 3.0;
            m_companion = sample.companion;
            m_progress |= sample.insideState == 3 || sample.insideState == 4 || sample.outsideState <= 2;
            const bool returned = safeInside && sample.outsideState == 3 && sample.insideState <= 2;
            // Never mistake the initial breathable/open-inner-door state for
            // the completed return. A rejected request has a bounded grace.
            if ((returned && (m_progress || now - m_started >= 3.0)) ||
                (!sample.inChamber && !canHideHelmet)) Reset();
            return true;
        }

        bool Active(double now) const { return m_volume && now < m_validUntil && now < m_started + 60.0; }
        std::uint32_t Cell() const { return m_cell; }
        std::uint32_t Volume() const { return m_volume; }
        std::uint32_t OutsideDoor() const { return m_outside; }
        std::uint32_t Companion() const { return m_companion; }
        bool Progress() const { return m_progress; }

    private:
        Query Issue(double now)
        {
            m_pending = NextToken();
            m_deadline = now + 2.0;
            m_nextPoll = now + 0.25;
            return { m_pending, m_cell, 0, m_volume };
        }
        std::int32_t NextToken() { return m_sequence = m_sequence == 0x7FFFFFFF ? 1 : m_sequence + 1; }
        struct Candidate { std::int32_t token{}; std::uint32_t reference{}; double deadline{}; };
        std::array<Candidate, 4> m_candidates{};
        std::uint32_t m_cell{}, m_volume{}, m_outside{}, m_companion{};
        std::int32_t m_sequence{}, m_pending{};
        double m_started{}, m_validUntil{}, m_deadline{}, m_nextPoll{};
        bool m_progress{};
    };
}
