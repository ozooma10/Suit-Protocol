#pragma once

#include <map>
#include <cstdint>
#include "Core/Types.h"

namespace SuitProtocol
{
    enum class HelmetEquip : std::uint8_t { Lin, Heller };

    // Only successful scene starts affect the next equip choice.
    class HelmetVariation
    {
    public:
        static constexpr double PartnerWindowSeconds = 20.;

        HelmetEquip ChooseEquip(std::uint32_t actor, double now) const
        {
            const ActorHistory* peer{};
            for (const auto& [id, entry] : m_history) {
                if (id != actor && entry.at <= now && now - entry.at <= PartnerWindowSeconds &&
                    (!peer || entry.at > peer->at)) peer = &entry;
            }
            if (peer) return Other(peer->equip);
            if (const auto it = m_history.find(actor); it != m_history.end()) return Other(it->second.equip);
            return (actor ^ (actor >> 8) ^ (actor != kPlayerFormID)) & 1 ? HelmetEquip::Heller : HelmetEquip::Lin;
        }

        void CommitEquip(std::uint32_t actor, HelmetEquip choice, double now) { m_history[actor] = { choice, now }; }
        void Forget(std::uint32_t actor) { m_history.erase(actor); }
        void Reset() { m_history.clear(); }

    private:
        struct ActorHistory { HelmetEquip equip; double at; };
        static HelmetEquip Other(HelmetEquip value) { return value == HelmetEquip::Lin ? HelmetEquip::Heller : HelmetEquip::Lin; }
        std::map<std::uint32_t, ActorHistory> m_history;
    };
}
