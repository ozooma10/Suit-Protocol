#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace SuitProtocol
{
    enum class HelmetEquip : std::uint8_t { Lin, Heller };

    // Owned by RuntimeService and used only in its frame drain. Two slots are
    // the player and the currently bound companion; actor IDs prevent a new
    // follower from inheriting the previous follower's sequence. Choices are
    // committed only after a scene starts, never during deferral or a failed start.
    class HelmetVariation
    {
    public:
        static constexpr double PartnerWindowSeconds = 20.;

        HelmetEquip ChooseEquip(std::size_t slot, std::uint32_t actor, double now) const
        {
            const auto& own = History(slot, actor);
            const auto& peer = m_history[1 - slot];
            if (Recent(peer.equipAt, now)) return Other(peer.equip);
            if (own.equipCount) return Other(own.equip);
            return (actor ^ (actor >> 8) ^ static_cast<std::uint32_t>(slot)) & 1 ? HelmetEquip::Heller : HelmetEquip::Lin;
        }

        void CommitEquip(std::size_t slot, std::uint32_t actor, HelmetEquip choice, double now)
        {
            auto& own = Bind(slot, actor);
            own.equip = choice;
            own.equipAt = now;
            ++own.equipCount;
        }

        void Reset() { m_history = {}; }

    private:
        struct ActorHistory
        {
            std::uint32_t actor{}, equipCount{};
            HelmetEquip equip{};
            double equipAt{ -std::numeric_limits<double>::infinity() };
        };
        static HelmetEquip Other(HelmetEquip value) { return value == HelmetEquip::Lin ? HelmetEquip::Heller : HelmetEquip::Lin; }
        static bool Recent(double at, double now) { return now >= at && now - at <= PartnerWindowSeconds; }
        const ActorHistory& History(std::size_t slot, std::uint32_t actor) const
        {
            return m_history[slot].actor == actor ? m_history[slot] : m_empty;
        }
        ActorHistory& Bind(std::size_t slot, std::uint32_t actor)
        {
            auto& entry = m_history[slot];
            if (entry.actor != actor) entry = ActorHistory{ .actor = actor };
            return entry;
        }
        std::array<ActorHistory, 2> m_history{};
        const ActorHistory m_empty{};
    };
}
