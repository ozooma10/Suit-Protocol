#pragma once

#include "Core/HelmetProfiles.h"

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace SuitProtocol
{
    struct HelmetModelFit
    {
        std::string_view id;
        std::string_view ground;
        std::string_view worn;
        // inv(Constellation headFromGround) * this model's headFromGround.
        // Row-major storage of a standard column-vector rotation; metres.
        std::array<float, 9> rotation;
        std::array<float, 3> translation;
    };

    std::span<const HelmetModelFit> HelmetModelFits() noexcept;
    // Full paths, normalized for case/slashes and optional Data/Meshes prefixes.
    // Worn must be the model selected by the engine for the actor's sex. The
    // correction belongs to this geometry pair, not to the actor's sex.
    const HelmetModelFit* FindHelmetModelFit(std::string_view ground, std::string_view worn) noexcept;
    bool IsFittedHelmetScene(std::string_view scene) noexcept;
    std::string FittedHelmetScene(std::string_view scene, const HelmetModelFit* fit);

    struct ModelPlacement
    {
        std::array<float, 9> rotation;
        std::array<float, 3> translation;
        float scale;
    };

    // Compose authored placement * model correction; always start from the
    // original profile, including while settling, to avoid accumulation.
    ModelPlacement AlignHelmetPlacement(const ProxyAttachment& placement, const HelmetModelFit* fit) noexcept;
}
