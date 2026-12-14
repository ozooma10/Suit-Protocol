#pragma once

#include "Core/HelmetScenes.h"
#include <cstdint>
#include <string_view>

namespace SuitProtocol
{
    // Optional Starfield2VR bridge. The player camera stays in first person,
    // but the visible body uses the normal actor skeleton.
    class VRBody
    {
    public:
        using Query = bool (*)() noexcept;
        using SetArms = void (*)(std::uint32_t) noexcept;

        VRBody(Query query, SetArms setArms) : m_query(query), m_setArms(setArms) {}

        bool Active() const noexcept { return m_query && m_setArms && m_query(); }

        // Match the clip mask of each shipped node. Keep the other hand tracked
        // during a hold, which can last indefinitely.
        static constexpr std::uint32_t ArmMask(std::string_view node) noexcept
        {
            if (!node.starts_with("suitprotocol.route.helmet.")) return 0;
            if (node == HelmetScenes::HoldTucked || node.ends_with(".tucked/segment-3") ||
                (node.ends_with("/segment-2") && node != HelmetScenes::AbortToStowedStow)) {
                return 1;
            }
            return 3;
        }

        void Sync(std::string_view ownedNode) noexcept
        {
            const auto mask = !ownedNode.empty() && Active() ? ArmMask(ownedNode) : 0U;
            // Renew every tick. The VR side also expires the request on stalls.
            if (mask || m_requested) m_setArms(mask);
            m_requested = mask != 0;
        }

    private:
        Query m_query;
        SetArms m_setArms;
        bool m_requested{};
    };

    // Discover the optional bridge once, on first use by the player runtime.
    VRBody& PlayerVRBody();
}
