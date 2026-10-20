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

    const HelmetModelFit* FindHelmetModelFit(std::string_view ground, std::string_view worn, bool female) noexcept
    {
        if (female) return nullptr; // The source survey verified male model pairs only.
        for (const auto& fit : kHelmetModelFits) {
            if (SamePath(ground, fit.ground) && SamePath(worn, fit.worn)) return &fit;
        }
        return nullptr;
    }

    bool IsFittedHelmetScene(std::string_view scene) noexcept
    {
        constexpr std::string_view prefix = "suitprotocol.route.helmet.";
        if (!scene.starts_with(prefix)) return false;
        const auto suffix = scene.substr(prefix.size());
        return suffix == "stowed_to_head" || suffix == "held_to_head" ||
            suffix == "head_to_stowed" || suffix == "head_to_held" || suffix == "hold";
    }

    std::string FittedHelmetScene(std::string_view scene, const HelmetModelFit* fit)
    {
        std::string result{ scene };
        if (fit && IsFittedHelmetScene(scene)) result += ".fit." + std::string{ fit->id };
        return result;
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
}
