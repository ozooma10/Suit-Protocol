#pragma once

#include <cstdint>

namespace SuitProtocol
{
    // Keep a pending removal from expiring against the departure cell while a
    // load-door activation is still travelling. Abandoned activations are bounded;
    // repeated events cannot extend the same departure indefinitely.
    class DoorTransit
    {
    public:
        void Begin(std::uint32_t cell, double nowSeconds)
        {
            if (cell != 0 && !Waiting(cell, nowSeconds)) {
                m_cell = cell;
                m_until = nowSeconds + 30.0;
            }
        }

        bool Waiting(std::uint32_t cell, double nowSeconds)
        {
            if (m_cell == 0) return false;
            if (m_cell != cell || nowSeconds >= m_until) {
                Reset();
                return false;
            }
            return true;
        }

        void Reset() noexcept { m_cell = 0; }

    private:
        std::uint32_t m_cell{};
        double m_until{};
    };
}
