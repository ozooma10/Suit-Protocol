#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
    // Only "creates a hip copy or not" changes behavior; integrated and
    // unsupported both veto the proxy and differ only as documentation.
    enum class HelmetProfileKind
    {
        Standard,
        Integrated,
        Unsupported
    };

    struct ProxyAttachment
    {
        std::string node;
        std::array<float, 3> position{};
        std::array<float, 3> rotation{};
        float scale{ 1.0F };
    };

    struct HelmetProfile
    {
        std::string form;
        HelmetProfileKind kind{ HelmetProfileKind::Standard };
        // The tucked rear-right hip pose. Pickup and release clips are authored
        // to this same placement, so there is no separate handoff pose.
        ProxyAttachment stow{
            .node = "C_Hips",
            .position = { 0.180F, 0.085F, -0.075F },
            .rotation = { 16.745165F, -150.558502F, -58.589766F },
            .scale = 1.0F
        };
        // After release, hold the live hand pose briefly, then settle into stow.
        std::uint32_t handoffHoldMs{ 34 };
        std::uint32_t handoffSettleMs{ 250 };

        bool SupportsProxy() const noexcept { return kind == HelmetProfileKind::Standard; }
        bool HasHandoff() const noexcept { return handoffHoldMs > 0 || handoffSettleMs > 0; }
    };

    // An explicit profile overrides model coverage, including a veto for
    // unsupported/integrated helmets. Otherwise require an exact model match.
    inline bool HasFittedProfile(const HelmetProfile* explicitProfile, bool verifiedModel = false) noexcept
    {
        return explicitProfile ? explicitProfile->SupportsProxy() : verifiedModel;
    }

    class HelmetProfileSet
    {
    public:
        // A failed load leaves the previous profiles untouched.
        bool Load(const std::filesystem::path& path, std::string& error);
        bool Load(std::istream& input, std::string& error);
        const std::vector<HelmetProfile>& Profiles() const noexcept { return m_profiles; }

        // Placement used by every helmet without its own `profiles` entry, i.e.
        // by all of them on a stock install. Starts as Default() and is replaced
        // by the file's optional root `default` block, which is what makes stow
        // tuning a text edit instead of a rebuild.
        const HelmetProfile& Fallback() const noexcept { return m_fallback; }

        static const HelmetProfile& Default() noexcept;
        static std::string_view KindName(HelmetProfileKind kind) noexcept;

    private:
        std::vector<HelmetProfile> m_profiles;
        HelmetProfile m_fallback;
    };
}
