#pragma once

#include <cstdint>

namespace SuitProtocol
{
    // SFSE delivers these messages serially. Animation publishes its engine API during
    // its own kPostDataLoad, which can run after ours in the same dispatch.
    template <class Messaging>
    class RuntimeStartup
    {
    public:
        void OnMessage(std::uint32_t type, auto prepare, auto start)
        {
            if (type == Messaging::kPostDataLoad && m_phase == Phase::Waiting) {
                m_phase = Phase::Done;
                if (prepare()) m_phase = Phase::Prepared;
            } else if (type == Messaging::kPostPostDataLoad && m_phase == Phase::Prepared) {
                m_phase = Phase::Done;
                start();
            }
        }

    private:
        enum class Phase { Waiting, Prepared, Done };
        Phase m_phase{ Phase::Waiting };
    };
}
