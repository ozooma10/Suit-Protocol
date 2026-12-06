#pragma once

#include <cstdint>
#include <vector>

namespace SuitProtocol
{
    // Read-only observations of the vanilla linked-door chamber. Door states
    // match GetOpenState: open=1, opening=2, closed=3, closing=4.
    struct AirlockSnapshot
    {
        std::uint32_t volume{}, outsideDoor{};
        std::vector<std::uint32_t> companions;
        std::int32_t insideState{}, outsideState{};
        bool inChamber{};
        bool operator==(const AirlockSnapshot&) const = default;
    };

    // Synchronous state tracker for vanilla SQ_Airlock outward cycles.
    // Driven directly by native AirlockAccess::Read on the frame drain.
    class AirlockCycle
    {
    public:
        void Reset()
        {
            m_cell = m_volume = m_outside = 0;
            m_companions.clear();
            m_started = m_lastPoll = 0.0;
            m_progress = false;
        }

        void Observe(std::uint32_t cell, bool enabled, double now)
        {
            if (!enabled || cell != m_cell || !Active(now)) Reset();
        }

        bool TryStart(std::uint32_t cell, std::uint32_t activation, const AirlockSnapshot& sample,
            bool exteriorExposed, bool safeInside, double now)
        {
            if (!safeInside || !cell || !activation || Active(now)) return false;
            if (!exteriorExposed || !ValidSnapshot(sample) || sample.outsideDoor != activation ||
                !sample.inChamber || sample.outsideState == 4) return false;
            m_cell = cell;
            m_volume = sample.volume;
            m_outside = sample.outsideDoor;
            m_started = m_lastPoll = now;
            m_progress = false;
            UpdateSample(sample, safeInside, true, now);
            return Active(now);
        }

        bool PollDue(double now) const { return Active(now) && now >= m_lastPoll + 0.25; }

        void Update(const AirlockSnapshot& sample, bool safeInside, bool canHideHelmet, double now)
        {
            if (!Active(now)) return;
            m_lastPoll = now;
            if (!ValidSnapshot(sample) || sample.volume != m_volume || sample.outsideDoor != m_outside) {
                Reset();
                return;
            }
            UpdateSample(sample, safeInside, canHideHelmet, now);
        }

        bool Active(double now) const { return m_volume != 0 && now < m_started + 60.0; }
        std::uint32_t Cell() const { return m_cell; }
        std::uint32_t Volume() const { return m_volume; }
        std::uint32_t OutsideDoor() const { return m_outside; }
        const auto& Companions() const { return m_companions; }
        bool Progress() const { return m_progress; }

    private:
        static bool ValidSnapshot(const AirlockSnapshot& sample)
        {
            return sample.volume && sample.outsideDoor && sample.insideState >= 1 && sample.insideState <= 4 &&
                sample.outsideState >= 1 && sample.outsideState <= 4;
        }

        void UpdateSample(const AirlockSnapshot& sample, bool safeInside, bool canHideHelmet, double now)
        {
            m_companions = sample.companions;
            m_progress |= sample.insideState == 3 || sample.insideState == 4 || sample.outsideState <= 2;
            const bool returned = safeInside && sample.outsideState == 3 && sample.insideState <= 2;
            // Never mistake the initial breathable/open-inner-door state for a
            // completed return. A cycle that never progresses releases after 3 s.
            if ((returned && (m_progress || now - m_started >= 3.0)) ||
                (!sample.inChamber && !canHideHelmet)) Reset();
        }

        std::uint32_t m_cell{}, m_volume{}, m_outside{};
        std::vector<std::uint32_t> m_companions;
        double m_started{}, m_lastPoll{};
        bool m_progress{};
    };
}
