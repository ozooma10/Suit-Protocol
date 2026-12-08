#pragma once

#include "Core/PresentationState.h"

namespace SuitProtocol::PresentationPersistence
{
    bool Register();
    // Callbacks only exchange scalar state. Engine access stays on the frame drain.
    bool TakeLoaded(std::uint32_t actor, std::uint32_t& snapshot, std::uint64_t& epoch, bool* recorded = nullptr);
    bool Publish(std::uint32_t actor, std::uint32_t snapshot, std::uint64_t epoch);
    PresentationState::Companions Companions();
    bool BindCompanion(std::uint32_t actor, bool automatic = false);
    bool ClearCompanion(std::uint32_t actor, std::uint64_t epoch);
}
