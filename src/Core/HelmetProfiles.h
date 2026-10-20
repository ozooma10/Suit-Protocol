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
    enum class HelmetProfileKind
    {
        Standard,
        Compact,
        Oversized,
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
        ProxyAttachment stow{
            .node = "C_Hips",
            .position = { 0.168112F, 0.234543F, -0.108735F },
            .rotation = { 180.0F, -90.0F, 0.0F },
            .scale = 1.0F
        };
        ProxyAttachment handoff{ stow };
        std::uint32_t handoffHoldMs{};
        std::uint32_t handoffSettleMs{};

        bool SupportsProxy() const noexcept { return kind != HelmetProfileKind::Integrated && kind != HelmetProfileKind::Unsupported; }
        // A timed overlap at the handoff placement before settling into the stow.
        bool HasHandoff() const noexcept { return handoff.node == stow.node && (handoffHoldMs > 0 || handoffSettleMs > 0); }
    };

    // Preserve the existing Constellation compatibility fallback. Additional
    // helmets qualify through an exact ground/worn model match or an explicit
    // user profile. An explicit unsupported/integrated profile always vetoes.
    inline constexpr std::uint32_t kDefaultProfileFittedHelmet{ 0x001E2B17 };

    inline bool HasFittedProfile(std::uint32_t formID, const HelmetProfile* explicitProfile, bool verifiedModel = false) noexcept
    {
        return explicitProfile ? explicitProfile->SupportsProxy() : verifiedModel || formID == kDefaultProfileFittedHelmet;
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
