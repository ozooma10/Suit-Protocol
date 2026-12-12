#pragma once

#include "Core/HipFits.h"

namespace SuitProtocol::HipFitStore
{
    void Load();
    HipFitKey Identify(std::uint32_t suit, std::uint32_t helmet);
    HipFitSelection Resolve(const HipFitKey& key);
    bool Save(const HipFitKey& key, FitScope scope, const HipFit* mm);
    std::array<float, 3> Placement(std::array<float, 3> globalCm, std::uint32_t suit, std::uint32_t helmet);
}
