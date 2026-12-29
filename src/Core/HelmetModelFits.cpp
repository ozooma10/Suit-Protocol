#include "Core/HelmetModelFits.h"
#include "Core/HelmetModelFits.generated.h"
#include "Core/ModelPath.h"

#include <cmath>

namespace SuitProtocol
{
    std::span<const HelmetModelFit> HelmetModelFits() noexcept { return kHelmetModelFits; }

    bool IsSuitContainerModel(std::string_view path) noexcept
    {
        // SpaceSuitContainer01/_black/_yellow and OutfitContainer01.
        path = StripModelPrefix(path);
        return StartsWithPath(path, "setdressing/spacesuitcontainer") || StartsWithPath(path, "setdressing/outfitcontainer");
    }

    bool IsPlaceholderHelmetPair(std::string_view ground, std::string_view worn) noexcept
    {
        // Tachy Suit 1.1 uses Ground Crew for both spacesuit helmets. Match
        // both paths so vanilla helmets and replacements with their own props keep their model.
        return SameModelPath(ground, "clothes/spacesuit_groundcrew/spacesuit_groundcrew_01_helmet_go.nif") &&
               (SameModelPath(worn, "clothes/tachy/helmet_f.nif") || SameModelPath(worn, "clothes/tachy/helmet_2_f.nif"));
    }

    const HelmetModelFit* FindHelmetModelFit(std::string_view ground, std::string_view worn) noexcept
    {
        for (const auto& fit : kHelmetModelFits) {
            if (SameModelPath(ground, fit.ground) && SameModelPath(worn, fit.worn)) return &fit;
        }
        return nullptr;
    }

    ModelPlacement AlignHelmetPlacement(const ProxyAttachment& placement, const HelmetModelFit* fit) noexcept
    {
        constexpr float radians = 0.01745329251994329577F;
        const float x = placement.rotation[0] * radians;
        const float y = placement.rotation[1] * radians;
        const float z = placement.rotation[2] * radians;
        const float sx = std::sin(x), cx = std::cos(x), sy = std::sin(y), cy = std::cos(y), sz = std::sin(z), cz = std::cos(z);
        const std::array<float, 9> rotation{
            cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx,
            sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx,
            -sy, cy * sx, cy * cx
        };
        ModelPlacement result{ rotation, placement.position, placement.scale };
        if (!fit) return result;
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t col = 0; col < 3; ++col) {
                result.rotation[row * 3 + col] = 0;
                for (std::size_t k = 0; k < 3; ++k) {
                    result.rotation[row * 3 + col] += rotation[row * 3 + k] * fit->rotation[k * 3 + col];
                }
            }
            for (std::size_t k = 0; k < 3; ++k) {
                result.translation[row] += placement.scale * rotation[row * 3 + k] * fit->translation[k];
            }
        }
        return result;
    }

    std::optional<ModelPlacement> RelativeHelmetPlacement(const ModelPlacement& world, const ModelPlacement& parent) noexcept
    {
        if (!std::isfinite(parent.scale) || parent.scale <= 0.0001F) return std::nullopt;
        ModelPlacement local{ {}, {}, world.scale / parent.scale };
        if (!std::isfinite(local.scale) || local.scale <= 0.0001F) return std::nullopt;
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t col = 0; col < 3; ++col) {
                for (std::size_t k = 0; k < 3; ++k) {
                    local.rotation[row * 3 + col] += parent.rotation[k * 3 + row] * world.rotation[k * 3 + col];
                }
                if (!std::isfinite(local.rotation[row * 3 + col])) return std::nullopt;
                local.translation[row] += parent.rotation[col * 3 + row] * (world.translation[col] - parent.translation[col]);
            }
            local.translation[row] /= parent.scale;
            if (!std::isfinite(local.translation[row])) return std::nullopt;
        }
        return local;
    }
}
