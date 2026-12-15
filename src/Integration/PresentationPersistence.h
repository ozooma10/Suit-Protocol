#pragma once

#include "Core/PresentationState.h"

namespace SuitProtocol::PresentationPersistence
{
    bool Register();
    ManualHelmet GetManualHelmet() noexcept;
    void SetManualHelmet(ManualHelmet helmet) noexcept;

    // Legacy v1.0.x / v1.1.0 save migration helpers. Callbacks exchange scalar state
    // only; actual one-shot Actor Value restoration runs on the verified frame drain.
    bool HasLegacyPlayer() noexcept;
    bool HasLegacyCompanions() noexcept;
    bool TakeLegacyPlayer(std::uint32_t& bits, std::uint64_t& epoch);
    bool ClearLegacyPlayer(std::uint64_t epoch);
    bool TakeLegacyCompanions(PresentationState::Companions& out, std::uint64_t& epoch);
    bool ClearLegacyCompanion(std::uint32_t actor, std::uint64_t epoch);
}
