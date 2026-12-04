#include "Core/HelmetModelFits.h"
#include "Core/HelmetModelFits.generated.h"

#include <cmath>

namespace SuitProtocol
{
    namespace
    {
        constexpr char PathChar(char c) noexcept
        {
            if (c == '\\') return '/';
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
        }

        bool StartsWith(std::string_view path, std::string_view prefix) noexcept
        {
            if (path.size() < prefix.size()) return false;
            for (std::size_t i = 0; i < prefix.size(); ++i) {
                if (PathChar(path[i]) != prefix[i]) return false;
            }
            return true;
        }

        std::string_view ModelPath(std::string_view path) noexcept
        {
            for (const auto prefix : { std::string_view{ "./" }, std::string_view{ "data/" }, std::string_view{ "meshes/" } }) {
                if (StartsWith(path, prefix)) path.remove_prefix(prefix.size());
            }
            return path;
        }

        bool SamePath(std::string_view a, std::string_view b) noexcept
        {
            a = ModelPath(a);
            b = ModelPath(b);
            if (a.empty() || a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (PathChar(a[i]) != PathChar(b[i])) return false;
            }
            return true;
        }
    }

    std::span<const HelmetModelFit> HelmetModelFits() noexcept { return kHelmetModelFits; }

    bool IsSuitContainerModel(std::string_view path) noexcept
    {
        return SamePath(path, "setdressing/spacesuitcontainer_black.nif");
    }

    bool IsStarbornHelmetGround(std::string_view path) noexcept { return SamePath(path, kStarbornHelmetGround); }

    const HelmetModelFit* StarbornHelmetFit(std::string_view worn) noexcept
    {
        // Rigid fit of all 985 matching visor vertices in the loose and worn
        // models (max 0.035 mm), relative to the authored Constellation frame.
        static constexpr HelmetModelFit fit{
            "starborn-01", kStarbornHelmetGround, "clothes/spacesuit_starborn_01/spacesuit_starborn_helmet_01_m.nif",
            { 1.F, 0.000002047F, 0.000001239F, -0.000002057F, 0.999964424F, 0.008435099F,
              -0.000001222F, -0.008435099F, 0.999964424F },
            { -0.000000002F, -0.000437819F, 0.043862796F }
        };
        return SamePath(worn, fit.worn) ? &fit : nullptr;
    }

    const HelmetModelFit* FindHelmetModelFit(std::string_view ground, std::string_view worn) noexcept
    {
        for (const auto& fit : kHelmetModelFits) {
            if (SamePath(ground, fit.ground) && SamePath(worn, fit.worn)) return &fit;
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
