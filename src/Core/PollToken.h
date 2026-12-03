#pragma once

#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    // One sequence for all requests owned by a query source. Reset retires a
    // pending reply without reusing its identity across loads or nominations.
    class PollToken
    {
    public:
        PollToken() = default;
        explicit PollToken(std::int32_t previous) : m_sequence(previous) {}
        std::int32_t Next() { return m_sequence = m_sequence == 0x7FFFFFFF ? 1 : m_sequence + 1; }
        std::optional<std::int32_t> Poll(double now, double timeout, double interval)
        {
            if (now < m_nextPoll || (m_pending && now < m_deadline)) return {};
            m_pending = Next();
            m_deadline = now + timeout;
            m_nextPoll = now + interval;
            return m_pending;
        }
        bool Accept(std::int32_t token, double now)
        {
            if (!m_pending || token != m_pending || now >= m_deadline) return false;
            Cancel();
            return true;
        }
        bool Pending() const { return m_pending != 0; }
        void Cancel() { m_pending = 0; }
        void Reset() { Cancel(); m_nextPoll = m_deadline = 0; }

    private:
        std::int32_t m_sequence{}, m_pending{};
        double m_nextPoll{}, m_deadline{};
    };
}
