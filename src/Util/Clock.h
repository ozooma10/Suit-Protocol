#pragma once

#include <chrono>

namespace SuitProtocol::Util
{
    // Monotonic seconds used by every timed protocol decision.
    inline double NowSeconds()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}
