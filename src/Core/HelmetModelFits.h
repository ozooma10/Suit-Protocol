#pragma once

#include "Core/HelmetProfiles.h"

#include <array>
#include <optional>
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

    // Integrated Starborn suits drop a storage case. Their carried visual has
    // its own model pair and is never cloned from the equipped armor.
    inline constexpr std::string_view kStarbornHelmetGround =
        "clothes/spacesuit_starborn_01/spacesuit_starborn_helmet_01_go.nif";
    bool IsSuitContainerModel(std::string_view path) noexcept;
    bool IsStarbornHelmetGround(std::string_view path) noexcept;
    const HelmetModelFit* StarbornHelmetFit(std::string_view worn) noexcept;

    struct ModelPlacement
    {
        // Row-major storage of a standard column-vector rotation; metres.
        // Native NiTransform rotations must be transposed at the boundary.
        std::array<float, 9> rotation;
        std::array<float, 3> translation;
        float scale;
    };

    // Compose authored placement * model correction; always start from the
    // original profile, including while settling, to avoid accumulation.
    ModelPlacement AlignHelmetPlacement(const ProxyAttachment& placement, const HelmetModelFit* fit) noexcept;

    // Preserve a rendered helmet's world pose when transferring it to a new
    // parent. Both inputs use ModelPlacement's column-vector convention.
    std::optional<ModelPlacement> RelativeHelmetPlacement(const ModelPlacement& world, const ModelPlacement& parent) noexcept;
}
