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

    // Integrated suit ground models are storage cases, unsuitable for a helmet prop.
    bool IsSuitContainerModel(std::string_view path) noexcept;

    // Some standalone helmets reuse an unrelated vanilla dropped mesh.
    bool IsPlaceholderHelmetPair(std::string_view ground, std::string_view worn) noexcept;


    struct ModelPlacement
    {
        // Row-major storage of a standard column-vector rotation; metres.
        // Native NiTransform rotations must be transposed at the boundary.
        std::array<float, 9> rotation;
        std::array<float, 3> translation;
        float scale;
        bool operator==(const ModelPlacement&) const = default;
    };

    // Compose authored placement * model correction; always start from the
    // original profile, including while settling, to avoid accumulation.
    ModelPlacement AlignHelmetPlacement(const ProxyAttachment& placement, const HelmetModelFit* fit) noexcept;

    // Preserve a rendered helmet's world pose when transferring it to a new
    // parent. Both inputs use ModelPlacement's column-vector convention.
    std::optional<ModelPlacement> RelativeHelmetPlacement(const ModelPlacement& world, const ModelPlacement& parent) noexcept;
}
