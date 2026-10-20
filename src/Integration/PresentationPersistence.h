#pragma once

#include <cstdint>

namespace SuitProtocol::PresentationPersistence
{
    bool Register();
    // Callbacks only exchange scalar state. Engine access stays on the frame drain.
    bool TakeLoaded(std::uint32_t& snapshot, std::uint32_t& epoch);
    bool Publish(std::uint32_t snapshot, std::uint32_t epoch);
}
